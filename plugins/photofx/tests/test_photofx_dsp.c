/* Portable pixel tests for PhotoFX v0.3.0 DSP:
 * - Nikon Zf Twisted-Torus Silver-Halide Film Grain (3 sizes x 6 levels, Y-only, [32,223] knees)
 * - 16x16 High-Resolution Optical Highlight Diffusion (Black Mist / HDF, shadow-clean)
 * - Posture-Aware Quartz 7-Segment LED Date Stamp
 * - Strip-height invariance across 1..32 rows & full-res 5568x3712 host benchmarks */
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
static PfxGrainBakeScratch scratch;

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
    pfx_begin_ex(&state, W, H, posture, seed, options, dt, &scratch);
    assert(state.width == W);
    if (pfx_needs_pass1(&state)) {
        uint32_t step = pfx_pass1_step(&state);
        assert(step > 0u);
        uint8_t p1[PFX_ROWS_Y_ONLY * W];
        for (uint32_t f = pfx_pass1_first(&state); f < H; ) {
            uint32_t max_s = (H - 1u - f) / step + 1u;
            uint32_t cnt = max_s < PFX_ROWS_Y_ONLY ? max_s : PFX_ROWS_Y_ONLY;
            for (uint32_t i = 0; i < cnt; ++i)
                memcpy(p1 + i * W, y + (f + i * step) * PITCH, W);
            pfx_pass1_rows(&state, p1, f, cnt, step, W);
            f += cnt * step;
        }
        pfx_finish_pass1(&state);
    }
    for (uint32_t j = 0; j < H; j += stripe) {
        uint32_t k = H - j < stripe ? H - j : stripe;
        pfx_process(&state, y + j * PITCH, pfx_range_needs_chroma(&state, j, k) ? c + j * PITCH : 0, j, k, PITCH);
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
    run((PfxSettings){.grain_size = PFX_GRAIN_MEDIUM}, 0, 0, PFX_ROWS_Y_ONLY);
    assert(!memcmp(y, source_y, BYTES) && !memcmp(c, source_c, BYTES));

    /* All 3 effects strip-height invariant across 1..16 */
    const PfxSettings all = {
        .grain_level = PFX_GRAIN_L5,
        .grain_size = PFX_GRAIN_LARGE,
        .mist = PFX_MIST_HDF_STRONG,
        .date = PFX_DATE_DATETIME
    };
    const PfxDateTime dt = {.year = 2026, .month = 12, .day = 29, .hour = 22, .minute = 35, .valid = 1};
    run_ex(all, 2, 42, dt, PFX_ROWS_YC);
    memcpy(copy_y, y, BYTES);
    memcpy(copy_c, c, BYTES);
    for (uint32_t stripe = 1; stripe < PFX_ROWS_YC; ++stripe) {
        run_ex(all, 2, 42, dt, stripe);
        assert(!memcmp(y, copy_y, BYTES) && !memcmp(c, copy_c, BYTES));
    }

    /* Grain-only fast path strip-height invariant across 1..16 */
    const PfxSettings grain_only = {.grain_level = PFX_GRAIN_L4, .grain_size = PFX_GRAIN_MEDIUM};
    run(grain_only, 0, 99, PFX_ROWS_Y_ONLY);
    memcpy(copy_y, y, BYTES);
    assert(!memcmp(c, source_c, BYTES));
    for (uint32_t stripe = 1; stripe < PFX_ROWS_Y_ONLY; stripe += 3) {
        run(grain_only, 0, 99, stripe);
        assert(!memcmp(y, copy_y, BYTES) && !memcmp(c, source_c, BYTES));
    }
}

