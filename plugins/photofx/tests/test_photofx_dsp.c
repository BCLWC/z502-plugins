/* Portable pixel tests for PhotoFX v0.2.0 DSP (2-pass Optical Diffusion,
 * Multi-Scale Silver-Salt Grain, Anchor-Interpolated Light Leak, Quartz Date Stamp,
 * Vignette, Borders, and B&W Grain C-plane skip). */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../photofx_dsp.h"

enum { W = 192, H = 128, PITCH = W + 11, BYTES = PITCH * H };
static uint8_t source_y[BYTES], source_c[BYTES], y[BYTES], c[BYTES], copy_y[BYTES], copy_c[BYTES];
static PfxDsp state;

static void source(uint8_t luma)
{
    memset(source_y, luma, BYTES);
    for (unsigned i = 0; i < BYTES; ++i)
        source_c[i] = (uint8_t)((i % PITCH) % 2u ? 177u : 79u);
}

static void run_ex(PfxSettings options, uint32_t posture, uint32_t seed,
                   PfxDateTime dt, uint32_t stripe)
{
    memcpy(y, source_y, BYTES);
    memcpy(c, source_c, BYTES);
    memset(&state, 0xa5, sizeof state);
    pfx_begin_ex(&state, W, H, posture, seed, options, dt);
    assert(state.width == W);
    if (pfx_needs_pass1(&state)) {
        uint32_t step = pfx_pass1_step(&state);
        assert(step > 0u);
        uint8_t p1[PFX_ROWS * W];
        for (uint32_t f = 0; f < H; ) {
            uint32_t max_s = (H - 1u - f) / step + 1u;
            uint32_t cnt = max_s < PFX_ROWS ? max_s : PFX_ROWS;
            for (uint32_t i = 0; i < cnt; ++i)
                memcpy(p1 + i * W, y + (f + i * step) * PITCH, W);
            pfx_pass1_rows(&state, p1, f, cnt, step, W);
            f += cnt * step;
        }
        pfx_finish_pass1(&state);
    }
    for (uint32_t j = 0; j < H; j += stripe) {
        uint32_t k = H - j < stripe ? H - j : stripe;
        pfx_process(&state, y + j * PITCH, pfx_needs_chroma(&state) ? c + j * PITCH : 0, j, k, PITCH);
        assert(state.next == j + k);
    }
    for (uint32_t j = 0; j < H; ++j) {
        assert(!memcmp(y + j * PITCH + W, source_y + j * PITCH + W, PITCH - W));
        assert(!memcmp(c + j * PITCH + W, source_c + j * PITCH + W, PITCH - W));
    }
}

static void run(PfxSettings options, uint32_t posture, uint32_t seed, uint32_t stripe)
{
    run_ex(options, posture, seed, (PfxDateTime){0}, stripe);
}

static void stripes(void)
{
    for (unsigned i = 0; i < BYTES; ++i) {
        source_y[i] = (uint8_t)(i * 37u + (i >> 11));
        source_c[i] = (uint8_t)(i * 51u);
    }
    run((PfxSettings){0}, 0, 0, PFX_ROWS);
    assert(!memcmp(y, source_y, BYTES) && !memcmp(c, source_c, BYTES));

    const PfxSettings all = {
        .grain = PFX_GRAIN_CNEG_HI,
        .mist = PFX_MIST_HDF_HI,
        .vignette = PFX_VIG_STRONG,
        .border = PFX_BORDER_POLAROID,
        .leak = PFX_LEAK_RETRO,
        .date = PFX_DATE_DATETIME
    };
    const PfxDateTime dt = {.year = 2026, .month = 12, .day = 29, .hour = 22, .minute = 35, .valid = 1};
    run_ex(all, 2, 42, dt, PFX_ROWS);
    memcpy(copy_y, y, BYTES);
    memcpy(copy_c, c, BYTES);
    for (uint32_t stripe = 1; stripe < PFX_ROWS; ++stripe) {
        run_ex(all, 2, 42, dt, stripe);
        assert(!memcmp(y, copy_y, BYTES) && !memcmp(c, copy_c, BYTES));
    }
}

