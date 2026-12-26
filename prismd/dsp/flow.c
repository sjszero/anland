#include "../prism.h"
#ifdef __hexagon__
#include <hexagon_types.h>
#include <hexagon_protos.h>
#if !defined(__HVX__) || __HVX_LENGTH__ != 128
#error Build the skel for HVX 128B
#endif
extern int qurt_hvx_lock(int mode);
extern int qurt_hvx_unlock(void);
#elif !defined(PRISM_TEST)
#error No host fallback in production
#endif

/* Match current block against previous(x+dx,y+dy), as in prism_flow.comp.
 * 128 pixels per iteration, four unsigned byte differences per word. */
static void flow(const Request *r, const uint8_t *cur, const uint8_t *prev, uint8_t *out) {
    const int pitch = stride(r), w = r->w, h = r->h, rad = r->radius;
    int16_t *mv = (int16_t *)out;
    uint8_t *conf = out + 4 * blocks(r);
    for (int y = 0; y + 8 <= h; y += 8) {
        for (int x = 0; x + 8 <= w; x += 128) {
            int best[16], bx[16], by[16];
            for (int b = 0; b < 16; ++b) { best[b] = 20000; bx[b] = by[b] = 0; }
            for (int dy = -rad; dy <= rad; ++dy) {
                if (y + dy < 0 || y + dy + 8 > h) continue;
                for (int dx = -rad; dx <= rad; ++dx) {
                    const uint8_t *a = cur + y * pitch + x + MAX_R;
                    const uint8_t *p = prev + (y + dy) * pitch + x + MAX_R + dx;
#ifdef __hexagon__
                    HVX_Vector sum = Q6_V_vzero();
                    for (int t = 0; t < 8; ++t) {
                        HVX_Vector u, v;
                        __builtin_memcpy(&u, a + t * pitch, 128);
                        __builtin_memcpy(&v, p + t * pitch, 128);
                        HVX_Vector delta = Q6_Vub_vabsdiff_VubVub(u, v);
                        sum = Q6_Vuw_vrmpyacc_VuwVubRub(sum, delta, 0x01010101);
                    }
                    int sums[32] __attribute__((aligned(128)));
                    __builtin_memcpy(sums, &sum, 128);
#endif
                    for (int b = 0; b < 16 && x + 8*b + 8 <= w; ++b) {
                        int px = x + 8*b + dx;
                        if (px < 0 || px + 8 > w) continue;
#ifdef __hexagon__
                        int sad = sums[2*b] + sums[2*b+1];
#else
                        int sad = 0;
                        for (int t = 0; t < 8; ++t) for (int i = 0; i < 8; ++i) {
                            int k = t * pitch + b*8 + i;
                            sad += __builtin_abs((int)a[k] - p[k]);
                        }
#endif
                        if (sad < best[b] || (sad == best[b] && dx*dx + dy*dy < bx[b]*bx[b] + by[b]*by[b])) {
                            best[b] = sad; bx[b] = dx; by[b] = dy;
                        }
                    }
                }
            }
            for (int b = 0; b < 16 && x + 8*b + 8 <= w; ++b) {
                int i = (y/8) * (w/8) + x/8 + b;
                mv[2*i] = bx[b] * 16; mv[2*i+1] = by[b] * 16;
                conf[i] = best[b] >= 4080 ? 0 : 255 - (best[b] >> 4);
            }
        }
    }
}

#ifdef __hexagon__
/* v1 handle ABI: open, close, then 3 input buffers and 1 output. */
typedef union { struct { void *data; size_t len; } buf; uint64_t h; } Arg;
__attribute__((visibility("default")))
int prism_skel_handle_invoke(uint64_t h, uint32_t sc, Arg *a) {
    /* FastRPC mod_table v1: open returns a handle, NOT an output buffer.
     * close takes an input handle. Only normal invocations pass h directly. */
    if (!a) return 2;
    if (sc == 0x00020001u && !h) { /* method 0: length, URI, out handle */
        a[2].h = PRSM;
        return 0;
    }
    if (sc == 0x01000010u && !h) return a[0].h == PRSM ? 0 : 1;
    if (h != PRSM) return 1;
    if (sc != 0x02030100u || a[0].buf.len != sizeof(Request) || !a[0].buf.data) return 2;
    const Request *r = a[0].buf.data;
    if (!valid(r) || !a[1].buf.data || !a[2].buf.data || !a[3].buf.data ||
        a[1].buf.len != plane(r) || a[2].buf.len != plane(r) || a[3].buf.len != blocks(r)*5) return 3;
    if (qurt_hvx_lock(1) != 0) return 4;
    flow(r, a[1].buf.data, a[2].buf.data, a[3].buf.data);
    return qurt_hvx_unlock();
}
#else
int backend_open(void) { return 0; }
void backend_close(void) {}
int backend_flow(Request *r, uint8_t *cur, uint8_t *prev, uint8_t *out) {
    flow(r, cur, prev, out);
    return 0;
}
#endif