static void diffusion(void)
{
    /* Skin-safe highlight thresholds: sunlit skin tones (<=150) untouched by HDF & Black Mist */
    source(150);
    run((PfxSettings){.mist = PFX_MIST_HDF_STRONG}, 0, 1, PFX_ROWS_YC);
    assert(!memcmp(y, source_y, BYTES) && !memcmp(c, source_c, BYTES));
    source(170);
    run((PfxSettings){.mist = PFX_MIST_BLACK_STRONG}, 0, 1, PFX_ROWS_YC);
    assert(!memcmp(y, source_y, BYTES) && !memcmp(c, source_c, BYTES));

    /* Small specular point light on dark background blooms monotonically */
    source(30);
    for (unsigned dy = 60; dy < 68; ++dy)
        for (unsigned dx = 92; dx < 100; ++dx)
            source_y[dy * PITCH + dx] = 255u;

    run((PfxSettings){.mist = PFX_MIST_BLACK_SOFT}, 0, 1, PFX_ROWS_YC);
    unsigned bm_soft = y[56 * PITCH + 96];
    assert(bm_soft > 30u);

    run((PfxSettings){.mist = PFX_MIST_BLACK_STRONG}, 0, 1, PFX_ROWS_YC);
    unsigned bm_strong = y[56 * PITCH + 96];
    assert(bm_strong > bm_soft);

    run((PfxSettings){.mist = PFX_MIST_HDF_SOFT}, 0, 1, PFX_ROWS_YC);
    unsigned hdf_soft = y[56 * PITCH + 96];
    assert(hdf_soft > 30u);

    run((PfxSettings){.mist = PFX_MIST_HDF_STRONG}, 0, 1, PFX_ROWS_YC);
    unsigned hdf_strong = y[56 * PITCH + 96];
    unsigned hdf_far = y[28 * PITCH + 96];
    assert(hdf_strong > hdf_soft && hdf_far > 30u);
}

static void grain(void)
{
    source(128);
    for (unsigned i = 0; i < W; ++i) {
        source_y[i] = 0;           /* pure black: strictly invariant */
        source_y[PITCH + i] = 255; /* pure white: strictly invariant */
        source_y[2 * PITCH + i] = 10; /* deep shadow: attenuated by Zf knee */
    }
    for (uint32_t sz = PFX_GRAIN_SMALL; sz < PFX_GRAIN_SIZE_COUNT; ++sz) {
        unsigned prev = 0;
        for (uint32_t lvl = PFX_GRAIN_L1; lvl <= PFX_GRAIN_L6; ++lvl) {
            run((PfxSettings){.grain_level = lvl, .grain_size = sz}, 0, 7, PFX_ROWS_Y_ONLY);
            assert(pfx_needs_chroma(&state) == 0);
            assert(!memcmp(c, source_c, BYTES));
            assert(!memcmp(y, source_y, W));
            assert(!memcmp(y + PITCH, source_y + PITCH, W));

            unsigned mid_var = 0, sh_var = 0;
            for (unsigned i = 0; i < W; ++i) {
                int e = (int)y[2 * PITCH + i] - 10;
                sh_var += (unsigned)(e * e);
            }
            for (unsigned j = 3; j < H; ++j)
                for (unsigned i = 0; i < W; ++i) {
                    int e = (int)y[j * PITCH + i] - 128;
                    mid_var += (unsigned)(e * e);
                }
            assert(mid_var > prev);
            assert(mid_var > 2u * (H - 3u) * sh_var);
            prev = mid_var;
        }
    }

    /* Cached tile reuse across shots with fresh per-shot torus shift */
    memset(&state, 0, sizeof state);
    source(128);
    memcpy(y, source_y, BYTES);
    pfx_begin(&state, W, H, 0, 101u, (PfxSettings){.grain_level = PFX_GRAIN_L4, .grain_size = PFX_GRAIN_MEDIUM}, &scratch);
    assert(state.grain_baked_magic == PFX_FG_BAKED_MAGIC);
    uint32_t key1 = state.grain_baked_key;
    uint32_t ox1 = state.grain_ox, oy1 = state.grain_oy;
    for (uint32_t j = 0; j < H; j += PFX_ROWS_Y_ONLY)
        pfx_process(&state, y + j * PITCH, 0, j, H - j < PFX_ROWS_Y_ONLY ? H - j : PFX_ROWS_Y_ONLY, PITCH);
    memcpy(copy_y, y, BYTES);

    memcpy(y, source_y, BYTES);
    pfx_begin(&state, W, H, 0, 202u, (PfxSettings){.grain_level = PFX_GRAIN_L4, .grain_size = PFX_GRAIN_MEDIUM}, 0);
    assert(state.grain_baked_key == key1 && (state.grain_ox != ox1 || state.grain_oy != oy1));
    for (uint32_t j = 0; j < H; j += PFX_ROWS_Y_ONLY)
        pfx_process(&state, y + j * PITCH, 0, j, H - j < PFX_ROWS_Y_ONLY ? H - j : PFX_ROWS_Y_ONLY, PITCH);
    assert(memcmp(copy_y, y, BYTES) != 0);
}

