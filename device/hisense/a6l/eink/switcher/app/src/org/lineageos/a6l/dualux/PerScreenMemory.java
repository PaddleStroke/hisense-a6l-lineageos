// SPDX-License-Identifier: Apache-2.0
package org.lineageos.a6l.dualux;

import android.content.BroadcastReceiver;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.hardware.display.DisplayManager;
import android.os.Handler;
import android.os.IBinder;
import android.os.Parcel;
import android.os.Process;
import android.os.RemoteException;
import android.os.ServiceManager;
import android.os.Looper;
import android.os.PowerManager;
import android.os.SystemClock;
import android.provider.Settings;
import android.util.Log;
import android.view.Display;

import java.lang.reflect.Method;

/**
 * Stock behaviour (DisplayPowerController: screen_brightness_epd / screen_off_timeout_epd): the e-ink keeps its own
 * brightness (= frontlight) and screen timeout. When a6l_dualux reports a screen change, save the slider value and the
 * timeout of the screen we leave and restore the ones of the screen we enter. The slider always drives the active
 * screen (a6l_dualux routes it to the frontlight), this only makes each screen remember its own level.
 * Polls vendor.dualux.state every 500 ms while the display is on (no property change callbacks across partitions).
 */
final class PerScreenMemory {
    private static PerScreenMemory sInstance;
    private final Context mCtx;
    private final Handler mHandler = new Handler(Looper.getMainLooper());
    private final SharedPreferences mPrefs;
    private String mLastScreen;
    private boolean mStarted, mPolling;
    private String mPrepareRequest = "";
    private final AppearanceGate mAppearanceGate = new AppearanceGate();
    private final WindowPropertyNotifier mWindowPropertyNotifier = new WindowPropertyNotifier();
    private long mAppearanceStarted;
    private int mAppearanceStages = -1;
    private String mAppearanceReason = "";
    private long mLastSwitchActivity;	// eink-round6f: elapsedRealtime of the last prepare / screen change seen
    private String mContrastScreen;

    static synchronized PerScreenMemory get(Context c) {
        if (sInstance == null) sInstance = new PerScreenMemory(c.getApplicationContext());
        return sInstance;
    }

    private PerScreenMemory(Context c) {
        mCtx = c.createDeviceProtectedStorageContext();
        mPrefs = mCtx.getSharedPreferences("per_screen", Context.MODE_PRIVATE);
    }

    /* Cheap awake request detection is separate from brightness/timeout work.
     * The appearance gate is stepped at 100 ms only for an outstanding request
     * (or its cancellation), never an idle full settings/Binder refresh. */
    private final Runnable mPreparePoll = new Runnable() {
        @Override public void run() {
            if (!mPolling) return;
            String request = Dualux.get(Dualux.PREPARE, "");
            if (!request.isEmpty()) mLastSwitchActivity = SystemClock.elapsedRealtime();
            if (!request.isEmpty() || !mPrepareRequest.isEmpty()) checkAppearance(request);
            mPrepareRequest = request;
            if (mPolling) mHandler.postDelayed(this, 100);
        }
    };

    private final Runnable mPoll = new Runnable() {
        @Override public void run() {
            if (!mPolling) return;
            checkBookkeeping();
            publishReaderOk();
            if (mPolling) mHandler.postDelayed(this, 500);
        }
    };

    void start() {
        if (mStarted) return;
        mStarted = true;
        Dualux.set(Dualux.P_THEME_SYNC, PerScreenAppearance.get(mCtx).available() ? "1" : "0");
        IntentFilter f = new IntentFilter(Intent.ACTION_SCREEN_ON);
        f.addAction(Intent.ACTION_SCREEN_OFF);
        mCtx.registerReceiver(new BroadcastReceiver() {
            @Override public void onReceive(Context c, Intent i) { setPolling(Intent.ACTION_SCREEN_ON.equals(i.getAction())); }
        }, f, Context.RECEIVER_NOT_EXPORTED);
        PowerManager pm = mCtx.getSystemService(PowerManager.class);
        mLastScreen = screen();
        setPolling(pm == null || pm.isInteractive());
    }

    private void setPolling(boolean on) {
        if (on == mPolling) return;
        mPolling = on;
        mHandler.removeCallbacks(mPreparePoll);
        mHandler.removeCallbacks(mPoll);
        if (on) {
            mHandler.post(mPreparePoll);
            mHandler.post(mPoll);
        }
    }

