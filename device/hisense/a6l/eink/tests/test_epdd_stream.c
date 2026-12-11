// SPDX-License-Identifier: Apache-2.0
/* S1 (11 Dec 2026, docs/review-20261211/eink.md 5.1) host test: streamed scan-out, pooled frame store, rail hold.
 * a6l_epdd's real exec_cmd()/run_update()/drive_job() with fake rails and page flips (A6L_EPDD_HOSTTEST hooks) and the
 * fake TCON library in content mode (every frame depends on picture, history, mode, temperature and frame number).
 * The flip hook records every page flip (idle frame or drive frame, which buffer, a hash of its pixels); the library
 * wrapper records a hash of every frame the library generated. PANEL SAFETY = the drive frames that reach the scan-out
 * are exactly the generated frames, each once and in order, whatever the timing; only idle frames may be added.
 *
 *   t_stream record CONFIG OUT PGMDIR   one fixed scenario (pictures from "gen_frames.py PGMDIR --epd"); writes
 *                                       OUT.frames (one line per drive frame) and OUT.digest (one line per update).
 *       Also builds against the source BEFORE S1 (-DA6L_EPDD_SRC='"file"'; configs serial, overlap): its OUT.frames
 *       must equal the new source's in every config, and tests/stream_golden.txt is its OUT.digest (serial).
 *       New source: serial (--overlap-gen 0), old (--stream 0), stream (generation never behind the scan-out),
 *       stream-slowgen (the same with 1.5 ms per frame), stream-free (free-running, 2 ms scan period),
 *       stream-under (generation slower than the scan-out after 6 frames: underruns, faults off).
 *   t_stream unit PGMDIR                underrun rule, faults, rails, error paths, recovery clear, memory, switch. */
#define A6L_EPDD_HOSTTEST 1
#ifndef A6L_TRACE_DIR
#define A6L_TRACE_DIR "s1_trace"
#endif
#define main a6l_epdd_main
#ifdef A6L_EPDD_SRC
#include A6L_EPDD_SRC
#else
#include "../src/a6l_epdd.c"
#endif
#undef main

void *Init_Eink_SWTcon(struct buf *ring, int n, uint32_t *cfg, void *flash, uint32_t size, void *info);
int ModeDecision_MirrorMode(struct buf *img, void *handle, int t1, int t2, int force, int mode);
uint8_t Update_Display_Image(struct buf *b, void *handle);
extern int fake_tcon_last_force, fake_tcon_last_mode, fake_tcon_content;

#define MAXU 8192
static int fails;
#define EXPECT(c, what) do { if (c) printf("ok   %s\n", what); else { printf("FAIL %s\n", what); fails++; } } while (0)
static uint64_t fh(const uint32_t *p) { uint64_t h = 1469598103934665603ULL; for (unsigned i = 0; i < FRAME / 4; i++) h = (h ^ p[i]) * 1099511628211ULL; return h; }

/* ---- the library, wrapped: hash of every generated frame, optional delay, optional gate (a frame that comes late) ---- */
static uint64_t (*gen_h)[MAXF]; static int gen_n[MAXU], gen_upd, gen_idx, rec = 1;
static int gen_delay_us, gen_delay_from;	/* delay per frame from frame index gen_delay_from on */
static pthread_mutex_t gmu = PTHREAD_MUTEX_INITIALIZER;
static int gate_at = -1, gate_need, gate_seen, gate_waiting;	/* frame gate_at is generated only after gate_need idle flips */
static int gen_aborted(void) {
#ifdef A6L_EPDD_S1
    struct gen_job *j = cur_job; if (!j) return 0;
    pthread_mutex_lock(&j->mu); int a = j->abort; pthread_mutex_unlock(&j->mu); return a;
#else
    return 0;
#endif
}
static int t_decide(struct buf *im, void *h, int t1, int t2, int force, int m) { gen_idx = 0; if (gen_upd + 1 < MAXU) gen_upd++; gen_n[gen_upd] = 0; return ModeDecision_MirrorMode(im, h, t1, t2, force, m); }
static uint8_t t_update(struct buf *b, void *h) {
    int idx = gen_idx++;
    if (gen_delay_us && idx >= gen_delay_from) usleep((useconds_t)gen_delay_us);
    if (idx == gate_at) {
        pthread_mutex_lock(&gmu); gate_waiting = 1; gate_seen = 0;
        while (gate_seen < gate_need) { pthread_mutex_unlock(&gmu); if (gen_aborted()) { pthread_mutex_lock(&gmu); break; } usleep(50); pthread_mutex_lock(&gmu); }
        gate_waiting = 0; gate_at = -1; pthread_mutex_unlock(&gmu);
    }
    uint8_t more = Update_Display_Image(b, h);
    if (rec && idx < MAXF) gen_h[gen_upd][idx] = fh(b->data);
    gen_n[gen_upd] = idx + 1;
    return more;
}