static void date_stamp(void)
{
    source(40);
    run_ex((PfxSettings){.date = PFX_DATE_YYMMDD}, 0, 1, (PfxDateTime){.valid = 0}, PFX_ROWS_Y_ONLY);
    assert(!memcmp(y, source_y, BYTES) && !memcmp(c, source_c, BYTES));

    const PfxDateTime dt = {.year = 2026, .month = 12, .day = 29, .hour = 14, .minute = 35, .valid = 1};
    for (uint32_t d = PFX_DATE_YYMMDD; d <= PFX_DATE_DATETIME; ++d) {
        run_ex((PfxSettings){.date = d}, 0, 1, dt, PFX_ROWS_YC);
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
        pfx_begin_ex(&state, DW, DH, pose, 1, (PfxSettings){.date = PFX_DATE_YYMMDD}, dt, &scratch);
        assert(state.stamp_on);
        for (uint32_t row = 0; row < DH; row += PFX_ROWS_YC) {
            uint32_t k = DH - row < PFX_ROWS_YC ? DH - row : PFX_ROWS_YC;
            pfx_process(&state, dy + row * DW, dc + row * DW, row, k, DW);
        }
        unsigned inside = 0, outside = 0;
        for (unsigned j = 0; j < DH; ++j) {
            for (unsigned i = 0; i < DW; ++i) {
                if (dy[j * DW + i] > 180u) {
                    int in_box = (i >= state.stamp_x0 && i < state.stamp_x1 &&
                                  j >= state.stamp_y0 && j < state.stamp_y1);
                    if (in_box) ++inside; else ++outside;
                }
            }
        }
        if (pose == 0u) assert(DW - state.stamp_x1 < state.stamp_x0 && DH - state.stamp_y1 < state.stamp_y0);
        if (pose == 1u) assert(state.stamp_x0 < DW - state.stamp_x1 && DH - state.stamp_y1 < state.stamp_y0);
        if (pose == 2u) assert(DW - state.stamp_x1 < state.stamp_x0 && state.stamp_y0 < DH - state.stamp_y1);
        if (pose == 3u) assert(state.stamp_x0 < DW - state.stamp_x1 && state.stamp_y0 < DH - state.stamp_y1);
        assert(inside > 10u && outside == 0u);
    }
}

