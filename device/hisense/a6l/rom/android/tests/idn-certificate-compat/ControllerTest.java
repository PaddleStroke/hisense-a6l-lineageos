package com.android.settings.applications.appinfo;

import android.app.ActivityManager;
import android.app.Application;
import android.content.ContentResolver;
import android.os.Build;
import android.os.UserManager;
import android.security.keystore.A6lBootloaderCompatPolicy;
import androidx.preference.TwoStatePreference;

public final class ControllerTest {
    private static int assertions;
    private static void check(boolean value,String name) {
        if(!value)throw new AssertionError(name);
        assertions++;
    }
    public static void main(String[] args) {
        var context=new Application();
        var c=new BootloaderCompatPreferenceController(context,"a6l_bootloader_compat");
        var p=new TwoStatePreference();
        check(!c.isAvailable(),"unbound app unavailable");
        c.updateState(null);
        c.mAppEntry=new AppInfoPreferenceControllerBase.Entry();
        check(c.isAvailable(),"regular app available");
        c.updateState(p);check(!p.checked,"other apps initially off");
        check(c.onPreferenceChange(p,true),"enable succeeds");
        check(ActivityManager.INSTANCE.stops==1&&ActivityManager.INSTANCE.lastUser==0
                &&"other.app".equals(ActivityManager.INSTANCE.lastPackage),"only intended app/user stopped");
        c.updateState(p);check(p.checked,"UI reflects stored on");
        check(c.onPreferenceChange(p,false),"disable succeeds");
        c.updateState(p);check(!p.checked,"UI reflects stored off");
        UserManager.INSTANCE.restricted=true;c.updateState(p);
        check(!p.enabled&&!c.onPreferenceChange(p,true),"admin restriction respected");
        UserManager.INSTANCE.restricted=false;
        int stopped=ActivityManager.INSTANCE.stops;ContentResolver.failWrite=true;
        check(!c.onPreferenceChange(p,true)&&ActivityManager.INSTANCE.stops==stopped,"failed write does not stop app");
        ContentResolver.failWrite=false;ActivityManager.INSTANCE.fail=true;
        check(!c.onPreferenceChange(p,true),"force stop failure reported");
        check(!A6lBootloaderCompatPolicy.isEnabled(context,"other.app"),"failed apply rolls choice back");
        ActivityManager.INSTANCE.fail=false;
        c.mAppEntry.info.uid=1010123;
        check(c.onPreferenceChange(p,true),"profile enable succeeds");
        check(ActivityManager.INSTANCE.lastUser==10,"profile app stopped in correct user");
        check(!A6lBootloaderCompatPolicy.isEnabled(context,"other.app"),"profile choice leaves user0 off");
        check(A6lBootloaderCompatPolicy.isEnabled(new Application(10),"other.app"),"profile choice stored for user10");
        c.mAppEntry.info.uid=1000;check(!c.isAvailable(),"core system process excluded");
        c.mAppEntry.info.uid=10123;c.mAppEntry.info.instant=true;
        check(!c.isAvailable(),"instant app excluded");c.mAppEntry.info.instant=false;
        Build.DEVICE="other";check(!c.isAvailable(),"other device excluded");Build.DEVICE="a6l";
        check(!c.onPreferenceChange(p,"wrong type"),"invalid preference input rejected");
        System.out.println("CONTROLLER_TEST_PASS assertions="+assertions);
    }
}
