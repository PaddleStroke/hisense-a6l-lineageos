// SPDX-License-Identifier: Apache-2.0
/* Host stand-in for the stock libtcon_eink.so (tests only): same 3 entry points and handle fields a6l_epdd touches
 * (+0x270 INIT flag, +0x274 call counter). Frame counts follow the QEMU measurements: INIT 99, GC16 39, fast 23, A2 10.
 * S1 (11 Dec 2026): content mode (fake_tcon_content = 1, or A6L_FAKE_TCON_CONTENT in the environment at init) for the
 * frame-sequence tests: every frame then depends on the picture, the previous picture, mode, force, temperature, the call
 * number and the frame number, as the real library's does (a frame scanned out of order, twice, or from another update
 * is a different frame); the upper three bytes of each word are a fixed strobe pattern (a6l_epdd derives its idle frame
 * from them), and REGAL/GC16 below 24 degrees has 47 frames (docs/review-20261211/eink.md 1.4). Default: as before. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
struct buf { void *data; uint32_t size; uint32_t pad; };
int fake_tcon_last_force, fake_tcon_last_mode, fake_tcon_content;
static uint64_t mix(uint64_t x) { x ^= x >> 33; x *= 0xff51afd7ed558ccdULL; x ^= x >> 33; x *= 0xc4ceb9fe1a85ec53ULL; x ^= x >> 33; return x; }
void *Init_Eink_SWTcon(struct buf *ring, int n, uint32_t *cfg, void *flash, uint32_t size, void *info) {
    (void)ring; (void)n; (void)cfg;
    if (!flash || size < 0x70080) return NULL;
    if (((uint8_t *)flash)[0] == 0xff && ((uint8_t *)flash)[1] == 0xff) return NULL;	/* "erased" waveform -> rejected */
    if (getenv("A6L_FAKE_TCON_CONTENT")) fake_tcon_content = 1;
    uint8_t *h = calloc(1, 0x400); *(uint32_t *)(h + 0x270) = 1;
    memcpy(info, "FAKE-ED058TC7  ", 15); memcpy((char *)info + 47, "FAKE-WAVEFORM", 13); return h;
}
int ModeDecision_MirrorMode(struct buf *img, void *handle, int t1, int t2, int force, int mode) {
    fake_tcon_last_force = force; fake_tcon_last_mode = mode;
    (void)t2; uint8_t *h = handle; uint32_t *calls = (uint32_t *)(h + 0x274), *flag = (uint32_t *)(h + 0x270);
    int n = *flag ? 99 : force ? 38 : mode == 8 || mode > 5 ? 10 : mode == 1 ? 23 : 39;
    if (fake_tcon_content) {	/* +0x308: seed of this update's frames, +0x310: the previous picture (the library is differential) */
        uint64_t pic = 1469598103934665603ULL, *seed = (uint64_t *)(h + 0x308), *prev = (uint64_t *)(h + 0x310); const uint32_t *p = img->data;
        for (uint32_t i = 0; i < img->size / 4; i++) pic = (pic ^ p[i]) * 1099511628211ULL;
        *seed = mix(*prev ^ mix(pic ^ ((uint64_t)(uint32_t)t1 << 8) ^ ((uint64_t)(force != 0) << 20) ^ ((uint64_t)(uint32_t)mode << 24) ^ ((uint64_t)*calls << 32) ^ ((uint64_t)*flag << 62)));
        *prev = pic;
        if (n == 39 && t1 < 24) n = 47;
    }
    if (*calls == 1 && *flag) *flag = 0;
    (*calls)++; *(int *)(h + 0x300) = n; *(int *)(h + 0x304) = 0; return n;
}
uint8_t Update_Display_Image(struct buf *b, void *handle) {
    uint8_t *h = handle; int *left = (int *)(h + 0x300), *k = (int *)(h + 0x304);
    if (fake_tcon_content) {
        uint32_t *q = b->data; uint64_t s = mix(*(uint64_t *)(h + 0x308) + (uint64_t)(*k)++) | 1;
        for (uint32_t i = 0; i < b->size / 4; i++) {
            if (!(i & 7)) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; }
            q[i] = 0x00a50100u | (i % 384 < 2 ? 0x200u : 0) | (uint8_t)(s >> ((i & 7) * 8));
        }
        return --(*left) > 0;
    }
    memset(b->data, (*k)++ & 0xff, b->size); return --(*left) > 0;
}