    private static String screen() { return Dualux.isEink() ? "eink" : "lcd"; }

    private void checkAppearance(String request) {
        final PerScreenAppearance appearance = PerScreenAppearance.get(mCtx);
        mAppearanceGate.step(request, SystemClock.uptimeMillis(), new AppearanceGate.Backend() {
            @Override public boolean apply(String request, boolean eink) {
                if (!request.equals(Dualux.get(Dualux.PREPARE, ""))) return false;
                mAppearanceStarted = SystemClock.elapsedRealtime(); mAppearanceStages = -1;
                Log.i(Dualux.TAG, "appearance " + request + " stage apply start_ms=" + mAppearanceStarted);
                // WMS receives the atomic target before the theme Binder call.
                Dualux.set(Dualux.APPEARANCE, request);
                notifyWindowProperties(request, false);
                boolean applied = appearance.update(eink, true);	// eink-round4: contrast after the switch
                Log.i(Dualux.TAG, "appearance " + request + " stage applied=" + applied
                        + " elapsed_ms=" + (SystemClock.elapsedRealtime() - mAppearanceStarted));
                return applied;
            }
            @Override public boolean ready(String request, boolean eink) {
                if (!currentAppearance(request)) return false;
                boolean theme = appearance.ready(eink);
                boolean wallpaper = request.equals(Dualux.get(Dualux.WALLPAPER_READY, ""));
                boolean frame = request.equals(Dualux.get(Dualux.FRAME_READY, ""));
                int stages = (theme ? 1 : 0) | (wallpaper ? 2 : 0) | (frame ? 4 : 0);
                String reason = appearance.readyReason();
                if (stages != mAppearanceStages || !reason.equals(mAppearanceReason)) {
                    mAppearanceStages = stages;
                    mAppearanceReason = reason;
                    Log.i(Dualux.TAG, "appearance " + request + " stage theme=" + theme
                            + " wallpaper=" + wallpaper + " frame=" + frame + " reason=" + reason + " elapsed_ms="
                            + (SystemClock.elapsedRealtime() - mAppearanceStarted));
                }
                if (!theme || !currentAppearance(request)) return false;
                if (!request.equals(Dualux.get(Dualux.THEME_READY, ""))) {
                    Dualux.set(Dualux.THEME_READY, request);
                }
                notifyWindowProperties(request, true);
                return Dualux.getInt(Dualux.WALLPAPER_SYNC, 0) == 0
                        || (wallpaper && frame);
            }
            @Override public void acknowledge(String request) {
                if (!currentAppearance(request)) return;
                Dualux.set(Dualux.P_READY, request);
                Log.i(Dualux.TAG, "appearance ready " + request);
            }
        });
    }

    private boolean currentAppearance(String request) {
        return request.equals(Dualux.get(Dualux.PREPARE, ""))
                && request.equals(Dualux.get(Dualux.APPEARANCE, ""));
    }

    private void notifyWindowProperties(String request, boolean themeReady) {
        mWindowPropertyNotifier.published(request, themeReady, new WindowPropertyNotifier.Backend() {
            @Override public boolean systemUid() { return Process.myUid() == Process.SYSTEM_UID; }
            @Override public String prepare() { return Dualux.get(Dualux.PREPARE, ""); }
            @Override public String appearance() { return Dualux.get(Dualux.APPEARANCE, ""); }
            @Override public String themeReady() { return Dualux.get(Dualux.THEME_READY, ""); }
            @Override public void notifyWindow(String pair, boolean ready) {
                // Unlike local reportSyspropChanged(), this dispatches callbacks in system_server (WM) and, because
                // only ActivityManagerService.onTransact fans SYSPROPS_TRANSACTION out to every app process, in
                // SystemUI too (keyguard re-theme callback of frameworks/base 0005: the "window" binder reached
                // system_server only, so the keyguard kept its LCD text colour after a switch).
                Parcel data = null;
                try {
                    IBinder window = ServiceManager.checkService(Context.ACTIVITY_SERVICE);
                    if (window == null || !WindowPropertyNotifier.current(pair, ready, this)) return;
                    data = Parcel.obtain();
                    boolean queued = window.transact(IBinder.SYSPROPS_TRANSACTION, data, null,
                            IBinder.FLAG_ONEWAY);
                    Log.i(Dualux.TAG, "appearance " + pair + " WM notify phase="
                            + (ready ? "theme" : "target") + " queued=" + queued
                            + " elapsed_ms=" + (SystemClock.elapsedRealtime() - mAppearanceStarted));
                } catch (RemoteException | RuntimeException ex) {
                    Log.w(Dualux.TAG, "appearance " + pair + " WM notify failed", ex);
                } finally {
                    if (data != null) data.recycle();
                }
            }
        });
    }

