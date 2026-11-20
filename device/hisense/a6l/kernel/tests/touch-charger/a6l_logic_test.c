/* Host logic test of the A6L block of the patched edt-ft5x06.c (wake-touch-20261011). The code under test is the
 * real source text, extracted by run-tests.sh into gen/edt_types.h (defines, enums, struct) and gen/edt_a6l.c
 * (edt_ft5x06_report_points .. edt_ft5x06_ts_isr). The kernel API is mocked in mock_kernel.h. */
#include "mock_kernel.h"

unsigned long jiffies = 100000;
struct workqueue_struct *system_wq;
int log_quiet;
struct device_node mock_panel_node = { "mdss,ft8719-tianma-1080x2340", 0xfd, 0 };
int mock_panel_prepared = 1, mock_add_follower_ret;
int mock_read_ret, mock_reads;
u8 mock_buf[63];
int mock_reg8b, mock_write_fail, mock_read8b_override = -1, mock_reg_writes, mock_reg_writes_lcd_off;
bool mock_lcd_powered = true;
struct power_supply *mock_psy[4]; int mock_npsy;
struct notifier_block *mock_psy_nb;
static const struct power_supply_desc DESC_BATT = { POWER_SUPPLY_TYPE_BATTERY }, DESC_USB = { POWER_SUPPLY_TYPE_USB };
/* the A6L set: qcom-battery (fuel gauge, also reports "online"), pm660-charger (USB type), a device-scope peripheral */
static struct power_supply PSY_BATT = { &DESC_BATT, 1, 1, 0, 0 }, PSY_CHG = { &DESC_USB, 0, 1, 0, 0 },
			   PSY_PERIPH = { &DESC_USB, 1, 1, POWER_SUPPLY_SCOPE_DEVICE, 1 };

#include "gen/edt_types.h"
#include "gen/edt_a6l.c"

static struct { char what[8]; int slot, a, b; } ev[4096];
static int nev;
void mock_event(const char *what, int slot, int a, int b)
{
	if (nev < 4096) { snprintf(ev[nev].what, sizeof ev[nev].what, "%s", what); ev[nev].slot = slot; ev[nev].a = a; ev[nev].b = b; nev++; }
}
static int count(const char *w) { int n = 0; for (int i = 0; i < nev; i++) n += !strcmp(ev[i].what, w); return n; }