static void diffusion(void)
{
    source(127);
    run((PfxSettings){.mist = PFX_MIST_BLACK_100}, 0, 1, PFX_ROWS);
    assert(!memcmp(y, source_y, BYTES) && !memcmp(c, source_c, BYTES));

    run((PfxSettings){.mist = PFX_MIST_WHITE_100}, 0, 1, PFX_ROWS);
    assert(y[H / 2 * PITCH + W / 2] > 127u);

    source(30);
    for (unsigned dy = 60; dy < 68; ++dy)
        for (unsigned dx = 92; dx < 100; ++dx)
            source_y[dy * PITCH + dx] = 255u;

    unsigned prev = 30u;
    for (uint32_t m = PFX_MIST_WHITE_25; m <= PFX_MIST_WHITE_100; ++m) {
        run((PfxSettings){.mist = m}, 0, 1, PFX_ROWS);
        unsigned ring = y[52 * PITCH + 96];
        assert(ring > prev);
        prev = ring;
    }

    prev = 30u;
    for (uint32_t m = PFX_MIST_BLACK_25; m <= PFX_MIST_BLACK_100; ++m) {
        run((PfxSettings){.mist = m}, 0, 1, PFX_ROWS);
        unsigned ring = y[52 * PITCH + 96];
        assert(ring > prev);
        prev = ring;
    }

    prev = 30u;
    unsigned far_ring = 30u;
    for (uint32_t m = PFX_MIST_HDF_LO; m <= PFX_MIST_HDF_HI; ++m) {
        run((PfxSettings){.mist = m}, 0, 1, PFX_ROWS);
        unsigned ring = y[52 * PITCH + 96];
        assert(ring > prev);
        prev = ring;
        far_ring = y[28 * PITCH + 96];
    }
    assert(far_ring > 30u);
}

static void grain(void)
{
    source(128);
    for (unsigned i = 0; i < W; ++i) {
        source_y[i] = 0;
        source_y[PITCH + i] = 255;
        source_y[2 * PITCH + i] = 15;
    }
    unsigned prev = 0;
    for (uint32_t g = PFX_GRAIN_CNEG_LO; g <= PFX_GRAIN_CNEG_HI; ++g) {
        run((PfxSettings){.grain = g}, 0, 7, PFX_ROWS);
        assert(pfx_needs_chroma(&state) == 1);
        assert(memcmp(c + 3 * PITCH, source_c + 3 * PITCH, W) != 0);
        unsigned spread = 0, shadow = 0;
        for (unsigned i = 0; i < W; ++i) {
            int e = (int)y[2 * PITCH + i] - 15;
            shadow += (unsigned)(e * e);
        }
        for (unsigned j = 3; j < H; ++j)
            for (unsigned i = 0; i < W; ++i) {
                int e = (int)y[j * PITCH + i] - 128;
                spread += (unsigned)(e * e);
            }
        assert(spread > prev && spread > 5u * (H - 3u) * shadow);
        assert(!memcmp(y, source_y, W));
        assert(!memcmp(y + PITCH, source_y + PITCH, W));
        prev = spread;
    }
    /* B&W grain skips chroma completely (c == NULL fast path) */
    prev = 0;
    for (uint32_t g = PFX_GRAIN_BW_LO; g <= PFX_GRAIN_BW_HI; ++g) {
        run((PfxSettings){.grain = g}, 0, 7, PFX_ROWS);
        assert(pfx_needs_chroma(&state) == 0);
        assert(!memcmp(c, source_c, BYTES));
        unsigned spread = 0;
        for (unsigned j = 3; j < H; ++j)
            for (unsigned i = 0; i < W; ++i) {
                int e = (int)y[j * PITCH + i] - 128;
                spread += (unsigned)(e * e);
            }
        assert(spread > prev);
        prev = spread;
    }
}

static void light_leak(void)
{
    source(90);
    for (uint32_t lk = PFX_LEAK_SOFT; lk <= PFX_LEAK_RETRO; ++lk) {
        run((PfxSettings){.leak = lk}, 0, 12345u, PFX_ROWS);
        unsigned lifted = 0;
        for (unsigned j = 0; j < H; ++j)
            for (unsigned i = 0; i < W; ++i)
                if (y[j * PITCH + i] > 95u) ++lifted;
        assert(lifted > 200u);
    }
    run((PfxSettings){.leak = PFX_LEAK_HIGH}, 0, 111u, PFX_ROWS);
    memcpy(copy_y, y, BYTES);
    run((PfxSettings){.leak = PFX_LEAK_HIGH}, 0, 111u, PFX_ROWS);
    assert(!memcmp(copy_y, y, BYTES));
    run((PfxSettings){.leak = PFX_LEAK_HIGH}, 0, 99999u, PFX_ROWS);
    assert(memcmp(copy_y, y, BYTES) != 0);
}