    /** eink-round11 reader sleep: a6l_dualux may put Android to sleep between pages only when waking it shows the
     * reader again, i.e. no keyguard at all (Screen lock: None). A swipe or secure keyguard would come up at every
     * wake-up and take the page turn; the system UID cannot use the KeyguardLock API. */
    private String mReaderOk, mReaderFg;
    /** eink-round9: the custom reader list lives in the app's device-protected preferences (a property holds 91 chars). */
    static String readerList(Context c) {
        return c.createDeviceProtectedStorageContext().getSharedPreferences("per_screen", Context.MODE_PRIVATE).getString("reader_list", "");
    }
    static void setReaderList(Context c, String list) {
        c.createDeviceProtectedStorageContext().getSharedPreferences("per_screen", Context.MODE_PRIVATE).edit().putString("reader_list", list).apply();
    }
    /** eink-round9: the foreground app, for the reader-sleep allowlist (system uid: all tasks are visible). */
    @SuppressWarnings("deprecation")
    private String foregroundPackage() {
        try {
            android.app.ActivityManager am = mCtx.getSystemService(android.app.ActivityManager.class);
            java.util.List<android.app.ActivityManager.RunningTaskInfo> t = am == null ? null : am.getRunningTasks(1);
            if (t == null || t.isEmpty() || t.get(0).topActivity == null) return null;
            return t.get(0).topActivity.getPackageName();
        } catch (RuntimeException e) {
            return null;
        }
    }
    private void publishReaderForeground() {
        String v, pkg = null, mode = Dualux.get(Dualux.READER_APPS, "readers");
        if (!"1".equals(Dualux.get(Dualux.READER_SLEEP, "0")) || !Dualux.isEink()) v = "0";	// nothing to arm
        else v = ReaderApps.allowed(pkg = foregroundPackage(), mode, readerList(mCtx)) ? "1" : "0";
        if (v.equals(mReaderFg)) return;
        mReaderFg = v;
        Dualux.set(Dualux.P_READER_FG, v);
        if (pkg != null || "1".equals(v)) Log.i(Dualux.TAG, "reader sleep " + ("1".equals(v) ? "armed" : "not armed") + " for " + pkg + " (reader_apps=" + mode + ")");
    }
    private void publishReaderOk() {
        publishReaderForeground();
        boolean ok;
        try {
            ok = new com.android.internal.widget.LockPatternUtils(mCtx).isLockScreenDisabled(android.os.UserHandle.myUserId());
        } catch (RuntimeException e) {
            ok = false;
        }
        String v = ok ? "1" : "0";
        if (v.equals(mReaderOk)) return;
        mReaderOk = v;
        Dualux.set(Dualux.P_READER_OK, v);
        Log.i(Dualux.TAG, "reader sleep " + (ok ? "allowed (no keyguard)" : "blocked: a keyguard is set (Screen lock must be None)"));
    }

