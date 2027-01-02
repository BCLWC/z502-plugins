/* PhotoFX v0.3.0 for camera.photo.finish v1.
 * Focused 3-effect pipeline: Nikon Zf twisted-torus film grain (3 sizes x 6 levels, Y-only),
 * 16x16 high-resolution Black Mist / HDF, and posture-aware Quartz 7-segment LED date stamp.
 * Features cursor retention, debounced CFG auto-save, boot auto-restore, live status,
 * and shared 32-row Y-only / 16-row stamp-only Y+C strip buffer (reused for grain bake). */
#include "fenestra_sdk.h"
#include "port_menu.h"
#include "port_photo_finish.h"
#include "../../common/cfg.h"
#include "photofx_dsp.h"

#define CFG_NAME "PHOTOFX.CFG"
#define PFX_CFG_V3_TAG UINT32_C(0x00030000)
#define STRIP_POOL_BYTES (PFX_ROWS_Y_ONLY * PFX_WIDTH)
enum { LEASE_MS = 10000, RETRIES = 4, SAVE_DEBOUNCE_TICKS = 3 };
enum Choice { OFF, GRAIN_LEVEL, GRAIN_SIZE, MIST, DATE, STATUS, CHOICES };
enum Note { NONE, NO_PORT, INTERRUPTED, UNSAVED };
enum Phase {
    MENU_BIND, MENU_REGISTER, INITIAL_LIST, LIST, POLL, UNLOAD_SELF,
    CARD_BIND, FILE_OPEN, FILE_READ, FILE_WRITE, FILE_CLOSE, CARD_RELEASE,
    PHOTO_BIND, REGISTER, TAKE, TIME_QUERY, PASS1_READ, APPLY_FX, READ_ROWS, WRITE_ROWS,
    DONE, UNREGISTER, RELEASE
};

static const FxZ63Menu2Row menu_row = {
    .size = sizeof(FxZ63Menu2Row), .version = FX_Z63_MENU2_VERSION,
    .id = "z502_photofx", .place = FX_Z63_MENU_PLACE_CAT_PHOTO,
    .control = FX_Z63_MENU2_CONTROL_LIST, .order = 95,
    .visible = 1u, .enabled = 1u,
    .title_zh = u"照片特效 PhotoFX", .title_en = u"PhotoFX",
    .help_zh = u"按 OK 立即生效并自动保存",
    .help_en = u"OK applies and saves."
};

static struct {
    FxSdkClient client;
    uint32_t owner, generation, row, retries, stopping;
    uint64_t menu, card, file, photo;
    enum Phase phase;
    enum Note note;
    PfxSettings active, photo_active;
    uint32_t selected_row;
    uint32_t saved0, saving, transfer_ok, dirty_cfg, cfg_rd_tries;
    uint32_t save_pending, save_ticks, want_self_unload;
    uint32_t done_count, skip_count, last_refused, status_dirty, no_apply_fx;
    FxPhotoPicture picture;
    PfxDateTime time_now;
    uint32_t first, pass1_first;
    PfxDsp dsp;
    union {
        uint8_t strip[STRIP_POOL_BYTES];
        PfxGrainBakeScratch bake;
    } buf;
} s;

_Static_assert(CHOICES <= FX_Z63_MENU2_LIST_CHUNK, "one atomic list update");
_Static_assert(PFX_ROWS_Y_ONLY <= FX_PHOTO_ROWS_MAX, "Y-only strip fits READ/WRITE");
_Static_assert(PFX_ROWS_YC * 2u == PFX_ROWS_Y_ONLY, "shared strip splits cleanly into Y+C");
_Static_assert(STRIP_POOL_BYTES >= sizeof(PfxGrainBakeScratch), "strip pool holds grain bake scratch");
_Static_assert(sizeof s <= 310u * 1024u, "PhotoFX v0.4.0 resident state budget");

static PfxSettings default_settings(void) {
    return (PfxSettings){ .grain_size = PFX_GRAIN_MEDIUM };
}

static uint32_t packed0(PfxSettings p) {
    return p.grain_level | (p.grain_size << 8) | (p.mist << 16) | (p.date << 24);
}