static void bounds(void)
{
    const PfxSettings all = {PFX_GRAIN_L3, PFX_GRAIN_MEDIUM, PFX_MIST_HDF_SOFT, PFX_DATE_YYMMDD};
    uint8_t tiny[2] = {120, 120}, tiny_c[2] = {128, 128};
    pfx_begin(&state, 3, 1, 0, 1, all, &scratch);
    pfx_process(&state, tiny, tiny_c, 0, 1, 2);
    assert(!state.width && tiny[0] == 120);
    pfx_begin(&state, PFX_WIDTH + 2u, 1, 0, 1, all, &scratch);
    assert(!state.width);
    pfx_begin(&state, 2, PFX_MAX_HEIGHT + 1u, 0, 1, all, &scratch);
    assert(!state.width);
    pfx_begin(&state, 2, 1, 0, 1, (PfxSettings){.grain_level = PFX_GRAIN_LEVEL_COUNT}, &scratch);
    assert(!state.width);
    pfx_begin(&state, 2, 1, 0, 1, (PfxSettings){.grain_size = PFX_GRAIN_SIZE_COUNT}, &scratch);
    assert(!state.width);
    pfx_begin(&state, 2, 1, 0, 1, (PfxSettings){.mist = PFX_MIST_COUNT}, &scratch);
    assert(!state.width);
    pfx_begin(&state, 2, 1, 0, 1, (PfxSettings){.date = PFX_DATE_COUNT}, &scratch);
    assert(!state.width);

    pfx_begin(&state, 2, 1, 0, 1, all, &scratch);
    pfx_process(&state, tiny, tiny_c, 1, 1, 2);
    pfx_process(&state, tiny, tiny_c, 0, 2, 2);
    pfx_process(&state, tiny, tiny_c, 0, 1, 1);
    pfx_process(&state, tiny, tiny_c, 0, 1, UINT32_MAX);
    pfx_process(&state, tiny, tiny_c, 0, 0, 2);
    assert(!state.next && tiny[0] == 120 && tiny_c[1] == 128);
    pfx_process(&state, tiny, 0, 0, 1, 2); /* Y-only allowed when stamp_on == 0! */
    assert(state.next == 1u);

    /* Reject c == NULL when row overlaps an active Date Stamp */
    const PfxDateTime dt_ok = {.year = 2026, .month = 12, .day = 30, .valid = 1};
    pfx_begin_ex(&state, 320u, 240u, 0u, 1u, (PfxSettings){.date = PFX_DATE_YYMMDD}, dt_ok, &scratch);
    assert(state.stamp_on && pfx_range_needs_chroma(&state, state.stamp_y0, 1u) == 1);
    state.next = state.stamp_y0;
    pfx_process(&state, source_y, 0, state.stamp_y0, 1u, 320u);
    assert(state.next == state.stamp_y0);

    /* Tall portrait image (width < 1024, height > 2104) uses 16x16 grid without overflowing gh */
    pfx_begin(&state, 960u, 2200u, 1u, 1u, (PfxSettings){.mist = PFX_MIST_HDF_STRONG}, &scratch);
    assert(state.width == 960u && state.cell_shift == 4u &&
           state.gw <= PFX_MAX_GW && state.gh <= PFX_MAX_GH && !pfx_is_noop(&state));

    /* 1620x1080 playback preview uses 8x8 mist grid (matching full-res halo scale) and reuses cached hi-res grain tile */
    pfx_begin_photo(&state, 5568u, 3712u, 0u, 10u,
                    (PfxSettings){.grain_level = PFX_GRAIN_L4, .grain_size = PFX_GRAIN_MEDIUM, .mist = PFX_MIST_BLACK_STRONG},
                    (PfxDateTime){0}, &scratch, 0);
    uint32_t hi_key = state.grain_baked_key;
    assert(state.cell_shift == 4u && (hi_key >> 16) == 1u);
    pfx_begin_photo(&state, 1620u, 1080u, 0u, 11u,
                    (PfxSettings){.grain_level = PFX_GRAIN_L4, .grain_size = PFX_GRAIN_MEDIUM, .mist = PFX_MIST_BLACK_STRONG},
                    (PfxDateTime){0}, 0, 1);
    assert(state.width == 1620u && state.cell_shift == 3u && state.gw == 203u && state.gh == 135u &&
           state.grain_baked_key == hi_key);

    /* Date-only with invalid RTC reports pfx_is_noop() == 1 */
    pfx_begin_ex(&state, 320u, 240u, 0u, 1u, (PfxSettings){.date = PFX_DATE_YYMMDD},
                 (PfxDateTime){.valid = 0}, &scratch);
    assert(state.width == 320u && pfx_is_noop(&state) == 1);
    pfx_begin_ex(&state, 320u, 240u, 0u, 1u, (PfxSettings){.date = PFX_DATE_YYMMDD},
                 (PfxDateTime){.year = 2026, .month = 12, .day = 30, .valid = 1}, &scratch);
    assert(state.width == 320u && pfx_is_noop(&state) == 0);
}