    private void checkBookkeeping() {
        boolean running = Dualux.daemonRunning();
        // eink-round6f: prepare read on both sides of the state, and a settle time after any switch activity
        String p1 = Dualux.get(Dualux.PREPARE, ""); String screenNow = screen(); String p2 = Dualux.get(Dualux.PREPARE, "");
        long nowMs = SystemClock.elapsedRealtime();
        if (!p1.isEmpty() || !p2.isEmpty() || !screenNow.equals(mContrastScreen)) { mLastSwitchActivity = nowMs; mContrastScreen = screenNow; }
        PerScreenAppearance.get(mCtx).update(running && "eink".equals(screenNow),
                !AppearanceGate.contrastMayChange(p1.isEmpty() ? p2 : p1, mLastSwitchActivity, nowMs));
        if (!running) return;
        reconcileAppearance();
        String now = screen();
        if (now.equals(mLastScreen)) return;
        String old = mLastScreen;
        mLastScreen = now;
        if (Dualux.getInt(Dualux.P_PER_SCREEN, 1) == 0) return;
        ContentResolver cr = mCtx.getContentResolver();
        boolean auto = Settings.System.getInt(cr, Settings.System.SCREEN_BRIGHTNESS_MODE, 0) != 0;
        SharedPreferences.Editor e = mPrefs.edit();
        float b = getBrightness();
        if (!auto && b >= 0) e.putFloat("brightness_" + old, b);
        e.putInt("timeout_" + old, Settings.System.getInt(cr, Settings.System.SCREEN_OFF_TIMEOUT, 60000));
        e.apply();
        if (!auto && mPrefs.contains("brightness_" + now)) setBrightness(mPrefs.getFloat("brightness_" + now, 0.5f));
        int def = "eink".equals(now) ? 120000 : -1;   // first time on the e-ink: 2 min (e-paper costs nothing to show)
        int to = mPrefs.getInt("timeout_" + now, def);
        if (to > 0) Settings.System.putInt(cr, Settings.System.SCREEN_OFF_TIMEOUT, to);
        Log.i(Dualux.TAG, "screen " + old + " -> " + now + ": brightness " + b + " saved, timeout " + to);
    }

    /** eink-round2: after a daemon fail-open the WM target may still name the previous screen (rear white wallpaper
     * over the LCD). Publish a fresh target for the actual screen and nudge WM's property callbacks once. */
    private String mReconcileSeen = "";
    private void reconcileAppearance() {
        String current = Dualux.get(Dualux.APPEARANCE, "");
        String screen = screen();
        String fix = AppearanceGate.reconcile(current, Dualux.get(Dualux.PREPARE, ""), screen,
                SystemClock.elapsedRealtime());
        // The daemon publishes the new state just before its prepare: act only on a mismatch seen on two polls.
        String seen = fix == null ? "" : current + "|" + screen;
        boolean stable = !seen.isEmpty() && seen.equals(mReconcileSeen);
        mReconcileSeen = seen;
        if (!stable) return;
        mReconcileSeen = "";
        Dualux.set(Dualux.APPEARANCE, fix);
        Log.w(Dualux.TAG, "appearance target '" + current + "' did not match the screen after a fail-open: " + fix);
        if (Process.myUid() != Process.SYSTEM_UID) return;
        Parcel data = null;
        try {
            IBinder window = ServiceManager.checkService(Context.ACTIVITY_SERVICE);	// AMS: system_server + every app
            if (window == null) return;
            data = Parcel.obtain();
            window.transact(IBinder.SYSPROPS_TRANSACTION, data, null, IBinder.FLAG_ONEWAY);
        } catch (RemoteException | RuntimeException ex) {
            Log.w(Dualux.TAG, "appearance " + fix + " WM notify failed", ex);
        } finally {
            if (data != null) data.recycle();
        }
    }

    // DisplayManager.getBrightness/setBrightness(int, float) are @hide/@SystemApi (CONTROL_DISPLAY_BRIGHTNESS); fall back to
    // the legacy 0..255 Settings.System value when reflection fails.
    private float getBrightness() {
        try {
            DisplayManager dm = mCtx.getSystemService(DisplayManager.class);
            Method m = DisplayManager.class.getMethod("getBrightness", int.class);
            return (float) m.invoke(dm, Display.DEFAULT_DISPLAY);
        } catch (ReflectiveOperationException | RuntimeException ex) {
            int v = Settings.System.getInt(mCtx.getContentResolver(), Settings.System.SCREEN_BRIGHTNESS, -1);
            return v < 0 ? -1 : v / 255f;
        }
    }

    private void setBrightness(float b) {
        try {
            DisplayManager dm = mCtx.getSystemService(DisplayManager.class);
            Method m = DisplayManager.class.getMethod("setBrightness", int.class, float.class);
            m.invoke(dm, Display.DEFAULT_DISPLAY, b);
        } catch (ReflectiveOperationException | RuntimeException ex) {
            Settings.System.putInt(mCtx.getContentResolver(), Settings.System.SCREEN_BRIGHTNESS, Math.round(b * 255));
        }
    }
}