static struct edt_ft5x06_ts_data T;
static struct input_mt MT;
static struct input_dev IN;
static struct i2c_client CL;
static struct device_node TN = { "focaltech,ft8719", 0x80, 0 };
static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("  FAIL %s:%d: ", __func__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void setup(bool a6l)
{
	memset(&T, 0, sizeof T); memset(&MT, 0, sizeof MT); memset(ev, 0, sizeof ev); nev = 0; mock_reads = 0; mock_read_ret = 0;
	MT.num_slots = 10; for (int i = 0; i < 10; i++) MT.slots[i].trkid = -1;
	IN.mt = &MT; T.input = &IN; T.client = &CL; CL.dev.of_node = &TN; TN.has_panel = 0;
	T.max_support_points = 10; T.point_len = 6; T.tdata_offset = 3; T.tdata_len = 63; T.version = GENERIC_FT;
	mock_panel_prepared = 1; mock_add_follower_ret = 0;
	mock_reg8b = 0; mock_write_fail = 0; mock_read8b_override = -1; mock_reg_writes = 0; mock_reg_writes_lcd_off = 0;
	mock_lcd_powered = true; mock_psy_nb = NULL; a6l_charger = true; a6l_chg_off_ms = 1000;
	PSY_CHG.online = 0; mock_psy[0] = &PSY_BATT; mock_psy[1] = &PSY_CHG; mock_psy[2] = &PSY_PERIPH; mock_npsy = 3;
	if (a6l) edt_a6l_init(&T);
}
struct pt { int type, id, x, y; };
static void frame(int n, const struct pt *p, int np)
{
	memset(mock_buf, 0xff, sizeof mock_buf); mock_buf[0] = 0; mock_buf[1] = 0; mock_buf[2] = (u8)n;
	for (int i = 0; i < np; i++) {
		u8 *b = &mock_buf[3 + 6 * i];
		b[0] = (u8)(p[i].type << 6 | ((p[i].x >> 8) & 0x0f)); b[1] = (u8)p[i].x;
		b[2] = (u8)(p[i].id << 4 | ((p[i].y >> 8) & 0x0f)); b[3] = (u8)p[i].y; b[4] = 0; b[5] = 0;
	}
}
static void irq(void) { edt_ft5x06_ts_isr(0, &T); }
static void run_works(void)
{
	for (int k = 0; k < 8; k++) {
		if (T.a6l_work.pending && !time_before(jiffies, T.a6l_work.due)) { T.a6l_work.pending = 0; T.a6l_work.work.fn(&T.a6l_work.work); continue; }
		if (T.a6l_follow_work.pending && !time_before(jiffies, T.a6l_follow_work.due)) { T.a6l_follow_work.pending = 0; T.a6l_follow_work.work.fn(&T.a6l_follow_work.work); continue; }
		if (T.a6l_chg_work.pending && !time_before(jiffies, T.a6l_chg_work.due)) { T.a6l_chg_work.pending = 0; T.a6l_chg_work.work.fn(&T.a6l_chg_work.work); continue; }
		break;
	}
}
static void advance(unsigned int ms) { for (unsigned int i = 0; i < ms; i++) { jiffies++; run_works(); } }
static void follow(void) { edt_a6l_add_panel_property(&T); edt_a6l_follow(&T); }
static void lcd_off(void) { T.a6l_follower.funcs->panel_unpreparing(&T.a6l_follower); mock_lcd_powered = false; }
/* the panel driver resets the TDDI at every power-on: the controller's 0x8b is back to 0 */
static void lcd_on(void) { mock_lcd_powered = true; mock_reg8b = 0; T.a6l_follower.funcs->panel_prepared(&T.a6l_follower); }

/* the 10/11 Oct failure: a contact the controller never lifts survives the LCD off/on; the next finger reuses id 0 */
static void t_upstream_stale_slot(void)
{
	setup(false);
	frame(1, (struct pt[]){{2, 0, 1014, 2212}}, 1); irq();		/* contact at the bottom right, then the LCD goes off */
	frame(1, (struct pt[]){{0, 0, 540, 1900}}, 1); irq();		/* after the wake: the user's finger, id 0 again */
	frame(1, (struct pt[]){{2, 0, 540, 1400}}, 1); irq();
	CHECK(count("down") == 1, "upstream: expected ONE tracking id for two touches (the bug), got %d downs", count("down"));
	printf("  upstream driver: %d down / %d up for two separate touches -> the swipe is a move of the stale pointer\n",
	       count("down"), count("up"));
}

static void t_lcd_off_on_lifts_and_new_touch_is_new(void)
{
	setup(true); follow();
	CHECK(T.a6l_following && T.a6l_lcd_on, "follow: following=%d lcd_on=%d", T.a6l_following, T.a6l_lcd_on);
	CHECK(TN.has_panel, "panel property added");
	advance(100);
	frame(1, (struct pt[]){{2, 0, 1014, 2212}}, 1); irq();
	CHECK(count("down") == 1, "contact reported");
	lcd_off();
	CHECK(count("up") == 1 && T.a6l_st.lifted_lcd == 1, "lifted at LCD off: up=%d lifted=%u", count("up"), T.a6l_st.lifted_lcd);
	int r = mock_reads; irq(); irq();
	CHECK(mock_reads == r && T.a6l_st.off_irqs == 2, "no I2C while the LCD is off (reads %d->%d, off_irqs %u)", r, mock_reads, T.a6l_st.off_irqs);
	advance(500); lcd_on();
	frame(1, (struct pt[]){{0, 0, 300, 300}}, 1); irq();		/* garbage in the settle window */
	CHECK(T.a6l_st.settle == 1 && count("down") == 1, "settle frame dropped (settle=%u downs=%d)", T.a6l_st.settle, count("down"));
	advance(a6l_settle_ms + 20);					/* the kick read happened, discarded */
	CHECK(count("down") == 1, "kick read reported nothing (downs=%d)", count("down"));
	frame(1, (struct pt[]){{0, 0, 540, 1900}}, 1); irq();
	frame(1, (struct pt[]){{2, 0, 540, 1400}}, 1); irq();
	CHECK(count("down") == 2 && MT.slots[0].trkid == 1, "the new finger has a new tracking id (downs=%d trkid=%d)", count("down"), MT.slots[0].trkid);
	frame(0, (struct pt[]){{1, 0, 540, 1400}}, 1); irq();
	CHECK(count("up") == 2 && edt_a6l_active(&T) == 0, "lift reported");
}

static void t_replay_of_pre_off_frame_dropped(void)
{
	setup(true); follow(); advance(100);
	struct pt grip[] = {{2, 0, 765, 1652}, {2, 1, 25, 993}};
	frame(2, grip, 2); irq();
	CHECK(count("down") == 2, "two contacts");
	lcd_off(); CHECK(count("up") == 2, "both lifted at off");
	advance(1000); lcd_on(); advance(a6l_settle_ms + 20);
	frame(2, grip, 2); irq();						/* the controller replays its last pre-off frame */
	CHECK(T.a6l_st.replay == 1 && count("down") == 2, "replay dropped (replay=%u downs=%d)", T.a6l_st.replay, count("down"));
	frame(1, (struct pt[]){{0, 0, 540, 2000}}, 1); irq();
	CHECK(count("down") == 3 && !T.a6l_replay_guard, "first new frame reported, guard off");
	frame(2, grip, 2); irq();						/* identical data later is real again */
	CHECK(T.a6l_st.replay == 1, "guard only until the first new frame");
}

static void t_point_report_check(void)
{
	setup(true); follow(); advance(100);
	frame(1, (struct pt[]){{2, 0, 500, 1500}}, 1); irq();
	advance(a6l_prc_ms - 1);
	CHECK(edt_a6l_active(&T) == 1, "still down before the timeout");
	advance(5);
	CHECK(edt_a6l_active(&T) == 0 && T.a6l_st.prc_lifted == 1, "lifted after %u ms of silence (prc_lifted=%u)", a6l_prc_ms, T.a6l_st.prc_lifted);
	/* lost edge: silence, but the controller has new data */
	frame(1, (struct pt[]){{0, 0, 500, 1500}}, 1); irq();
	frame(1, (struct pt[]){{2, 0, 500, 1300}}, 1);			/* no interrupt for this one */
	advance(a6l_prc_ms + 5);
	CHECK(T.a6l_st.prc_recovered == 1 && edt_a6l_active(&T) == 1 && MT.slots[0].y == 1300,
	      "lost edge recovered (recovered=%u active=%u y=%d)", T.a6l_st.prc_recovered, edt_a6l_active(&T), MT.slots[0].y);
}

static void t_held_finger_with_interrupts_not_lifted(void)
{
	setup(true); follow(); advance(100);
	frame(1, (struct pt[]){{0, 0, 500, 1500}}, 1); irq();
	frame(1, (struct pt[]){{2, 0, 500, 1500}}, 1);
	for (int i = 0; i < 300; i++) { advance(10); irq(); }			/* 3 s long press, 100 Hz reports */
	CHECK(edt_a6l_active(&T) == 1 && count("up") == 0 && T.a6l_st.prc_lifted == 0, "held finger kept (ups=%d)", count("up"));
}

static void t_drop_unused_and_sanity(void)
{
	setup(true); follow(); advance(100);
	frame(2, (struct pt[]){{0, 0, 100, 100}, {0, 1, 900, 900}}, 2); irq();
	frame(1, (struct pt[]){{2, 0, 110, 110}}, 1); irq();		/* id 1 missing from the frame, no lift event */
	CHECK(edt_a6l_active(&T) == 1 && count("up") == 1, "missing contact lifted (active=%u ups=%d)", edt_a6l_active(&T), count("up"));
	memset(mock_buf, 0, sizeof mock_buf); irq();			/* all-zero buffer: n=0 with "down" entries */
	CHECK(T.a6l_st.abnormal == 1 && edt_a6l_active(&T) == 1, "implausible frame dropped, contact kept");
	memset(mock_buf, 0xff, sizeof mock_buf); irq();			/* 0xff buffer: controller restarted */
	CHECK(T.a6l_st.reset == 1 && edt_a6l_active(&T) == 0, "0xff frame lifts everything");
	mock_read_ret = -13; irq();
	CHECK(T.a6l_st.read_errors == 1, "read error counted");
}

static void t_follow_variants(void)
{
	setup(true); mock_panel_prepared = 0; follow();
	CHECK(T.a6l_following && !T.a6l_lcd_on, "LCD off at registration: no reads until prepared");
	int r = mock_reads; irq(); CHECK(mock_reads == r, "no read");
	lcd_on(); CHECK(T.a6l_lcd_on, "on after prepared");
	setup(true); mock_add_follower_ret = -EPROBE_DEFER; follow();
	CHECK(!T.a6l_following && T.a6l_lcd_on && T.a6l_follow_work.pending, "defer: retry scheduled, upstream behaviour meanwhile");
	mock_add_follower_ret = 0; advance(1001);
	CHECK(T.a6l_following, "retry succeeded");
	setup(true); TN.has_panel = 1; follow();
	CHECK(T.a6l_following, "DT phandle used as is");
}

static void t_teardown(void)
{
	setup(true); follow(); advance(100);
	frame(1, (struct pt[]){{0, 0, 500, 1500}}, 1); irq();
	edt_a6l_teardown(&T);
	CHECK(edt_a6l_active(&T) == 0 && !T.a6l_work.pending && T.a6l_dying, "teardown lifts, no work left");
	irq(); CHECK(!T.a6l_work.pending, "no re-arm after teardown");
}

/* ---- touch-charger-20261016: charger mode (reg 0x8b) ---- */
static void probe(void) { setup(true); follow(); edt_a6l_charger_start(&T); advance(1); }
static void plug(int on, struct power_supply *who)
{
	PSY_CHG.online = on;
	CHECK(mock_psy_nb && mock_psy_nb->notifier_call, "notifier registered");
	if (mock_psy_nb) mock_psy_nb->notifier_call(mock_psy_nb, PSY_EVENT_PROP_CHANGED, who ? who : &PSY_CHG);
}

static void t_charger_probe_and_plug(void)
{
	probe();
	CHECK(T.a6l_psy_registered && T.a6l_chg == 0 && mock_reg_writes == 0, "probe unplugged: state 0 known, nothing written (chg=%d writes=%d)", T.a6l_chg, mock_reg_writes);
	CHECK(!T.a6l_chg_work.pending, "no work left after the initial run");
	advance(500);
	plug(1, NULL); advance(1);
	CHECK(T.a6l_chg == 1 && mock_reg8b == 1 && T.a6l_chg_applied && T.a6l_st.chg_writes == 1, "plug-in with the LCD on: 0x8b=1 at once (reg=%d writes=%u)", mock_reg8b, T.a6l_st.chg_writes);
	plug(1, NULL); advance(1);
	CHECK(mock_reg_writes == 1, "repeated online=1 events: no second write (%d)", mock_reg_writes);
	/* probe with the charger already plugged in: written A6L_CHG_APPLY_MS after the LCD-on seen at registration */
	setup(true); PSY_CHG.online = 1; follow(); edt_a6l_charger_start(&T); advance(1);
	CHECK(T.a6l_chg == 1 && mock_reg8b == 0, "probe plugged in: state 1, not written before the settle");
	advance(A6L_CHG_APPLY_MS);
	CHECK(mock_reg8b == 1 && T.a6l_st.chg_writes == 1, "probe plugged in: written after %u ms (reg=%d)", A6L_CHG_APPLY_MS, mock_reg8b);
}

static void t_charger_survives_lcd_off_on_and_restart(void)
{
	probe(); advance(500); plug(1, NULL); advance(1);
	lcd_off();
	CHECK(!T.a6l_chg_applied, "LCD off: the controller loses 0x8b");
	advance(3000); lcd_on();
	advance(A6L_CHG_APPLY_MS - 2);
	CHECK(mock_reg8b == 0, "not written before A6L_CHG_APPLY_MS after the LCD on");
	advance(3);
	CHECK(mock_reg8b == 1 && T.a6l_st.chg_writes == 2, "re-applied after the LCD on (reg=%d writes=%u)", mock_reg8b, T.a6l_st.chg_writes);
	/* charger plugged while the LCD is off: logged, no I2C, written after the LCD on */
	plug(0, NULL); advance(a6l_chg_off_ms + 5);
	CHECK(T.a6l_chg == 0 && mock_reg8b == 0, "unplug applied");
	lcd_off(); plug(1, NULL); advance(10);
	CHECK(T.a6l_chg == 1 && mock_reg_writes_lcd_off == 0, "LCD off: state follows, no I2C (lcd-off writes=%d)", mock_reg_writes_lcd_off);
	advance(2000); lcd_on(); advance(A6L_CHG_APPLY_MS + 1);
	CHECK(mock_reg8b == 1, "written after the next LCD on");
	/* controller restart seen as an all-0xff frame: 0x8b written again */
	advance(1000); mock_reg8b = 0; memset(mock_buf, 0xff, sizeof mock_buf); irq();
	CHECK(T.a6l_st.reset == 1 && !T.a6l_chg_applied, "0xff frame: 0x8b marked lost");
	advance(A6L_CHG_APPLY_MS + 1);
	CHECK(mock_reg8b == 1, "re-applied after the restart frame");
}

static void t_charger_unplug_debounce(void)
{
	probe(); advance(500); plug(1, NULL); advance(1);
	plug(0, NULL); advance(300); plug(1, NULL); advance(a6l_chg_off_ms + 50);	/* USB host enumeration glitch */
	CHECK(T.a6l_chg == 1 && mock_reg8b == 1 && mock_reg_writes == 1, "300 ms online=0 glitch ignored (writes=%d)", mock_reg_writes);
	plug(0, NULL); advance(a6l_chg_off_ms - 10);
	CHECK(mock_reg8b == 1, "unplug not applied before a6l_chg_off_ms");
	advance(20);
	CHECK(T.a6l_chg == 0 && mock_reg8b == 0 && !T.a6l_chg_applied, "unplug: 0x8b=0 after a6l_chg_off_ms");
}

static void t_charger_filters(void)
{
	probe(); advance(500);
	plug(0, &PSY_BATT);
	CHECK(!T.a6l_chg_work.pending, "battery (fuel gauge) events are ignored");
	PSY_CHG.online = 0; mock_npsy = 3; plug(0, &PSY_PERIPH); advance(5);
	CHECK(T.a6l_chg == 0, "online battery and device-scope peripheral do not count as a charger");
	mock_psy_nb->notifier_call(mock_psy_nb, 99, &PSY_CHG);
	CHECK(!T.a6l_chg_work.pending, "other events ignored");
	/* no charger driver loaded (persist.vendor.a6l.charger != 1): only the battery -> 0 */
	setup(true); mock_npsy = 1; follow(); edt_a6l_charger_start(&T); advance(1);
	CHECK(T.a6l_chg == 0 && mock_reg_writes == 0, "no external supply registered: charger mode 0, nothing written");
}

static void t_charger_disabled(void)
{
	setup(true); a6l_charger = false; PSY_CHG.online = 1; follow(); edt_a6l_charger_start(&T); advance(1000);
	CHECK(T.a6l_chg == 1 && mock_reg_writes == 0, "a6l_charger=0: state logged, never written (writes=%d)", mock_reg_writes);
	lcd_off(); lcd_on(); advance(1000);
	CHECK(mock_reg_writes == 0, "a6l_charger=0: nothing at LCD on either");
}

static void t_charger_write_errors(void)
{
	probe(); advance(500);
	mock_write_fail = 2; plug(1, NULL); advance(1);
	CHECK(mock_reg8b == 0 && T.a6l_st.chg_errors == 1, "first write failed");
	advance(2 * A6L_CHG_RETRY_MS + 2);
	CHECK(mock_reg8b == 1 && T.a6l_st.chg_errors == 2 && T.a6l_chg_applied, "retried until written (errors=%u reg=%d)", T.a6l_st.chg_errors, mock_reg8b);
	/* the bus is dead: bounded retries, no work left, tried again at the next LCD on */
	lcd_off(); mock_write_fail = 1000; lcd_on(); advance(A6L_CHG_APPLY_MS + A6L_CHG_TRIES * A6L_CHG_RETRY_MS + 100);
	CHECK(T.a6l_chg_tries == A6L_CHG_TRIES && !T.a6l_chg_work.pending && T.a6l_chg_applied == -1, "gave up after %d tries", A6L_CHG_TRIES);
	mock_write_fail = 0; lcd_off(); lcd_on(); advance(A6L_CHG_APPLY_MS + 1);
	CHECK(mock_reg8b == 1 && T.a6l_chg_applied, "next LCD on: written again");
	/* 0x8b read-back mismatch: bounded retries, never reported as applied */
	lcd_off(); mock_read8b_override = 0; lcd_on(); int w = mock_reg_writes;
	advance(A6L_CHG_APPLY_MS + A6L_CHG_TRIES * A6L_CHG_RETRY_MS + 100);
	CHECK(mock_reg_writes - w == A6L_CHG_TRIES && T.a6l_chg_applied == -1 && !T.a6l_chg_work.pending, "unreadable 0x8b: %d writes, not verified", mock_reg_writes - w);
	int stopped = mock_reg_writes;
	plug(1, NULL); advance(1000);
	CHECK(mock_reg_writes == stopped && T.a6l_chg_applied == -1, "read-back mismatch: later notification does not restart failed writes");
	mock_read8b_override = -1;
	plug(0, NULL); advance(a6l_chg_off_ms + 100);
	CHECK(mock_reg8b == 0 && T.a6l_chg_applied == 0, "unplug corrects a successful but unverified charger write");
	plug(1, NULL); advance(1);
	mock_read8b_override = -1; lcd_off(); lcd_on(); advance(A6L_CHG_APPLY_MS + 1);
	CHECK(T.a6l_chg_applied, "read-back verification recovers after the next reset");
	a6l_charger = false; plug(1, NULL); advance(1);
	CHECK(mock_reg8b == 0 && !T.a6l_chg_applied, "disable while applied: next supply notification clears the mode");
}

static void t_charger_teardown(void)
{
	probe(); advance(500); plug(1, NULL); lcd_off(); lcd_on();
	CHECK(T.a6l_chg_work.pending, "work pending before teardown");
	edt_a6l_teardown(&T);
	CHECK(!mock_psy_nb && !T.a6l_chg_work.pending, "teardown: notifier gone, no charger work");
	T.a6l_chg_work.work.fn(&T.a6l_chg_work.work);
	CHECK(!T.a6l_chg_work.pending, "a late run does nothing");
}

int main(void)
{
	log_quiet = getenv("A6L_TEST_VERBOSE") == NULL;
	t_upstream_stale_slot();
	t_lcd_off_on_lifts_and_new_touch_is_new();
	t_replay_of_pre_off_frame_dropped();
	t_point_report_check();
	t_held_finger_with_interrupts_not_lifted();
	t_drop_unused_and_sanity();
	t_follow_variants();
	t_teardown();
	t_charger_probe_and_plug();
	t_charger_survives_lcd_off_on_and_restart();
	t_charger_unplug_debounce();
	t_charger_filters();
	t_charger_disabled();
	t_charger_write_errors();
	t_charger_teardown();
	printf("%s: %d/%d checks passed\n", fails ? "FAILED" : "OK", checks - fails, checks);
	return fails != 0;
}