/* ---- rails, modeset, page flips ---- */
struct ev { int upd; char kind; uint64_t h; };	/* kind: I idle frame, A/B drive frame in fa/fb2 */
static struct ev *evs; static int nev, capev;
static int rails_on, n_on, n_off, on_err, off_err_count, n_modeset, power_on_ms, cold_upd[MAXU];
static int a6l_test_power(int on) {
    if (on) { n_on++; if (on_err) return -1; if (power_on_ms) usleep((useconds_t)power_on_ms * 1000); rails_on = 1; if (updates < MAXU) cold_upd[updates] = 1; return 0; }
    n_off++; if (off_err_count > 0) { off_err_count--; return -1; }
    rails_on = 0; return 0;
}
static int a6l_test_modeset(void) { n_modeset++; return 0; }
static double fake_suspended; static int suspend_at_drive = -1;
static double t_suspended(void) { return fake_suspended; }
static int f_upd, f_drive, f_idle, dark_flips;
static int fail_drive_at = -1, fail_idle_at = -1, fail_lost, gap_at_drive = -1, gap_idle_after = -1, slow_from_drive = -1, slow_ms;
static int vblank_us, vblank_grid_us, det;	/* det: the scan-out never outruns the generator, except at a gate */
static int a6l_test_flip(uint32_t id) {
    int drive = id != idle.id;
    if (updates != f_upd) { f_upd = updates; f_drive = f_idle = 0; }
    if (suspend_at_drive >= 0 && drive && f_drive == suspend_at_drive) { fake_suspended += 40; suspend_at_drive = -1; }
    if (fail_drive_at >= 0 && drive && f_drive == fail_drive_at) { fail_drive_at = -1; if (fail_lost) drm_lost = 1; return -1; }
    if (fail_idle_at >= 0 && !drive && f_idle == fail_idle_at) { fail_idle_at = -1; if (fail_lost) drm_lost = 1; return -1; }
    if (!rails_on) dark_flips++;	/* a page flip with the rails off: never in an update */
    if (gap_at_drive >= 0 && drive && f_drive == gap_at_drive) { gaps++; gap_at_drive = -1; }	/* the event of this flip came one vblank late */
    if (gap_idle_after >= 0 && !drive && f_drive == gap_idle_after) { gaps++; gap_idle_after = -1; }
    if (slow_from_drive >= 0 && drive && f_drive >= slow_from_drive) usleep((useconds_t)slow_ms * 1000);
    if (vblank_grid_us) { double P = vblank_grid_us / 1e6, t = now(), tick = ((long long)(t / P) + 1) * P; usleep((useconds_t)((tick - t) * 1e6)); }
    else if (vblank_us) usleep((useconds_t)vblank_us);
    if (rec) {
        if (nev == capev) { capev = capev ? capev * 2 : 4096; evs = realloc(evs, (size_t)capev * sizeof *evs); if (!evs) { printf("FAIL out of memory (events)\n"); exit(1); } }
        evs[nev].upd = updates; evs[nev].kind = !drive ? 'I' : id == fa.id ? 'A' : 'B'; evs[nev].h = drive ? fh(id == fa.id ? fa.map : fb2.map) : 0; nev++;
    }
    if (drive) f_drive++; else f_idle++;
#ifdef A6L_EPDD_S1
    struct gen_job *j = cur_job;
    if (j && j->stream) {
        pthread_mutex_lock(&gmu); if (!drive && gate_waiting && f_drive == gate_at) gate_seen++; pthread_mutex_unlock(&gmu);
        while (det) {	/* the next vblank comes only when the next frame exists (or the update is over, or a gate holds it back) */
            pthread_mutex_lock(&j->mu); int ready = j->produced > j->consumed || j->done || j->fail || j->abort; pthread_mutex_unlock(&j->mu);
            pthread_mutex_lock(&gmu); int blocked = gate_waiting && gate_seen < gate_need; pthread_mutex_unlock(&gmu);
            if (ready || blocked) break;
            usleep(50);
        }
    }
#endif
    return 0;
}
struct shape { int before, drive, inner, after, order_ok, first_inner_at; };
static struct shape analyze(int upd) {	/* the flips of one update against the frames the library generated for it */
    struct shape s = {0, 0, 0, 0, 1, -1}; int pend = 0;
    for (int i = 0; i < nev; i++) {
        if (evs[i].upd != upd) continue;
        if (evs[i].kind == 'I') { if (!s.drive) s.before++; else pend++; continue; }
        if (pend) { if (s.first_inner_at < 0) s.first_inner_at = s.drive; s.inner += pend; pend = 0; }
        if (s.drive >= gen_n[upd] || evs[i].h != gen_h[upd][s.drive] || evs[i].kind != ((s.drive & 1) ? 'B' : 'A')) s.order_ok = 0;
        s.drive++;
    }
    s.after = pend; return s;
}
static int complete(int upd) { struct shape s = analyze(upd); return s.order_ok && s.drive == gen_n[upd] && s.drive > 0; }