static int any_enabled(PfxSettings p) {
    return (p.grain_level | p.mist | p.date) != 0u;
}

static int cfg_needs_save(void) {
    return s.dirty_cfg || packed0(s.active) != s.saved0;
}

static PfxSettings unpack(uint32_t w0) {
    return (PfxSettings){
        .grain_level = w0 & 255u,
        .grain_size  = (w0 >> 8) & 255u,
        .mist        = (w0 >> 16) & 255u,
        .date        = w0 >> 24
    };
}

static int valid_settings(PfxSettings p) {
    return p.grain_level < PFX_GRAIN_LEVEL_COUNT &&
           p.grain_size < PFX_GRAIN_SIZE_COUNT &&
           p.mist < PFX_MIST_COUNT &&
           p.date < PFX_DATE_COUNT;
}

static int decode(const FxServiceReply *r) {
    uint32_t words[3];
    if (!z502_cfg_decode(r->data, r->bytes, CFG_NAME, words))
        return 0;
    if (words[1] != 0u || words[2] != PFX_CFG_V3_TAG)
        return 0;
    const PfxSettings p = unpack(words[0]);
    if (!valid_settings(p)) return 0;
    s.saved0 = words[0];
    return 1;
}

static uint8_t *strip_y(void) {
    return s.buf.strip;
}

static uint8_t *strip_c(void) {
    return s.buf.strip + PFX_ROWS_YC * PFX_WIDTH;
}

static FxResult call(const FxServiceModule *a, uint64_t h, uint32_t op,
                     const void *p, uint32_t n) {
    return fx_sdk_platform(&s.client, a, FX_BIND_CALL, h, op, 0u, p, n);
}

static FxResult release(const FxServiceModule *a, uint64_t h) {
    return fx_sdk_platform(&s.client, a, FX_BIND_CLOSE, h, 0u, 0u, 0, 0u);
}

static FxResult menu(const FxServiceModule *a, uint32_t op, const void *p, uint32_t n) {
    return call(a, s.menu, (FX_Z63_MENU2_VERSION << 8) | op, p, n);
}

static uint32_t put_str(uint16_t *dst, uint32_t n, const uint16_t *src) {
    while (*src && n + 1u < FX_Z63_MENU2_LIST_LABEL_UTF16) dst[n++] = *src++;
    dst[n] = 0;
    return n;
}

