#define _POSIX_C_SOURCE 200809L
#include <zeroos/desktop/display.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#define W 1366u
#define H 768u
#define PIXELS (W * H)
#define PAD_W (W + 8u)
#define SAMPLES 9u
#define REPEATS 3u

static uint32_t primary[PIXELS];
static uint32_t primary_padded[PAD_W * H];
static uint32_t output[PIXELS];
static uint32_t full_overlay[PIXELS];
static uint32_t small_overlay[192u * 128u];
static uint32_t rotated[256u * 256u];
static uint16_t identity_gamma[ZD_DISPLAY_GAMMA_ENTRIES];

static uint64_t clock_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void primary_plane(struct zd_display_plane *p, const void *pixels,
                          uint32_t stride, uint32_t width, uint32_t height) {
    memset(p, 0, sizeof(*p));
    p->type = ZD_PLANE_PRIMARY;
    p->enabled = 1;
    p->dst_w = (int32_t)width;
    p->dst_h = (int32_t)height;
    p->src_w = width;
    p->src_h = height;
    p->stride_bytes = stride;
    p->pixels = pixels;
    p->scale = 1;
    p->alpha = 255;
}

static int compare_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static int bench(const char *name, const struct zd_display_plane *planes,
                 uint32_t count, const uint16_t *gamma, uint32_t gamma_n) {
    double ms[SAMPLES];
    uint32_t s, r;
    for (r = 0; r < 1; ++r)
        if (zd_display_compose(planes, count, W, H, gamma, gamma_n, output))
            return 1;
    for (s = 0; s < SAMPLES; ++s) {
        uint64_t start = clock_ns();
        for (r = 0; r < REPEATS; ++r)
            if (zd_display_compose(planes, count, W, H, gamma, gamma_n, output))
                return 1;
        ms[s] = (double)(clock_ns() - start) / (double)REPEATS / 1000000.0;
    }
    qsort(ms, SAMPLES, sizeof(ms[0]), compare_double);
    printf("%-34s median=%8.3f ms  min=%8.3f ms  max=%8.3f ms  rate=%7.1f Mpix/s\n",
           name, ms[SAMPLES / 2], ms[0], ms[SAMPLES - 1],
           (double)PIXELS / (ms[SAMPLES / 2] * 1000.0));
    return 0;
}

int main(void) {
    struct zd_display_plane planes[2];
    uint32_t i, x, y;
    volatile uint32_t sink = 0;
    for (i = 0; i < PIXELS; ++i) {
        uint32_t c = i & 255u;
        primary[i] = 0x11000000u | (c << 16) | ((c ^ 0x55u) << 8) | (c ^ 0xAAu);
        full_overlay[i] = 0xFFB040E0u;
    }
    for (y = 0; y < H; ++y) {
        for (x = 0; x < PAD_W; ++x)
            primary_padded[(uint64_t)y * PAD_W + x] =
                x < W ? primary[(uint64_t)y * W + x] : 0xDEADBEEFu;
    }
    for (i = 0; i < 192u * 128u; ++i)
        small_overlay[i] = 0xFFFF2010u;
    for (i = 0; i < 256u * 256u; ++i)
        rotated[i] = 0xFF00FF40u;
    for (i = 0; i < ZD_DISPLAY_GAMMA_ENTRIES; ++i)
        identity_gamma[i] = (uint16_t)i;

    printf("ZEROOS display compositor microbench\n");
    printf("mode=%ux%u compiler=%s samples=%u repeats/sample=%u\n",
           W, H, __VERSION__, SAMPLES, REPEATS);
    primary_plane(&planes[0], primary, W * 4u, W, H);
    if (bench("full opaque primary / tight", planes, 1, 0, 0)) return 1;

    primary_plane(&planes[0], primary_padded, PAD_W * 4u, W, H);
    if (bench("full opaque primary / padded", planes, 1, 0, 0)) return 1;

    primary_plane(&planes[0], primary, W * 4u, W, H);
    memset(&planes[1], 0, sizeof(planes[1]));
    planes[1].type = ZD_PLANE_OVERLAY; planes[1].enabled = 1;
    planes[1].dst_x = (int32_t)(W / 2u - 96u);
    planes[1].dst_y = (int32_t)(H / 2u - 64u);
    planes[1].dst_w = 192; planes[1].dst_h = 128;
    planes[1].src_w = 192; planes[1].src_h = 128;
    planes[1].stride_bytes = 192u * 4u; planes[1].pixels = small_overlay;
    planes[1].alpha = 128; planes[1].scale = 1;
    if (bench("primary + 192x128 alpha overlay", planes, 2, 0, 0)) return 1;

    planes[1].dst_x = 0; planes[1].dst_y = 0;
    planes[1].dst_w = W; planes[1].dst_h = H;
    planes[1].src_w = W; planes[1].src_h = H;
    planes[1].stride_bytes = W * 4u; planes[1].pixels = full_overlay;
    if (bench("primary + full-screen alpha overlay", planes, 2, 0, 0)) return 1;

    primary_plane(&planes[0], primary, W * 4u, W, H);
    if (bench("full primary + identity gamma", planes, 1,
              identity_gamma, ZD_DISPLAY_GAMMA_ENTRIES)) return 1;

    memset(&planes[0], 0, sizeof(planes[0]));
    planes[0].type = ZD_PLANE_PRIMARY; planes[0].enabled = 1;
    planes[0].dst_w = 256; planes[0].dst_h = 256;
    planes[0].src_w = 256; planes[0].src_h = 256;
    planes[0].stride_bytes = 256u * 4u; planes[0].pixels = rotated;
    planes[0].alpha = 192; planes[0].scale = 1;
    planes[0].transform = ZD_TRANSFORM_ROT_90;
    if (bench("black + 256x256 rotated alpha plane", planes, 1, 0, 0)) return 1;

    for (i = 0; i < PIXELS; i += 4093u) sink ^= output[i];
    printf("checksum=%08x (keep output observable)\n", sink);
    return 0;
}