static void date_stamp(void)
{
    source(40);
    run_ex((PfxSettings){.date = PFX_DATE_YYMMDD}, 0, 1, (PfxDateTime){.valid = 0}, PFX_ROWS);
    assert(!memcmp(y, source_y, BYTES) && !memcmp(c, source_c, BYTES));

    const PfxDateTime dt = {.year = 2026, .month = 12, .day = 29, .hour = 14, .minute = 35, .valid = 1};
    for (uint32_t d = PFX_DATE_YYMMDD; d <= PFX_DATE_DATETIME; ++d) {
        run_ex((PfxSettings){.date = d}, 0, 1, dt, PFX_ROWS);
        unsigned bright = 0;
        for (unsigned j = H / 2; j < H; ++j)
            for (unsigned i = W / 2; i < W; ++i)
                if (y[j * PITCH + i] > 200u && c[j * PITCH + i + (i & 1 ? 0 : 1)] > 190u) ++bright;
        assert(bright > 5u);
    }
    enum { DW = 320, DH = 240 };
    static uint8_t dy[DW * DH], dc[DW * DH];
    for (uint32_t pose = 0; pose < 4u; ++pose) {
        memset(dy, 40, sizeof dy);
        memset(dc, 128, sizeof dc);
        pfx_begin_ex(&state, DW, DH, pose, 1,
                     (PfxSettings){.date = PFX_DATE_YYMMDD, .border = PFX_BORDER_POLAROID}, dt);
        assert(state.stamp_on);
        for (uint32_t row = 0; row < DH; row += PFX_ROWS) {
            uint32_t k = DH - row < PFX_ROWS ? DH - row : PFX_ROWS;
            pfx_process(&state, dy + row * DW, dc + row * DW, row, k, DW);
        }
        assert(state.stamp_x0 >= state.left && state.stamp_x1 <= state.right);
        assert(state.stamp_y0 >= state.top && state.stamp_y1 <= state.bottom);
        unsigned inside = 0, outside = 0;
        for (unsigned j = state.top; j < state.bottom; ++j) {
            for (unsigned i = state.left; i < state.right; ++i) {
                if (dy[j * DW + i] > 180u) {
                    int in_box = (i >= state.stamp_x0 && i < state.stamp_x1 &&
                                  j >= state.stamp_y0 && j < state.stamp_y1);
                    if (in_box) ++inside; else ++outside;
                }
            }
        }
        if (pose == 0u) assert(state.right - state.stamp_x1 < state.stamp_x0 - state.left &&
                               state.bottom - state.stamp_y1 < state.stamp_y0 - state.top);
        if (pose == 1u) assert(state.stamp_x0 - state.left < state.right - state.stamp_x1 &&
                               state.bottom - state.stamp_y1 < state.stamp_y0 - state.top);
        if (pose == 2u) assert(state.right - state.stamp_x1 < state.stamp_x0 - state.left &&
                               state.stamp_y0 - state.top < state.bottom - state.stamp_y1);
        if (pose == 3u) assert(state.stamp_x0 - state.left < state.right - state.stamp_x1 &&
                               state.stamp_y0 - state.top < state.bottom - state.stamp_y1);
        assert(inside > 10u && outside == 0u);
    }
}

static void vignette(void)
{
    source(170);
    run((PfxSettings){.vignette = PFX_VIG_MILD}, 0, 0, PFX_ROWS);
    unsigned corner = y[0];
    assert(corner < 170u);
    run((PfxSettings){.vignette = PFX_VIG_STRONG}, 0, 0, PFX_ROWS);
    assert(y[0] < corner && y[W / 2] > y[0] && y[W / 2] < 170);
    assert(y[(H / 2) * PITCH + W / 2] == 170 && c[0] > 79 && c[1] < 177);
    for (unsigned j = 0; j < H; ++j)
        for (unsigned i = 0; i < W; ++i) {
            assert(y[j * PITCH + i] == y[j * PITCH + W - 1u - i]);
            assert(y[j * PITCH + i] == y[(H - 1u - j) * PITCH + i]);
        }
}

static void borders(void)
{
    const uint32_t poses[] = {0, 1, 2, 3, 255};
    source(103);
    for (uint32_t i = 0; i < sizeof poses / sizeof poses[0]; ++i) {
        run((PfxSettings){.border = PFX_BORDER_POLAROID}, poses[i], 1, 5);
        for (unsigned j = 0; j < H; ++j) {
            for (unsigned x = 0; x < W; ++x) {
                unsigned left = i == 1 ? 20u : 6u;
                unsigned right = i == 2 ? 20u : 6u;
                unsigned top = i == 3 ? 20u : 6u;
                unsigned bottom = i == 0 || i == 4 ? 20u : 6u;
                int border = x < left || x >= W - right || j < top || j >= H - bottom;
                unsigned at = j * PITCH + x;
                assert(y[at] == (border ? 248 : 103));
                assert(c[at] == (border ? 128 : source_c[at]));
            }
        }
    }
    run((PfxSettings){.border = PFX_BORDER_BLACK}, 1, 0, 2);
    assert(y[0] == 12 && c[0] == 128 && c[1] == 128);
    assert(y[2u * PITCH + 2u] == 103);
}