static uint32_t put_u32(uint16_t *dst, uint32_t n, uint32_t v) {
    char tmp[12];
    uint32_t len = 0u;
    if (!v) {
        if (n + 1u < FX_Z63_MENU2_LIST_LABEL_UTF16) dst[n++] = (uint16_t)'0';
        dst[n] = 0;
        return n;
    }
    while (v && len < 12u) { tmp[len++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (len && n + 1u < FX_Z63_MENU2_LIST_LABEL_UTF16) dst[n++] = (uint16_t)tmp[--len];
    dst[n] = 0;
    return n;
}

static void label(uint16_t *dst, const uint16_t *name, const uint16_t *value) {
    uint32_t n = put_str(dst, 0u, name);
    (void)put_str(dst, n, value);
}

static void status_label(uint16_t *dst) {
    uint32_t n = put_str(dst, 0u, u"  状态  ");
    if (s.note == NO_PORT) { (void)put_str(dst, n, u"不可用"); return; }
    if (s.note == INTERRUPTED) { (void)put_str(dst, n, u"中断 (按OK重试)"); return; }
    if (s.note == UNSAVED) {
        (void)put_str(dst, n, any_enabled(s.active) ? u"已开启 未保存" : u"已关闭 未保存");
        return;
    }
    if (s.save_pending && cfg_needs_save()) {
        (void)put_str(dst, n, any_enabled(s.active) ? u"已开启 待保存" : u"已关闭 待保存");
        return;
    }
    if (!any_enabled(s.active)) { (void)put_str(dst, n, u"已关闭"); return; }
    if (s.last_refused) {
        const uint16_t *why =
            s.last_refused == FX_PHOTO_BURST ? u"连拍跳过" :
            s.last_refused == FX_PHOTO_FORMAT ? u"格式跳过" :
            s.last_refused == FX_PHOTO_SIZE ? u"尺寸跳过" : u"内存跳过";
        n = put_str(dst, n, why);
        if (s.skip_count) {
            n = put_str(dst, n, u" ");
            (void)put_u32(dst, n, s.skip_count);
        }
        return;
    }
    if (s.done_count) {
        n = put_str(dst, n, u"完成 ");
        n = put_u32(dst, n, s.done_count);
        if (s.skip_count) {
            n = put_str(dst, n, u" 跳 ");
            (void)put_u32(dst, n, s.skip_count);
        }
        return;
    }
    (void)put_str(dst, n, s.photo ? u"已开启" : u"开启中");
}

static FxResult labels(const FxServiceModule *a) {
    static const uint16_t glvl_lbl[][7] = {
        u"关 Off", u"1 级", u"2 级", u"3 级", u"4 级", u"5 级", u"6 级"
    };
    static const uint16_t gsz_lbl[][6] = {
        u"小 3×3", u"中 5×5", u"大 9×9"
    };
    static const uint16_t mist_lbl[][7] = {
        u"关 Off", u"黑柔 轻", u"黑柔 强", u"HDF 轻", u"HDF 强"
    };
    static const uint16_t date_lbl[][13] = {
        u"关 Off", u"YY MM DD", u"YYYY.MM.DD", u"MM DD YY", u"YYMMDD HH:MM"
    };

    int on = any_enabled(s.active);
    FxZ63Menu2ListChunk list = {
        .handle = s.row, .total = CHOICES, .count = CHOICES,
        .selected = s.selected_row < CHOICES ? s.selected_row : OFF
    };
    label(list.labels[OFF], on ? u"  关闭全部 Off" : u"* 关闭全部 Off", u"");
    label(list.labels[GRAIN_LEVEL],
          s.active.grain_level ? u"* 纹理强度  " : u"  纹理强度  ",
          glvl_lbl[s.active.grain_level]);
    label(list.labels[GRAIN_SIZE],
          s.active.grain_level ? u"* 纹理大小  " : u"  纹理大小  ",
          gsz_lbl[s.active.grain_size]);
    label(list.labels[MIST],
          s.active.mist ? u"* 柔焦 Mist  " : u"  柔焦 Mist  ",
          mist_lbl[s.active.mist]);
    label(list.labels[DATE],
          s.active.date ? u"* 日期水印  " : u"  日期水印  ",
          date_lbl[s.active.date]);
    status_label(list.labels[STATUS]);
    s.status_dirty = 0u;
    return menu(a, FX_Z63_MENU2_LIST_SET, &list, sizeof list);
}

static uint32_t strip_rows(int *need_c) {
    return pfx_strip_rows(&s.dsp, s.first, need_c);
}

static uint32_t pass1_rows_count(void) {
    uint32_t step = pfx_pass1_step(&s.dsp);
    if (!step || s.pass1_first >= s.picture.height) return 0u;
    uint32_t max_samples = (s.picture.height - 1u - s.pass1_first) / step + 1u;
    return max_samples < PFX_ROWS_Y_ONLY ? max_samples : PFX_ROWS_Y_ONLY;
}

static uint32_t photo_seed(void) {
    uint32_t seed = s.picture.sequence * UINT32_C(0x9e3779b1);
    if (s.time_now.valid) {
        seed ^= ((uint32_t)s.time_now.year << 16) ^
                ((uint32_t)s.time_now.month << 12) ^
                ((uint32_t)s.time_now.day << 7) ^
                ((uint32_t)s.time_now.hour << 6) ^
                (uint32_t)s.time_now.minute;
    }
    return pfx_hash32(seed);
}

static void schedule_save(uint32_t immediate) {
    if (immediate) {
        s.save_pending = 0u;
        s.save_ticks = 0u;
        s.saving = (uint32_t)cfg_needs_save();
        s.phase = s.saving ? CARD_BIND : LIST;
    } else {
        if (cfg_needs_save()) {
            s.save_pending = 1u;
            s.save_ticks = SAVE_DEBOUNCE_TICKS;
        } else {
            s.save_pending = 0u;
            s.save_ticks = 0u;
        }
        s.phase = LIST;
    }
}

static FxResult submit(const FxServiceModule *a) {
    switch (s.phase) {
    case MENU_BIND:
        return fx_sdk_open(&s.client, a, FX_Z63_MENU_BINDING, FX_Z63_MENU_VERSION);
    case MENU_REGISTER:
        return menu(a, FX_Z63_MENU2_REGISTER, &menu_row, sizeof menu_row);
    case INITIAL_LIST:
    case LIST:
        return labels(a);
    case POLL: {
        FxZ63MenuHandle h = {s.row, 0u};
        return menu(a, FX_Z63_MENU2_EVENT, &h, sizeof h);
    }
    case UNLOAD_SELF:
        return menu(a, FX_Z63_MENU2_UNLOAD_SELF, 0, 0u);
    case CARD_BIND:
        return fx_sdk_open(&s.client, a, Z502_CFG_BINDING, Z502_CFG_VERSION);
    case FILE_OPEN: {
        FxFileRequest q = {.mode = s.saving ? FX_FILE_WRITE_TRUNCATE : FX_FILE_READ_ONLY};
        z502_cfg_name(&q, CFG_NAME);
        return call(a, s.card, FX_FILE_OPEN, &q, sizeof q);
    }
    case FILE_READ: {
        FxFileRequest q = {.handle = s.file, .bytes = Z502_CFG_BYTES + 1u};
        return call(a, s.card, FX_FILE_READ, &q, sizeof q);
    }
    case FILE_WRITE: {
        Z502CfgWrite w = {0};
        w.req.handle = s.file;
        w.req.bytes = Z502_CFG_BYTES;
        z502_cfg_encode(w.record, CFG_NAME, packed0(s.active), 0u, PFX_CFG_V3_TAG);
        return call(a, s.card, FX_FILE_WRITE, &w, sizeof w);
    }
    case FILE_CLOSE: {
        FxFileRequest q = {.handle = s.file};
        return call(a, s.card, FX_FILE_CLOSE, &q, sizeof q);
    }
    case CARD_RELEASE:
        return release(a, s.card);
    case PHOTO_BIND:
        return fx_sdk_open(&s.client, a, FX_PHOTO_FINISH_BINDING, FX_PHOTO_FINISH_VERSION);
    case REGISTER: {
        FxPhotoRegister reg = {.order = FX_PHOTO_ORDER_FILM, .limit_ms = LEASE_MS};
        return call(a, s.photo, FX_PHOTO_REGISTER, &reg, sizeof reg);
    }
    case TAKE:
        return call(a, s.photo, FX_PHOTO_TAKE, 0, 0u);
    case TIME_QUERY:
        return call(a, s.photo, FX_PHOTO_TIME, 0, 0u);
    case PASS1_READ: {
        FxPhotoRows rows = {
            .lease = s.picture.lease, .first = s.pass1_first,
            .rows = pass1_rows_count(), .every = pfx_pass1_step(&s.dsp),
            .stride = s.picture.width,
            .y = (uintptr_t)strip_y(), .c = 0u
        };
        return call(a, s.photo, FX_PHOTO_READ, &rows, sizeof rows);
    }
    case APPLY_FX: {
        FxPhotoFxApply q = { .lease = s.picture.lease };
        if (s.dsp.grain_level) {
            q.flags |= FX_PHOTO_FX_GRAIN;
            q.grain_ox = s.dsp.grain_ox;
            q.grain_oy = s.dsp.grain_oy;
            q.grain_tile = (uintptr_t)s.dsp.grain_tile;
        }
        if (s.dsp.mist) {
            q.flags |= FX_PHOTO_FX_MIST;
            q.cell_shift = s.dsp.cell_shift;
            q.gw = s.dsp.gw;
            q.gh = s.dsp.gh;
            q.mist_core = (uintptr_t)s.dsp.core;
        }
        if (s.dsp.stamp_on) {
            q.flags |= FX_PHOTO_FX_STAMP;
            q.posture = s.dsp.posture;
            q.stamp_mw = s.dsp.stamp_mw;
            q.stamp_w = s.dsp.stamp_w;
            q.stamp_h = s.dsp.stamp_h;
            q.stamp_x0 = s.dsp.stamp_x0;
            q.stamp_y0 = s.dsp.stamp_y0;
            q.stamp_x1 = s.dsp.stamp_x1;
            q.stamp_y1 = s.dsp.stamp_y1;
            q.date_mask = (uintptr_t)s.dsp.u.date.mask;
            q.date_glow = (uintptr_t)s.dsp.u.date.glow;
        }
        return call(a, s.photo, FX_PHOTO_APPLY_FX, &q, sizeof q);
    }
    case READ_ROWS:
    case WRITE_ROWS: {
        int need_c = 0;
        uint32_t n = strip_rows(&need_c);
        FxPhotoRows rows = {
            .lease = s.picture.lease, .first = s.first,
            .rows = n, .every = 1u, .stride = s.picture.width,
            .y = (uintptr_t)strip_y(),
            .c = need_c ? (uintptr_t)strip_c() : 0u
        };
        return call(a, s.photo, s.phase == READ_ROWS ? FX_PHOTO_READ : FX_PHOTO_WRITE,
                    &rows, sizeof rows);
    }
    case DONE: {
        FxPhotoDone d = {.lease = s.picture.lease, .changed = s.first != 0u};
        return call(a, s.photo, FX_PHOTO_DONE, &d, sizeof d);
    }
    case UNREGISTER:
        return call(a, s.photo, FX_PHOTO_UNREGISTER, 0, 0u);
    case RELEASE:
        return release(a, s.photo);
    }
    return FX_STATE;
}

static void disarm(enum Note note) {
    s.note = note;
    if (s.photo) s.phase = UNREGISTER;
    else s.phase = LIST;
}

static void apply_change(uint32_t immediate_save) {
    s.note = NONE;
    if (!any_enabled(s.active)) {
        if (s.photo) {
            s.save_pending = (uint32_t)cfg_needs_save();
            s.save_ticks = (immediate_save || !s.save_pending) ? 0u : SAVE_DEBOUNCE_TICKS;
            s.phase = UNREGISTER;
        } else {
            schedule_save(immediate_save);
        }
    } else if (s.photo) {
        schedule_save(immediate_save);
    } else {
        s.save_pending = (uint32_t)cfg_needs_save();
        s.save_ticks = (immediate_save || !s.save_pending) ? 0u : SAVE_DEBOUNCE_TICKS;
        s.phase = PHOTO_BIND;
    }
}

static void choose(uint32_t choice) {
    s.selected_row = choice;
    switch (choice) {
    case OFF:
        s.active = default_settings();
        s.last_refused = 0u;
        s.dirty_cfg = 1u;
        s.want_self_unload = 1u;
        apply_change(1u);
        break;
    case GRAIN_LEVEL:
        s.want_self_unload = 0u;
        s.active.grain_level = (s.active.grain_level + 1u) % PFX_GRAIN_LEVEL_COUNT;
        apply_change(0u);
        break;
    case GRAIN_SIZE:
        s.want_self_unload = 0u;
        s.active.grain_size = (s.active.grain_size + 1u) % PFX_GRAIN_SIZE_COUNT;
        apply_change(0u);
        break;
    case MIST:
        s.want_self_unload = 0u;
        s.active.mist = (s.active.mist + 1u) % PFX_MIST_COUNT;
        apply_change(0u);
        break;
    case DATE:
        s.want_self_unload = 0u;
        s.active.date = (s.active.date + 1u) % PFX_DATE_COUNT;
        apply_change(0u);
        break;
    case STATUS:
        if (any_enabled(s.active) && !s.photo) { s.note = NONE; s.phase = PHOTO_BIND; }
        else { s.last_refused = 0u; s.phase = LIST; }
        break;
    default:
        s.phase = LIST;
        break;
    }
}

static void begin_photo(void) {
    s.first = 0u;
    s.pass1_first = 0u;
    pfx_begin_photo(&s.dsp, s.picture.width, s.picture.height,
                    s.picture.posture, photo_seed(), s.photo_active, s.time_now,
                    &s.buf.bake, s.picture.step != 0u);
    if (!s.dsp.width) {
        ++s.skip_count;
        s.last_refused = FX_PHOTO_SIZE;
        s.status_dirty = 1u;
        s.phase = DONE;
        return;
    }
    if (pfx_is_noop(&s.dsp)) {
        s.phase = DONE;
        return;
    }
    s.pass1_first = pfx_pass1_first(&s.dsp);
    s.phase = pfx_needs_pass1(&s.dsp) ? PASS1_READ : (s.no_apply_fx ? READ_ROWS : APPLY_FX);
}

static void take_picture(const FxServiceReply *r) {
    if (r->result == FX_EMPTY) {
        s.phase = s.status_dirty ? LIST : POLL;
        return;
    }
    if (r->result != FX_OK || r->bytes != sizeof s.picture) {
        disarm(INTERRUPTED);
        return;
    }
    FxPhotoPicture *p = &s.picture;
    __builtin_memcpy(p, r->data, sizeof *p);
    s.first = 0u;
    s.pass1_first = 0u;
    s.time_now = (PfxDateTime){0};
    if (!p->lease) {
        if (p->refused) {
            ++s.skip_count;
            s.last_refused = p->refused;
            s.status_dirty = 1u;
            s.phase = LIST;
            return;
        }
        s.phase = POLL;
        return;
    }
    if (p->refused || p->format || !p->width || (p->width & 1u) ||
        p->width > PFX_WIDTH || !p->height || p->height > PFX_MAX_HEIGHT ||
        p->reserved[0] || p->reserved[1] || p->reserved[2]) {
        ++s.skip_count;
        s.last_refused = p->refused ? p->refused : (p->format ? FX_PHOTO_FORMAT : FX_PHOTO_SIZE);
        s.status_dirty = 1u;
        s.phase = DONE;
        return;
    }
    s.photo_active = s.active;
    if (s.photo_active.date) s.phase = TIME_QUERY;
    else begin_photo();
}

static int consume(const FxServiceReply *r) {
    int ok = r->result == FX_OK;
    uint64_t v = r->value[0];
    if (r->result == FX_BUSY &&
        (s.retries < RETRIES || s.phase == UNREGISTER || s.phase == RELEASE)) { ++s.retries; return 1; }
    s.retries = 0u;
    switch (s.phase) {
    case MENU_BIND:
        if (!ok || !v) return 0;
        s.menu = v;
        s.phase = MENU_REGISTER;
        break;
    case MENU_REGISTER:
        if (!ok || !v || v > UINT32_MAX) return 0;
        s.row = (uint32_t)v;
        s.active = default_settings();
        s.saved0 = packed0(s.active);
        s.selected_row = OFF;
        s.phase = INITIAL_LIST;
        break;
    case INITIAL_LIST:
        if (!ok) return 0;
        s.phase = CARD_BIND;
        break;
    case LIST:
        if (!ok) return 0;
        s.phase = s.photo ? TAKE : POLL;
        break;
    case POLL:
        s.phase = s.photo ? TAKE : POLL;
        if (!ok && r->result != FX_EMPTY) return 0;
        if (ok && r->bytes == sizeof(FxZ63Menu2Event)) {
            FxZ63Menu2Event e;
            __builtin_memcpy(&e, r->data, sizeof e);
            if (e.handle == s.row && e.event == 1u && !e.reserved && e.value < CHOICES)
                choose(e.value);
        } else if (s.save_pending) {
            if (s.save_ticks > 0u) {
                --s.save_ticks;
            } else {
                s.save_pending = 0u;
                if (cfg_needs_save()) {
                    s.saving = 1u;
                    s.phase = CARD_BIND;
                } else if (s.status_dirty) {
                    s.phase = LIST;
                }
            }
        } else if (s.status_dirty) {
            s.phase = LIST;
        } else if (s.want_self_unload && !any_enabled(s.active) && !s.photo && !s.saving) {
            s.want_self_unload = 0u;
            s.phase = UNLOAD_SELF;
        }
        break;
    case UNLOAD_SELF:
        s.phase = POLL;
        break;
    case CARD_BIND:
        if (ok && v) { s.card = v; s.phase = FILE_OPEN; }
        else { if (s.saving) { s.saving = 0u; s.note = UNSAVED; } s.phase = LIST; }
        break;
    case FILE_OPEN:
        if (ok && v) {
            s.cfg_rd_tries = 0u;
            s.file = v;
            s.phase = s.saving ? FILE_WRITE : FILE_READ;
        } else if (!s.saving && r->result != FX_EMPTY && s.cfg_rd_tries < 4u) {
            ++s.cfg_rd_tries;
        } else {
            s.cfg_rd_tries = 0u;
            if (s.saving) s.note = UNSAVED;
            s.phase = CARD_RELEASE;
        }
        break;
    case FILE_READ:
        s.transfer_ok = (uint32_t)(ok && decode(r));
        s.phase = FILE_CLOSE;
        break;
    case FILE_WRITE:
        s.transfer_ok = ok && v == Z502_CFG_BYTES;
        s.phase = FILE_CLOSE;
        break;
    case FILE_CLOSE:
        s.file = 0u;
        if (!ok || !s.transfer_ok) {
            if (s.saving) {
                s.saved0 = UINT32_MAX;
                s.note = UNSAVED;
                s.dirty_cfg = 1u;
            } else {
                s.active = default_settings();
                s.saved0 = packed0(s.active);
                s.selected_row = OFF;
            }
        } else if (s.saving) {
            s.saved0 = packed0(s.active);
            s.dirty_cfg = 0u;
            if (s.note == UNSAVED) s.note = NONE;
        } else {
            s.active = unpack(s.saved0);
            s.dirty_cfg = 0u;
            s.selected_row = s.active.grain_level ? GRAIN_LEVEL :
                             (s.active.mist ? MIST : (s.active.date ? DATE : OFF));
        }
        s.phase = CARD_RELEASE;
        break;
    case CARD_RELEASE:
        if (!ok && r->result != FX_STALE) return 0;
        s.card = 0u;
        if (s.saving) { s.saving = 0u; s.phase = LIST; }
        else if (any_enabled(s.active) && !s.photo) s.phase = PHOTO_BIND;
        else s.phase = LIST;
        break;
    case PHOTO_BIND:
        if (ok && v) { s.photo = v; s.phase = REGISTER; }
        else disarm(NO_PORT);
        break;
    case REGISTER:
        if (ok && v >= FX_PHOTO_LIMIT_MIN_MS && v <= LEASE_MS) {
            s.note = NONE;
            if (s.save_pending && !s.save_ticks) schedule_save(1u);
            else s.phase = LIST;
        } else {
            disarm(NO_PORT);
        }
        break;
    case TAKE:
        take_picture(r);
        break;
    case TIME_QUERY:
        s.time_now = (PfxDateTime){0};
        if (ok && r->bytes == sizeof(FxPhotoTime)) {
            FxPhotoTime t;
            __builtin_memcpy(&t, r->data, sizeof t);
            if (t.valid && t.year >= 2000u && t.year <= 2099u &&
                t.month >= 1u && t.month <= 12u && t.day >= 1u && t.day <= 31u &&
                t.hour < 24u && t.minute < 60u && !t.reserved[0] && !t.reserved[1]) {
                s.time_now = (PfxDateTime){
                    .year = t.year, .month = t.month, .day = t.day,
                    .hour = t.hour, .minute = t.minute, .valid = 1u
                };
            }
        }
        begin_photo();
        break;
    case PASS1_READ:
        if (!ok) {
            disarm(INTERRUPTED);
            if (r->result != FX_STALE && r->result != FX_STATE) s.phase = DONE;
        } else {
            uint32_t step = pfx_pass1_step(&s.dsp);
            uint32_t n = pass1_rows_count();
            pfx_pass1_rows(&s.dsp, strip_y(), s.pass1_first, n, step, s.picture.width);
            s.pass1_first += n * step;
            if (s.pass1_first >= s.picture.height) {
                pfx_finish_pass1(&s.dsp);
                s.first = 0u;
                s.phase = s.no_apply_fx ? READ_ROWS : APPLY_FX;
            }
        }
        break;
    case APPLY_FX:
        if (ok) {
            s.first = s.picture.height;
            s.phase = DONE;
        } else if (r->result == FX_ARGUMENT || r->result == FX_CAPABILITY) {
            s.no_apply_fx = 1u;
            s.first = 0u;
            s.phase = READ_ROWS;
        } else {
            disarm(INTERRUPTED);
            if (r->result != FX_STALE && r->result != FX_STATE) s.phase = DONE;
        }
        break;
    case READ_ROWS:
    case WRITE_ROWS:
        if (!ok) {
            disarm(INTERRUPTED);
            if (r->result != FX_STALE && r->result != FX_STATE) s.phase = DONE;
        } else if (s.phase == READ_ROWS) {
            int need_c = 0;
            uint32_t n = strip_rows(&need_c);
            uint8_t *cp = need_c ? strip_c() : 0;
            pfx_process(&s.dsp, strip_y(), cp, s.first, n, s.picture.width);
            s.phase = WRITE_ROWS;
        } else {
            s.first += strip_rows(0);
            s.phase = s.first == s.picture.height ? DONE : READ_ROWS;
        }
        break;
    case DONE: {
        uint32_t changed = s.first != 0u;
        s.picture.lease = 0u;
        if (!ok || s.note == INTERRUPTED) {
            disarm(INTERRUPTED);
        } else {
            if (changed && !s.picture.step) { ++s.done_count; s.last_refused = 0u; s.status_dirty = 1u; }
            s.phase = s.status_dirty ? LIST : (s.picture.step && s.photo ? TAKE : POLL);
        }
        break;
    }
    case UNREGISTER:
        if (!ok && r->result != FX_STALE && r->result != FX_STATE && r->result != FX_INTERRUPTED) return 0;
        s.phase = RELEASE;
        break;
    case RELEASE:
        if (!ok && r->result != FX_STALE) return 0;
        s.photo = 0u;
        s.picture.lease = 0u;
        if (!any_enabled(s.active) && s.save_pending && !s.save_ticks) schedule_save(1u);
        else s.phase = LIST;
        break;
    }
    return 1;
}

static FxResult stop(const FxServiceModule *a) {
    s.client.pending = 0u;
    if (!s.stopping) {
        s.stopping = 1u;
        if (s.phase == RELEASE) s.photo = 0u;
        if (s.phase == FILE_CLOSE) s.file = 0u;
        if (s.phase == CARD_RELEASE) s.card = 0u;
        if (s.photo && s.phase != UNREGISTER)
            return call(a, s.photo, FX_PHOTO_UNREGISTER, 0, 0u);
    }
    if (s.photo) { uint64_t h = s.photo; s.photo = 0u; return release(a, h); }
    if (s.file) {
        FxFileRequest q = {.handle = s.file};
        s.file = 0u;
        return call(a, s.card, FX_FILE_CLOSE, &q, sizeof q);
    }
    if (s.card) { uint64_t h = s.card; s.card = 0u; return release(a, h); }
    if (s.menu) { uint64_t h = s.menu; s.menu = 0u; return release(a, h); }
    return fx_sdk_submit(&s.client, a, FX_S_EVENT, 0, 0, 0u);
}

int fenestra_module_entry(const FxModuleServices *base) {
    if (!base || base->abi != FX_ABI || base->bytes != sizeof(FxServiceModule)) return 1;
    const FxServiceModule *a = (const FxServiceModule *)base;
    if (!a->exchange || a->service_abi != FX_SERVICE_ABI || !a->owner || !a->generation) return 2;
    if (!s.owner) { s.owner = a->owner; s.generation = a->generation; }
    if (s.owner != a->owner || s.generation != a->generation) return 3;
    if (a->event == FX_EVENT_STOP || s.stopping) return stop(a) == FX_OK ? 0 : 4;
    if (s.client.pending) {
        FxServiceReply reply;
        FxResult rc = fx_sdk_take(&s.client, a, &reply);
        if (rc == FX_BUSY) return 0;
        if (rc != FX_OK || !consume(&reply)) return 5;
    }
    return submit(a) == FX_OK ? 0 : 6;
}
