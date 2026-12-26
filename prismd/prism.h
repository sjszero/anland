#pragma once
#include <stdint.h>
#include <stddef.h>

/* tu_prism.cc on little-endian Android/ArmadaOS. One luma plane per request. */
#define PRSM 0x5052534du
enum { PING = 1, FLOW_Y = 2, RESET = 1, MAX_R = 8 };
typedef struct { uint32_t magic, cmd, w, h, radius, flags; } Request;
typedef struct {
    uint32_t magic;
    int32_t status;
    uint32_t dsp_us, rtt_us, mv_bytes, conf_bytes;
} Response;
_Static_assert(sizeof(Request) == 24 && sizeof(Response) == 24, "PRISM wire ABI");
static inline int valid(const Request *r) {
    return r->magic == PRSM && r->cmd == FLOW_Y && r->w >= 128 && r->w <= 1280 &&
           r->h >= 24 && r->h <= 720 && r->radius <= MAX_R && !(r->flags & ~RESET);
}
/* Mesa only rounds down when it downsamples. Ignore incomplete edge blocks. */
static inline uint32_t blocks(const Request *r) { return (r->w / 8) * (r->h / 8); }
/* Right padding for vector reads of the last partial group of 16 tiles. */
static inline uint32_t stride(const Request *r) { return ((r->w + 127) & ~127u) + 128; }
static inline uint32_t plane(const Request *r) { return stride(r) * r->h; }

int backend_open(void);
int backend_flow(Request *r, uint8_t *cur, uint8_t *prev, uint8_t *out);
void backend_close(void);