static void bench_full_res(void)
{
    enum { FW = 5568, FH = 3712 };
    static uint8_t strip[PFX_ROWS_Y_ONLY * FW];
    memset(strip, 140, sizeof strip);
    memset(&state, 0, sizeof state);

    /* Benchmark 1: Grain-only (cached tile + 16-row Y-only fast path) */
    const PfxSettings grain_only = {.grain_level = PFX_GRAIN_L4, .grain_size = PFX_GRAIN_MEDIUM};
    pfx_begin(&state, FW, FH, 0, 1, grain_only, &scratch); /* warm bake */
    clock_t g0 = clock();
    pfx_begin(&state, FW, FH, 0, 2, grain_only, &scratch);
    for (uint32_t f = 0; f < FH; f += PFX_ROWS_Y_ONLY) {
        uint32_t cnt = FH - f < PFX_ROWS_Y_ONLY ? FH - f : PFX_ROWS_Y_ONLY;
        pfx_process(&state, strip, 0, f, cnt, FW);
    }
    clock_t g1 = clock();

    /* Warm-bake Large 9x9 grain before benchmarking steady-state per-photo time */
    const PfxSettings all = {
        .grain_level = PFX_GRAIN_L4,
        .grain_size = PFX_GRAIN_LARGE,
        .mist = PFX_MIST_HDF_STRONG,
        .date = PFX_DATE_YYMMDD
    };
    const PfxDateTime dt = {.year = 2026, .month = 12, .day = 29, .hour = 22, .minute = 35, .valid = 1};
    pfx_begin_ex(&state, FW, FH, 0, 41, all, dt, &scratch);

    /* Benchmark 2: Mist-only on bright highlight scene (Y-only 32-row, full bloom) */
    const PfxSettings mist_only = {.mist = PFX_MIST_HDF_STRONG};
    memset(strip, 230, sizeof strip);
    clock_t m0 = clock();
    pfx_begin_ex(&state, FW, FH, 0, 42, mist_only, dt, &scratch);
    uint32_t step = pfx_pass1_step(&state);
    for (uint32_t f = pfx_pass1_first(&state); f < FH; ) {
        uint32_t max_s = (FH - 1u - f) / step + 1u;
        uint32_t cnt = max_s < PFX_ROWS_Y_ONLY ? max_s : PFX_ROWS_Y_ONLY;
        pfx_pass1_rows(&state, strip, f, cnt, step, FW);
        f += cnt * step;
    }
    pfx_finish_pass1(&state);
    for (uint32_t f = 0; f < FH; f += PFX_ROWS_Y_ONLY) {
        uint32_t cnt = FH - f < PFX_ROWS_Y_ONLY ? FH - f : PFX_ROWS_Y_ONLY;
        pfx_process(&state, strip, 0, f, cnt, FW);
    }
    clock_t m1 = clock();

    /* Benchmark 3: All 3 effects steady-state on midtone scene (zero-bloom fast skip) */
    memset(strip, 140, sizeof strip);
    clock_t t0 = clock();
    pfx_begin_ex(&state, FW, FH, 0, 43, all, dt, &scratch);
    step = pfx_pass1_step(&state);
    for (uint32_t f = pfx_pass1_first(&state); f < FH; ) {
        uint32_t max_s = (FH - 1u - f) / step + 1u;
        uint32_t cnt = max_s < PFX_ROWS_Y_ONLY ? max_s : PFX_ROWS_Y_ONLY;
        pfx_pass1_rows(&state, strip, f, cnt, step, FW);
        f += cnt * step;
    }
    pfx_finish_pass1(&state);
    for (uint32_t f = 0; f < FH; ) {
        int need_c = 0;
        uint32_t cnt = pfx_strip_rows(&state, f, &need_c);
        pfx_process(&state, strip, need_c ? strip + PFX_ROWS_YC * FW : 0, f, cnt, FW);
        f += cnt;
    }
    clock_t t1 = clock();

    /* Benchmark 4: All 3 effects steady-state on bright highlight scene (full bloom) */
    memset(strip, 230, sizeof strip);
    clock_t b0 = clock();
    pfx_begin_ex(&state, FW, FH, 0, 44, all, dt, &scratch);
    for (uint32_t f = pfx_pass1_first(&state); f < FH; ) {
        uint32_t max_s = (FH - 1u - f) / step + 1u;
        uint32_t cnt = max_s < PFX_ROWS_Y_ONLY ? max_s : PFX_ROWS_Y_ONLY;
        pfx_pass1_rows(&state, strip, f, cnt, step, FW);
        f += cnt * step;
    }
    pfx_finish_pass1(&state);
    for (uint32_t f = 0; f < FH; ) {
        int need_c = 0;
        uint32_t cnt = pfx_strip_rows(&state, f, &need_c);
        pfx_process(&state, strip, need_c ? strip + PFX_ROWS_YC * FW : 0, f, cnt, FW);
        f += cnt;
    }
    clock_t b1 = clock();

    double g_ms = (double)(g1 - g0) * 1000.0 / (double)CLOCKS_PER_SEC;
    double m_ms = (double)(m1 - m0) * 1000.0 / (double)CLOCKS_PER_SEC;
    double a_ms = (double)(t1 - t0) * 1000.0 / (double)CLOCKS_PER_SEC;
    double b_ms = (double)(b1 - b0) * 1000.0 / (double)CLOCKS_PER_SEC;
    printf("PhotoFX v0.3.0 5568x3712 host bench: grain %.1f ms | mist-full %.1f ms | all-3 sparse %.1f ms | all-3 full %.1f ms (state %u B, strip %u B)\n",
           g_ms, m_ms, a_ms, b_ms, (unsigned)sizeof state, (unsigned)sizeof strip);
}

int main(void)
{
    stripes();
    diffusion();
    grain();
    date_stamp();
    bounds();
    bench_full_res();
    printf("PhotoFX DSP v0.3.0 passed: Nikon Zf grain, Y-only 16x16 Black Mist/HDF, stamp-only C, 1..32 rows\n");
    return 0;
}