/* ---- set-up and the scenario ---- */
static const char *pgmdir = "."; static uint8_t px[IW * IH]; static char reply[512];
static void mkmaps(void) {
    idle.map = mmap(NULL, FRAME, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); fa.map = mmap(NULL, FRAME, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    fb2.map = mmap(NULL, FRAME, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); idle.id = 1; fa.id = 2; fb2.id = 3;
    if (idle.map == MAP_FAILED || fa.map == MAP_FAILED || fb2.map == MAP_FAILED) { printf("FAIL mmap\n"); exit(1); }
}
static void setup(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    fake_tcon_content = 1; tc_init = Init_Eink_SWTcon; tc_decide = t_decide; tc_update = t_update; a6l_test_suspended_hook = t_suspended;
    gen_h = calloc(MAXU, sizeof *gen_h); if (!gen_h) { printf("FAIL out of memory\n"); exit(1); }
    for (int i = 0; i < RING; i++) { ring[i].data = calloc(1, FRAME); ring[i].size = FRAME; }
    img.data = calloc(1, RGBA); img.size = RGBA; last_img = malloc(RGBA);
    static uint8_t flash[FLASH]; memset(flash, 0x5a, sizeof flash);
    if (waveform_valid(flash)) { printf("FAIL fake tcon\n"); exit(1); }
    mkmaps(); dfd = 100; crtc = 7; started = 0; lead = 10; tail = 20; chain = 1; lock_clean = 1;	/* the rc defaults */
    img_fill(0xff); run_update(1, 0, "clear"); img_fill(0xff); run_update(0, mode, "reset-to-white");	/* = main() */
}
static void expire(void) { if (rails_held) { rails_hold_until = now() - 1; rails_release("test: hold time over"); } }	/* = serve() after the hold time */
static int cmd(const char *line, const uint8_t *payload) { return exec_cmd(line, payload, reply, sizeof reply); }
static int okc(const char *line, const uint8_t *payload) { int rc = cmd(line, payload); if (rc || strncmp(reply, "OK", 2)) { printf("FAIL command '%s' -> %s\n", line, reply); fails++; } return rc; }
static int pic(int i, const char *m) { char l[700]; snprintf(l, sizeof l, "frametest %s/p%d.pgm %s", pgmdir, i, m); return cmd(l, NULL); }
static void opic(int i, const char *m) { if (pic(i, m) || strncmp(reply, "OK", 2)) { printf("FAIL picture %d %s -> %s\n", i, m, reply); fails++; } }
static void scenario(void) {
    opic(0, "reading"); opic(1, "reading");				/* a page, then the next one chained (rails up) */
    for (int i = 2; i <= 5; i++) opic(i, "fastest");			/* scrolling: A2 */
    expire();
    opic(6, "quality"); opic(7, "reading force"); opic(8, "fast");	/* GC16, forced ghost refresh, DU */
    okc("clear", NULL); opic(0, "clean"); okc("refresh", NULL);		/* white GC16 + INIT, legacy clean, forced redraw */
    for (unsigned i = 0; i < sizeof px; i++) px[i] = (uint8_t)((i % IH) / 3);
    okc("lockframe 720 1440 reading", px); okc("lock restore", NULL);	/* lock picture (CRTC off after it), restore with a GC16 clean */
    temp_fallback = 22; opic(1, "reading"); opic(9, "reading"); temp_fallback = 25;	/* colder: 47 frames; a landscape picture */
    okc("power off", NULL); opic(2, "reading");				/* cold start */
    { char l[700]; snprintf(l, sizeof l, "show %s/p3.pgm partial", pgmdir); okc(l, NULL); }
    opic(4, "auto"); expire();
}
static int record(const char *cfg, const char *out) {
    int allow_inner = 0;
#ifdef A6L_EPDD_S1
    if (!strcmp(cfg, "serial")) overlap_gen = 0;
    else if (!strcmp(cfg, "old")) { overlap_gen = 1; stream = 0; }
    else if (!strcmp(cfg, "stream")) { overlap_gen = 1; det = 1; }
    else if (!strcmp(cfg, "stream-slowgen")) { overlap_gen = 1; det = 1; gen_delay_us = 1500; }
    else if (!strcmp(cfg, "stream-free")) { overlap_gen = 1; vblank_us = 2000; allow_inner = 1; underrun_max = 1000000; }
    else if (!strcmp(cfg, "stream-under")) { overlap_gen = 1; vblank_us = 1000; gen_delay_us = 2500; gen_delay_from = 6; allow_inner = 1; underrun_max = 1000000; }
#else
    if (!strcmp(cfg, "serial")) overlap_gen = 0;
    else if (!strcmp(cfg, "overlap")) overlap_gen = 1;
#endif
    else { printf("FAIL unknown config %s\n", cfg); return 2; }
    setup(); scenario();
    char p[600]; snprintf(p, sizeof p, "%s.frames", out); FILE *ff = fopen(p, "w"); snprintf(p, sizeof p, "%s.digest", out); FILE *fd = fopen(p, "w");
    if (!ff || !fd) { printf("FAIL cannot write %s\n", p); return 2; }
    int total = 0, inner = 0, bad = 0;
    for (int u = 1; u <= updates; u++) {
        struct shape s = analyze(u); uint64_t dg = 1469598103934665603ULL; int k = 0;
        for (int i = 0; i < nev; i++) if (evs[i].upd == u && evs[i].kind != 'I') { fprintf(ff, "u%d f%d %c %016llx\n", u, k++, evs[i].kind, (unsigned long long)evs[i].h); dg = (dg ^ evs[i].h ^ (uint64_t)evs[i].kind) * 1099511628211ULL; }
        fprintf(fd, "u%d frames=%d digest=%016llx\n", u, s.drive, (unsigned long long)dg);
        int ok = s.order_ok && s.drive == gen_n[u] && s.drive > 0 && (allow_inner || !s.inner) && (!cold_upd[u] || s.before >= lead) && (s.after == 1 || s.after == tail);
        if (!ok) { bad++; printf("FAIL update %d: order_ok=%d flipped=%d generated=%d idle before=%d inside=%d after=%d cold=%d\n", u, s.order_ok, s.drive, gen_n[u], s.before, s.inner, s.after, cold_upd[u]); }
        total += s.drive; inner += s.inner;
    }
    fclose(ff); fclose(fd);
    EXPECT(!bad, "every update: the flipped drive frames are the generated frames, once each, in order, in alternating buffers; lead and tail idle scans present");
    EXPECT(!dark_flips, "no page flip with the rails off");
    EXPECT(idle_pattern && !memcmp(idle.map, idle_pattern, FRAME), "the idle frame buffer still holds the idle pattern");
#ifdef A6L_EPDD_S1
    int streamed = !strcmp(cfg, "serial") || !strcmp(cfg, "old") ? 0 : updates - 1;	/* the first update has no idle pattern yet: serial */
    EXPECT(streamed_total == streamed, "streamed updates as expected for this config");
    EXPECT(inner == underruns_total, "idle frames inside waveforms == underruns counted by the daemon");
    if (!strcmp(cfg, "stream-under")) EXPECT(inner > 0, "generation slower than the scan-out: underruns happened (idle frames only)");
    if (!allow_inner) EXPECT(underruns_total == 0, "no underrun");
    EXPECT(pool_live == pool_nfree && pool_live <= 48, "frame pool: nothing outstanding, bounded");
    printf("info config=%s updates=%d drive_frames=%d idle_inside=%d underruns=%d streamed=%d pool_live=%d pool_peak=%d\n", cfg, updates, total, inner, underruns_total, streamed_total, pool_live, pool_peak);
#else
    printf("info config=%s (source before S1) updates=%d drive_frames=%d idle_inside=%d\n", cfg, updates, total, inner);
#endif
    printf("A6L_EPDD_STREAM_RECORD %s\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}

#ifdef A6L_EPDD_S1
static int n_drm_open; static int t_drm_open(void) { n_drm_open++; mkmaps(); dfd = 100; crtc = 7; return 0; }
static int rt_on_calls, rt_off_calls, rt_refuse; static int t_rt(int on, int prio) { (void)prio; if (on) { rt_on_calls++; return rt_refuse ? EPERM : 0; } rt_off_calls++; return 0; }
static long rss_kb(void) { long a = 0, b = 0; FILE *f = fopen("/proc/self/statm", "r"); if (f) { if (fscanf(f, "%ld %ld", &a, &b) != 2) b = 0; fclose(f); } return b * (sysconf(_SC_PAGESIZE) / 1024); }
static void recover_ok(const char *what) {	/* bring the panel back to a known state between cases */
    stream_pause = 0; int rc = pic(0, "reading"); if (rc || panel_unknown) { printf("FAIL recovery after: %s (%s)\n", what, reply); fails++; }
    stream_pause = 0;
}
/* serve() with a real client: the rails stay up between the updates of a burst and drop after the hold time */
static const char *sv_path; static char sv_rep[8][600]; static int sv_n_on[8], sv_n_off[8];
static int sv_cmd(int fd, const char *line, const uint8_t *payload, char *out) {
    if (write(fd, line, strlen(line)) < 0 || (payload && write(fd, payload, IW * IH) != IW * IH)) return -1;
    size_t n = 0; char c; while (n < 599 && read(fd, &c, 1) == 1 && c != '\n') out[n++] = c;
    out[n] = 0; return 0;
}
static void *sv_client(void *arg) {
    (void)arg; int fd = socket(AF_UNIX, SOCK_STREAM, 0); struct sockaddr_un a; memset(&a, 0, sizeof a); a.sun_family = AF_UNIX; snprintf(a.sun_path, sizeof a.sun_path, "%s", sv_path);
    static uint8_t page[IW * IH]; char r[600];
    if (connect(fd, (struct sockaddr *)&a, sizeof a)) { snprintf(sv_rep[0], 600, "connect failed"); return NULL; }
    for (int i = 0; i < 3; i++) { memset(page, 60 + 40 * i, sizeof page); sv_cmd(fd, "frame 720 1440 reading\n", page, r); usleep(100000); }	/* a burst: 0.1 s between reply and next frame */
    sv_cmd(fd, "status\n", NULL, sv_rep[0]); sv_n_on[0] = n_on; sv_n_off[0] = n_off;
    usleep(150000); sv_cmd(fd, "status\n", NULL, sv_rep[1]); sv_n_on[1] = n_on; sv_n_off[1] = n_off;		/* 0.25 s after the last reply: inside the hold */
    usleep(750000); sv_cmd(fd, "status\n", NULL, sv_rep[2]); sv_n_on[2] = n_on; sv_n_off[2] = n_off;		/* 1.0 s after it: hold (0.6 s) over */
    memset(page, 200, sizeof page); sv_cmd(fd, "frame 720 1440 reading\n", page, sv_rep[3]); sv_n_on[3] = n_on;
    sv_cmd(fd, "quit\n", NULL, r); close(fd); return NULL;
}
static int unit(void) {
    overlap_gen = 1; det = 1; a6l_test_drm_open_hook = t_drm_open;
    setup();
    int u, s0, e0;

    /* head start rule (review 5.1): at 9 ms per frame at once, slower = later, never more than everything */
    last_frame_ms = 0;
    EXPECT(head_need(39, 3, 3 * 9.0) == stream_head && head_need(39, 3, 3 * 2.6) == stream_head, "head start: 9 ms and 2.6 ms per frame -> the minimum (3 frames)");
    { int h135 = head_need(39, 5, 5 * 13.5), h30 = head_need(39, 5, 5 * 30.0), hc = head_need(149, 5, 5 * 12.2);
      printf("info head start: 13.5 ms/frame of 39 -> %d frames (review, no reserve: 5), 30 ms/frame -> %d, INIT 149 frames at 12.2 ms -> %d\n", h135, h30, hc);
      EXPECT(h135 >= 6 && h135 <= 14 && h30 > h135 && h30 <= 40 && hc >= 7, "head start: grows with the generation time per frame, with reserve, within the update");
      int ok = 1; for (double g = 12; g < 60 && ok; g += 0.7) { int n = 40, h = head_need(n - 1, 4, 4 * g); for (int k = h; k < n; k++) if ((k + 1 - h) * g > k * SCAN_MS + 1e-9) ok = 0; }
      EXPECT(ok, "head start: with it, no frame of a steady generator is later than its vblank"); }
    last_frame_ms = 40;
    EXPECT(head_need(39, 3, 3 * 2.0) > 20, "head start: a slow previous update counts (not only the first frames of this one)");
    last_frame_ms = 0;

    /* no underrun */
    expire(); u = updates; s0 = streamed_total; n_on = n_off = 0;
    EXPECT(pic(0, "reading") == 0 && !strncmp(reply, "OK", 2) && updates == u + 1 && streamed_total == s0 + 1, "streamed update: OK");
    { struct shape s = analyze(updates); EXPECT(complete(updates) && !s.inner && s.drive == 39 && s.before == lead && s.after == 1 && underruns_total == 0, "streamed update: the 39 generated frames, once, in order; 10 lead scans, no idle frame inside, 1 after"); }
    EXPECT(rails_held && rails_on && n_on == 1 && n_off == 0, "streamed update: rails held afterwards");

    /* underrun, a few: idle frames inserted, nothing repeated, update OK */
    gate_at = 12; gate_need = 2; e0 = underruns_total;
    EXPECT(pic(1, "reading") == 0 && !strncmp(reply, "OK", 2), "2 underruns: update OK");
    { struct shape s = analyze(updates); EXPECT(complete(updates) && s.inner == 2 && s.first_inner_at == 12 && s.before == 0, "2 underruns: 2 idle frames between frame 11 and frame 12, every frame once and in order (chained: no lead)"); }
    EXPECT(underruns_total == e0 + 2 && rails_held && !panel_unknown && underrun_faults == 0, "2 underruns: counted, rails still held, panel known");

    /* underruns, more than --underrun-max: waveform finished, then failed update, panel unknown, recovery clear not streamed */
    gate_at = 20; gate_need = 5; n_off = 0;
    EXPECT(pic(2, "reading") != 0 && !strncmp(reply, "ERR", 3), "5 underruns (max 3): ERR");
    { struct shape s = analyze(updates); EXPECT(complete(updates) && s.inner == 5 && s.after == tail, "5 underruns: the waveform was still scanned to its last frame, in order, then the tail"); }
    EXPECT(panel_unknown && !rails_held && !rails_on && n_off == 1 && underrun_faults == 1 && stream_pause == STREAM_PAUSE, "5 underruns: rails off, panel unknown, streaming paused");
    u = updates; s0 = streamed_total;
    EXPECT(pic(2, "reading") == 0 && updates == u + 3 && !panel_unknown, "next picture: full recovery clear (2 updates) then the picture, panel known");
    EXPECT(gen_n[u + 1] == 38 && gen_n[u + 2] == 99 && gen_n[u + 3] == 39 && complete(u + 1) && complete(u + 2) && complete(u + 3), "  ... white GC16 (38 frames) + INIT (99) + picture (39), each complete");
    EXPECT(streamed_total == s0 && stream_pause == STREAM_PAUSE - 3, "  ... none of them streamed (all frames before the scan-out)");
    stream_pause = 0;

    /* the generator delivers nothing for 1 s: aborted like a stalled scan-out */
    gate_at = 15; gate_need = 1000000; n_off = 0; vblank_us = 1000; double ts = now();
    EXPECT(pic(3, "reading") != 0 && panel_unknown && !rails_on && !rails_held && now() - ts > 0.9 && now() - ts < 4, "generator stuck: after 1 s of idle frames ERR, rails off, panel unknown");
    vblank_us = 0;
    { struct shape s = analyze(updates); EXPECT(s.order_ok && s.drive == 15 && gen_n[updates] == 39, "generator stuck: 15 frames scanned, then idle frames only; the library still ran the update to its end"); }
    recover_ok("generator stuck");

    /* missed vblanks inside a waveform */
    int v0 = vblank_faults; gap_at_drive = 20; n_off = 0;
    EXPECT(pic(4, "reading") != 0 && !strncmp(reply, "ERR", 3) && vblank_faults == v0 + 1 && panel_unknown && !rails_on, "vblank missed before frame 20's flip completed (frame 19 scanned twice): ERR, rails off, panel unknown");
    EXPECT(complete(updates) && analyze(updates).after == tail, "  ... the waveform was finished first");
    u = updates;
    EXPECT(pic(4, "reading") == 0 && updates == u + 3 && !panel_unknown, "  ... recovery clear + picture");
    gap_idle_after = 39; v0 = vblank_faults;
    EXPECT(pic(5, "reading") != 0 && vblank_faults == v0 + 1, "vblank missed before the idle flip after the last frame (last frame scanned twice): ERR");
    recover_ok("missed vblank at the end");
    gap_at_drive = 0; v0 = vblank_faults;
    EXPECT(pic(6, "reading") == 0 && vblank_faults == v0 && rails_held, "pause before the first drive frame of a chained update (idle frame repeated): not a fault");
    gap_at_drive = 10; v0 = vblank_faults;
    EXPECT(cmd("clear", NULL) == 0 && vblank_faults == v0 && !panel_unknown, "missed vblank inside a clear: reported, not a failure (no clear loop)");
    vblank_fault = 0; gap_at_drive = 10;
    EXPECT(pic(7, "reading") == 0 && vblank_faults == v0, "--vblank-fault 0: reported only");
    vblank_fault = 1; stream = 0; gap_at_drive = 10;
    EXPECT(pic(8, "reading") == 0 && vblank_faults == v0, "stream 0: missed vblanks reported only, as before S1");
    stream = 1;

    /* rails across a burst, and off after the hold time */
    expire(); n_on = n_off = 0; int held_all = 1;
    for (int i = 0; i < 5; i++) { if (pic(i, "reading") || !rails_held || !rails_on) held_all = 0; }
    EXPECT(held_all && n_on == 1 && n_off == 0, "burst of 5 updates: one rail switch-on, rails up throughout");
    { double left = rails_hold_until - now(); EXPECT(left > rail_hold_ms / 1000.0 - 0.2 && left <= rail_hold_ms / 1000.0, "hold = --rail-hold-ms (1 s) from the end of the last update"); }
    if (rails_held && now() >= rails_hold_until) rails_release("hold: no further update");	/* = serve() */
    EXPECT(rails_held && rails_on, "before the hold time is over: rails stay up");
    rails_hold_until = now() - 0.001;
    if (rails_held && now() >= rails_hold_until) rails_release("hold: no further update");	/* = serve() */
    EXPECT(!rails_held && !rails_on && n_off == 1, "after the hold time: rails off");
    stream = 0; pic(5, "reading");
    { double left = rails_hold_until - now(); EXPECT(rails_held && left > (tail - 1) / 85.0 - 0.1 && left <= (tail - 1) / 85.0, "stream 0: hold = (tail - 1) / 85 as before S1"); }
    stream = 1; expire();

    /* error paths, streamed: rails drop exactly as before */
    on_err = 1; n_off = 0; e0 = nev;
    EXPECT(pic(6, "reading") != 0 && !strncmp(reply, "ERR", 3) && nev == e0 && n_off >= 1 && !rails_on && panel_unknown, "rail-on failure: no scan-out at all, rails off, ERR, panel unknown (worker joined)");
    EXPECT(pool_live == pool_nfree && gen_n[updates] == 39, "  ... no frame buffer left behind; the library ran the update to its end");
    on_err = 0; recover_ok("rail-on failure");
    fail_drive_at = 7; n_off = 0;
    EXPECT(pic(7, "reading") != 0 && panel_unknown && !rails_on && !rails_held && n_off == 1, "page-flip failure at frame 7 of a chained update: rails off, ERR, panel unknown");
    { struct shape s = analyze(updates); EXPECT(s.order_ok && s.drive == 7 && gen_n[updates] == 39 && last_frames == 39 && pool_live == pool_nfree, "  ... 7 frames scanned, none after the failure; library at the end of the update; no buffer left"); }
    recover_ok("flip failure");
    chain = 0; off_err_count = 2; int rf = rails_off_fail;
    EXPECT(pic(8, "reading") != 0 && rails_off_fail == rf + 1 && panel_unknown, "rail-off failure (after one retry): ERR, counted, panel unknown");
    off_err_count = 0; recover_ok("rail-off failure"); off_err_count = 1;
    EXPECT(pic(0, "reading") == 0 && rails_off_fail == rf + 1 && !rails_on, "single rail-off write failure: retried, OK");
    chain = 1; off_err_count = 0;
    suspend_at_drive = 6;
    EXPECT(pic(1, "reading") != 0 && panel_unknown && !rails_held, "system suspend during a streamed drive: ERR, panel unknown, rails not held");
    recover_ok("suspend");
    { int st0 = stalls_total; slow_from_drive = 4; slow_ms = 45; double t0 = now();
      EXPECT(pic(2, "reading") != 0 && stalls_total == st0 + 1 && !rails_on && panel_unknown && now() - t0 < 1.5, "stalled scan-out (3 slow flips) in a streamed update: aborted, rails off, panel unknown");
      slow_from_drive = -1; recover_ok("stall"); }
    /* lost DRM lease: driven again only if no waveform frame was scanned */
    expire(); fail_idle_at = 0; fail_lost = 1; n_drm_open = 0; u = updates;
    EXPECT(pic(3, "reading") == 0 && n_drm_open == 1 && updates == u + 1 && !panel_unknown, "lease lost before the first frame: re-acquired, the update driven once");
    { struct shape s = analyze(updates); EXPECT(complete(updates) && !s.inner && s.drive == 39, "  ... all 39 frames, once, in order"); }
    fail_drive_at = 9; fail_lost = 1; n_drm_open = 0;
    EXPECT(pic(4, "reading") != 0 && panel_unknown && !rails_on, "lease lost at frame 9 of a streamed update: ERR, panel unknown, rails off");
    { struct shape s = analyze(updates); EXPECT(s.order_ok && s.drive == 9, "  ... not driven a second time (9 frames scanned in all)"); }
    fail_lost = 0; u = updates;
    EXPECT(pic(4, "reading") == 0 && updates == u + 3 && !panel_unknown && n_drm_open == 1, "  ... next picture: lease re-acquired, full recovery clear, picture");

    /* real-time priority: refused = one log line, then as before; granted = on for each drive, off after it */
    a6l_test_rt_hook = t_rt; rt_refuse = 1; rt_state = 0;
    EXPECT(pic(5, "reading") == 0 && rt_state == -1 && rt_on_calls == 1 && complete(updates), "real-time priority refused: update driven all the same");
    EXPECT(pic(6, "reading") == 0 && rt_on_calls == 1, "  ... and not asked for again at every update");
    rt_refuse = 0; rt_on_calls = rt_off_calls = 0;
    EXPECT(cmd("stream 1", NULL) == 0 && rt_state == 0, "\"stream 1\": the scheduler is asked again");
    EXPECT(pic(7, "reading") == 0 && rt_state == 1 && rt_on_calls == 1 && rt_off_calls == 1, "real-time priority granted: on for the drive, off after it");
    expire(); on_err = 1; int failed = pic(8, "reading") != 0; on_err = 0;
    EXPECT(failed && rt_on_calls == 2 && rt_off_calls == 2, "  ... also off after a failed drive");
    recover_ok("rt"); a6l_test_rt_hook = NULL;

    /* runtime switch */
    mkdir(A6L_TRACE_DIR, 0755); unlink(STREAM_CONF);
    s0 = streamed_total;
    EXPECT(cmd("stream 0", NULL) == 0 && stream == 0 && strstr(reply, "saved in"), "\"stream 0\": accepted and saved");
    EXPECT(pic(0, "reading") == 0 && streamed_total == s0 && complete(updates), "stream 0: the update is not streamed (all frames first), same frames");
    stream = 1; stream_conf_read();
    EXPECT(stream == 0, "stream.conf is read at start (overrides --stream)");
    EXPECT(cmd("stream default", NULL) == 0 && stream == stream_arg && access(STREAM_CONF, F_OK), "\"stream default\": start-up value, file removed");
    EXPECT(cmd("stream 2", NULL) != 0 && cmd("stream 1", NULL) == 0 && stream == 1, "\"stream 2\" refused, \"stream 1\" accepted");
    unlink(STREAM_CONF);
    EXPECT(pic(1, "reading") == 0 && streamed_total == s0 + 1, "stream 1: streamed again");
    cmd("status", NULL);
    EXPECT(strstr(reply, " stream=1 ") && strstr(reply, " underruns=") && strstr(reply, " rails=held") && strlen(reply) < 420, "status reports stream=, underruns=, ... and stays short");

    /* serve(): the real hold timer, with a client on the socket */
    { expire(); rail_hold_ms = 600; n_on = n_off = 0; char sp[128]; snprintf(sp, sizeof sp, "%s/sock", A6L_TRACE_DIR); sv_path = sp;
      int lfd = listen_path(sp); pthread_t th;
      if (lfd < 0 || pthread_create(&th, NULL, sv_client, NULL)) { printf("FAIL serve test set-up\n"); fails++; }
      else { serve(lfd); pthread_join(th, NULL); close(lfd); unlink(sp); stop = 0;
        EXPECT(strstr(sv_rep[0], "rails=held") && sv_n_on[0] == 1 && sv_n_off[0] == 0, "serve: burst of 3 updates 0.1 s apart: one rail switch-on, rails held");
        EXPECT(strstr(sv_rep[1], "rails=held") && sv_n_off[1] == 0, "serve: 0.25 s after the last update (hold 0.6 s): rails still up");
        EXPECT(strstr(sv_rep[2], "rails=off") && sv_n_off[2] == 1 && !strstr(sv_rep[2], "panel=unknown"), "serve: 1.0 s after the last update: rails off (one switch-off)");
        EXPECT(!strncmp(sv_rep[3], "OK shown", 8) && sv_n_on[3] == 2, "serve: the next update switches the rails on again"); }
      rail_hold_ms = 1000; expire(); }

    /* memory: 1000 streamed updates, then 300 the old way */
    { rec = 0; fake_tcon_content = 0; pool_trim(0); pool_peak = pool_live; int bound = 1; long r100 = 0, r1000 = 0;
      for (int i = 1; i <= 1000; i++) {
          memset(px, i, sizeof px);
          int rc = i % 250 == 0 ? cmd("clear", NULL) : cmd(i % 50 == 0 ? "frame 720 1440 quality" : "frame 720 1440 fastest", px);
          if (rc || pool_live != pool_nfree || pool_live > RING + 3) bound = 0;
          if (i == 100) r100 = rss_kb(); if (i == 1000) r1000 = rss_kb();
      }
      printf("info memory: 1000 streamed updates: frame buffers allocated now %d, peak %d (%.1f MB); resident %ld kB after 100, %ld kB after 1000\n", pool_live, pool_peak, pool_peak * (FRAME / 1048576.0), r100, r1000);
      EXPECT(bound && pool_peak <= RING + 3, "1000 streamed updates: never more than 8 frame buffers, none outstanding between updates");
      EXPECT(r1000 - r100 < 8 * 1024, "1000 streamed updates: resident memory does not grow (< 8 MB between update 100 and 1000)");
      stream = 0; bound = 1; pool_peak = pool_live; expire(); r100 = r1000 = 0;
      for (int i = 1; i <= 300; i++) {
          memset(px, i, sizeof px);
          int rc = i % 100 == 0 ? cmd("clear", NULL) : cmd(i % 50 == 0 ? "frame 720 1440 quality" : "frame 720 1440 fastest", px);
          if (rc || pool_live != pool_nfree || pool_live > 48) bound = 0;
          if (i == 150) r100 = rss_kb(); if (i == 300) r1000 = rss_kb();	/* 150: after the first 99-frame clear of this loop */
      }
      printf("info memory: 300 updates with stream 0: frame buffers allocated now %d, peak %d; resident %ld kB after 150, %ld kB after 300\n", pool_live, pool_peak, r100, r1000);
      EXPECT(bound && pool_peak <= 99 && r1000 - r100 < 8 * 1024, "stream 0: at most 48 buffers kept between updates (99 during an INIT clear), no growth");
      stream = 1; rec = 1; fake_tcon_content = 1; expire(); }

    /* timing model (not the phone): 85 Hz vblank grid, rails on 61 ms, library 8 ms per frame, 6 back-to-back 39-frame updates */
    { det = 0; vblank_grid_us = 11765; power_on_ms = 61; gen_delay_us = 8000; gen_delay_from = 0; double per[2] = {0, 0}; int und0 = underruns_total;
      underrun_max = 20;	/* a busy test host may delay the worker: reported below, not a failure of this case */
      for (int mode_new = 0; mode_new < 2; mode_new++) {
          stream = mode_new; expire(); last_frame_ms = 0; pic(0, "reading");
          double t0 = now(); for (int i = 1; i <= 5; i++) pic(i, "reading");
          per[mode_new] = (now() - t0) * 1000 / 5;
      }
      printf("info timing model: chained 39-frame updates start to start: before S1 %.0f ms, streamed %.0f ms (model: 8 ms per frame, 85 Hz; underruns %d)\n", per[0], per[1], underruns_total - und0);
      EXPECT(per[1] < per[0] - 150 && !panel_unknown, "timing model: streamed updates are at least 150 ms shorter start to start");
      det = 1; vblank_grid_us = 0; power_on_ms = 0; gen_delay_us = 0; stream = 1; underrun_max = 3; expire(); }

    EXPECT(!dark_flips, "no page flip with the rails off in any case");
    printf("A6L_EPDD_STREAM_TEST %s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
#endif

int main(int argc, char **argv) {
    if (argc == 5 && !strcmp(argv[1], "record")) { pgmdir = argv[4]; return record(argv[2], argv[3]); }
#ifdef A6L_EPDD_S1
    if (argc == 3 && !strcmp(argv[1], "unit")) { pgmdir = argv[2]; return unit(); }
#endif
    fprintf(stderr, "usage: %s record CONFIG OUT PGMDIR | unit PGMDIR\n", argv[0]); return 2;
}