static void bounds(void)
{
    const PfxSettings all = {3, 9, 2, 2, 4, 4};
    uint8_t tiny[2] = {1, 2}, tiny_c[2] = {3, 4};
    pfx_begin(&state, 3, 1, 0, 1, all);
    pfx_process(&state, tiny, tiny_c, 0, 1, 2);
    assert(!state.width && tiny[0] == 1);
    pfx_begin(&state, PFX_WIDTH + 2u, 1, 0, 1, all);
    assert(!state.width);
    pfx_begin(&state, 2, 1, 0, 1, (PfxSettings){.mist = PFX_MIST_COUNT});
    assert(!state.width);
    pfx_begin(&state, 2, 1, 0, 1, (PfxSettings){.grain = PFX_GRAIN_COUNT});
    assert(!state.width);
    pfx_begin(&state, 2, 1, 0, 1, (PfxSettings){.leak = PFX_LEAK_COUNT});
    assert(!state.width);
    pfx_begin(&state, 2, 1, 0, 1, (PfxSettings){.date = PFX_DATE_COUNT});
    assert(!state.width);
    pfx_begin(&state, 2, 1, 0, 1, all);
    pfx_process(&state, tiny, tiny_c, 1, 1, 2);
    pfx_process(&state, tiny, tiny_c, 0, 2, 2);
    pfx_process(&state, tiny, tiny_c, 0, 1, 1);
    pfx_process(&state, tiny, tiny_c, 0, 1, UINT32_MAX);
    pfx_process(&state, tiny, tiny_c, 0, 0, 2);
    pfx_process(&state, tiny, 0, 0, 1, 2); /* rejected when chroma needed */
    assert(!state.next && tiny[0] == 1 && tiny_c[1] == 4);
    pfx_process(&state, tiny, tiny_c, 0, 1, 2);
    assert(state.next == 1u && tiny[0] == 248 && tiny[1] == 248 && tiny_c[1] == 128);
    static uint8_t wide[PFX_WIDTH * 3u], color[PFX_WIDTH * 3u];
    pfx_begin(&state, PFX_WIDTH, 3, 0, 1, all);
    pfx_process(&state, wide, color, 0, 3, PFX_WIDTH);
    assert(state.next == 3u && color[sizeof color - 1u] == 128u);
}

static void bench_full_res(void)
{
    enum { FW = 5568, FH = 3712 };
    static uint8_t by[PFX_ROWS * FW], bc[PFX_ROWS * FW];
    memset(by, 140, sizeof by);
    memset(bc, 128, sizeof bc);
    const PfxSettings all = {
        .grain = PFX_GRAIN_CNEG_MD,
        .mist = PFX_MIST_HDF_MD,
        .vignette = PFX_VIG_MILD,
        .border = PFX_BORDER_POLAROID,
        .leak = PFX_LEAK_MED,
        .date = PFX_DATE_YYMMDD
    };
    const PfxDateTime dt = {.year = 2026, .month = 12, .day = 29, .hour = 22, .minute = 35, .valid = 1};
    clock_t t0 = clock();
    pfx_begin_ex(&state, FW, FH, 0, 42, all, dt);
    uint32_t step = pfx_pass1_step(&state);
    for (uint32_t f = 0; f < FH; ) {
        uint32_t max_s = (FH - 1u - f) / step + 1u;
        uint32_t cnt = max_s < PFX_ROWS ? max_s : PFX_ROWS;
        pfx_pass1_rows(&state, by, f, cnt, step, FW);
        f += cnt * step;
    }
    pfx_finish_pass1(&state);
    for (uint32_t f = 0; f < FH; f += PFX_ROWS) {
        uint32_t cnt = FH - f < PFX_ROWS ? FH - f : PFX_ROWS;
        pfx_process(&state, by, bc, f, cnt, FW);
    }
    clock_t t1 = clock();
    double ms = (double)(t1 - t0) * 1000.0 / (double)CLOCKS_PER_SEC;
    printf("PhotoFX DSP 5568x3712 all-6-effects host bench: %.1f ms (state %u B, strip %u B)\n",
           ms, (unsigned)sizeof state, (unsigned)(sizeof by + sizeof bc));
}

int main(void)
{
    stripes();
    diffusion();
    grain();
    light_leak();
    date_stamp();
    vignette();
    borders();
    bounds();
    bench_full_res();
    printf("PhotoFX DSP v0.2.0 passed: HDF, White/Black Mist, CNeg/BW Grain, Light Leak, Date Stamp, Vignette, Borders, 1..8 rows\n");
    return 0;
}
