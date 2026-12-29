/* PhotoFX v0.2.0 for camera.photo.finish v1.
 * Instant-apply menu with auto-save, boot auto-restore, live processed/skipped status,
 * optional C-plane skip (B&W-only grain), and 2-pass strip DSP. */
#include "fenestra_sdk.h"
#include "port_menu.h"
#include "port_photo_finish.h"
#include "../../common/cfg.h"
#include "photofx_dsp.h"

#define CFG_NAME "PHOTOFX.CFG"
#define STRIP_BYTES (PFX_ROWS * PFX_WIDTH)
enum { MAX_HEIGHT = 4000, LEASE_MS = 10000, RETRIES = 4 };
enum Choice { OFF, MIST, GRAIN, LEAK, DATE, VIGNETTE, BORDER, STATUS, CHOICES };
enum Note { NONE, NO_PORT, INTERRUPTED, UNSAVED };
enum Phase {
    MENU_BIND, MENU_REGISTER, INITIAL_LIST, LIST, POLL,
    CARD_BIND, FILE_OPEN, FILE_READ, FILE_WRITE, FILE_CLOSE, CARD_RELEASE,
    PHOTO_BIND, REGISTER, TAKE, TIME_QUERY, PASS1_READ, READ_ROWS, WRITE_ROWS,
    DONE, UNREGISTER, RELEASE
};

static const FxZ63Menu2Row menu_row = {
    .size = sizeof(FxZ63Menu2Row), .version = FX_Z63_MENU2_VERSION,
    .id = "z502_photofx", .place = FX_Z63_MENU_PLACE_CAT_PHOTO,
    .control = FX_Z63_MENU2_CONTROL_LIST, .order = 95,
    .visible = 1u, .enabled = 1u,
    .title_zh = u"照片特效 PhotoFX", .title_en = u"PhotoFX",
    .help_zh = u"按 OK 立即生效并自动保存",
    .help_en = u"OK applies and saves immediately."
};

static struct {
    FxSdkClient client;
    uint32_t owner, generation, row, retries, stopping;
    uint64_t menu, card, file, photo;
    enum Phase phase;
    enum Note note;
    PfxSettings active, photo_active;
    uint32_t saved0, saved1, saving, transfer_ok, dirty_cfg, cfg_rd_tries;
    uint32_t done_count, skip_count, last_refused, status_dirty;
    FxPhotoPicture picture;
    PfxDateTime time_now;
    uint32_t first, pass1_first;
    PfxDsp dsp;
    uint8_t y[STRIP_BYTES], c[STRIP_BYTES];
} s;

_Static_assert(CHOICES <= FX_Z63_MENU2_LIST_CHUNK, "one atomic list update");
_Static_assert(PFX_ROWS <= FX_PHOTO_ROWS_MAX, "strip fits READ/WRITE");
_Static_assert(sizeof s <= 180u * 1024u, "PhotoFX resident state budget");

static uint32_t packed0(PfxSettings p) {
    return p.grain | (p.mist << 8) | (p.vignette << 16) | (p.border << 24);
}

static uint32_t packed1(PfxSettings p) {
    return p.leak | (p.date << 8);
}

static int any_enabled(PfxSettings p) {
    return (packed0(p) | packed1(p)) != 0u;
}

static PfxSettings unpack(uint32_t w0, uint32_t w1) {
    return (PfxSettings){
        .grain    = w0 & 255u,
        .mist     = (w0 >> 8) & 255u,
        .vignette = (w0 >> 16) & 255u,
        .border   = w0 >> 24,
        .leak     = w1 & 255u,
        .date     = (w1 >> 8) & 255u
    };
}

static int valid_settings(PfxSettings p, uint32_t w1) {
    if ((w1 >> 16) != 0u) return 0;
    return p.grain < PFX_GRAIN_COUNT && p.mist < PFX_MIST_COUNT &&
           p.vignette < PFX_VIG_COUNT && p.border < PFX_BORDER_COUNT &&
           p.leak < PFX_LEAK_COUNT && p.date < PFX_DATE_COUNT;
}

static int decode(const FxServiceReply *r) {
    uint32_t words[3];
    if (!z502_cfg_decode(r->data, r->bytes, CFG_NAME, words) || words[2])
        return 0;
    const PfxSettings p = unpack(words[0], words[1]);
    if (!valid_settings(p, words[1])) return 0;
    s.saved0 = words[0];
    s.saved1 = words[1];
    return 1;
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
    if (s.note == UNSAVED) { (void)put_str(dst, n, u"已开启 未保存"); return; }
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
    static const uint16_t mist_lbl[][10] = {
        u"关 Off", u"白柔 1/4", u"白柔 1/2", u"白柔 1",
        u"黑柔 1/4", u"黑柔 1/2", u"黑柔 1",
        u"HDF 轻", u"HDF 中", u"HDF 强"
    };
    static const uint16_t grain_lbl[][8] = {
        u"关 Off", u"彩负 轻", u"彩负 中", u"彩负 强",
        u"黑白 轻", u"黑白 中", u"黑白 强"
    };
    static const uint16_t leak_lbl[][11] = {
        u"关 Off", u"暖光 轻", u"暖光 中", u"暖光 强", u"混色 Retro"
    };
    static const uint16_t date_lbl[][13] = {
        u"关 Off", u"YY MM DD", u"YYYY.MM.DD", u"MM DD YY", u"YYMMDD HH:MM"
    };
    static const uint16_t vig_lbl[][6] = {u"关 Off", u"轻 1", u"强 2"};
    static const uint16_t frame_lbl[][13] = {
        u"关 Off", u"白边 White", u"拍立得 Wide", u"黑边 Black"
    };

    int on = any_enabled(s.active);
    FxZ63Menu2ListChunk list = {
        .handle = s.row, .total = CHOICES, .count = CHOICES,
        .selected = on ? MIST : OFF
    };
    label(list.labels[OFF], on ? u"  关闭全部 Off" : u"* 关闭全部 Off", u"");
    label(list.labels[MIST], s.active.mist ? u"* 柔焦 Mist  " : u"  柔焦 Mist  ", mist_lbl[s.active.mist]);
    label(list.labels[GRAIN], s.active.grain ? u"* 纹理 Grain  " : u"  纹理 Grain  ", grain_lbl[s.active.grain]);
    label(list.labels[LEAK], s.active.leak ? u"* 暖光 Leak  " : u"  暖光 Leak  ", leak_lbl[s.active.leak]);
    label(list.labels[DATE], s.active.date ? u"* 日期 Date  " : u"  日期 Date  ", date_lbl[s.active.date]);
    label(list.labels[VIGNETTE], s.active.vignette ? u"* 暗角 Vignette  " : u"  暗角 Vignette  ", vig_lbl[s.active.vignette]);
    label(list.labels[BORDER], s.active.border ? u"* 边框 Frame  " : u"  边框 Frame  ", frame_lbl[s.active.border]);
    status_label(list.labels[STATUS]);
    s.status_dirty = 0u;
    return menu(a, FX_Z63_MENU2_LIST_SET, &list, sizeof list);
}

static uint32_t strip_rows(void) {
    uint32_t remaining = s.picture.height - s.first;
    return remaining < PFX_ROWS ? remaining : PFX_ROWS;
}

static uint32_t pass1_rows_count(void) {
    uint32_t step = pfx_pass1_step(&s.dsp);
    if (!step || s.pass1_first >= s.picture.height) return 0u;
    uint32_t max_samples = (s.picture.height - 1u - s.pass1_first) / step + 1u;
    return max_samples < PFX_ROWS ? max_samples : PFX_ROWS;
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

static void save_or_list(void) {
    s.saving = s.dirty_cfg || (packed0(s.active) != s.saved0 || packed1(s.active) != s.saved1);
    s.phase = s.saving ? CARD_BIND : LIST;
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
        z502_cfg_encode(w.record, CFG_NAME, packed0(s.active), packed1(s.active), 0u);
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
            .y = (uintptr_t)s.y, .c = 0u
        };
        return call(a, s.photo, FX_PHOTO_READ, &rows, sizeof rows);
    }
    case READ_ROWS:
    case WRITE_ROWS: {
        FxPhotoRows rows = {
            .lease = s.picture.lease, .first = s.first,
            .rows = strip_rows(), .every = 1u, .stride = s.picture.width,
            .y = (uintptr_t)s.y,
            .c = pfx_needs_chroma(&s.dsp) ? (uintptr_t)s.c : 0u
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

static void apply_change(void) {
    s.note = NONE;
    if (!any_enabled(s.active)) {
        if (s.photo) s.phase = UNREGISTER;
        else save_or_list();
    } else if (s.photo) {
        save_or_list();
    } else {
        s.phase = PHOTO_BIND;
    }
}

static void choose(uint32_t choice) {
    switch (choice) {
    case OFF:
        s.active = (PfxSettings){0};
        s.last_refused = 0u;
        s.dirty_cfg = 1u;
        apply_change();
        break;
    case MIST:     s.active.mist     = (s.active.mist + 1u) % PFX_MIST_COUNT; apply_change(); break;
    case GRAIN:    s.active.grain    = (s.active.grain + 1u) % PFX_GRAIN_COUNT; apply_change(); break;
    case LEAK:     s.active.leak     = (s.active.leak + 1u) % PFX_LEAK_COUNT; apply_change(); break;
    case DATE:     s.active.date     = (s.active.date + 1u) % PFX_DATE_COUNT; apply_change(); break;
    case VIGNETTE: s.active.vignette = (s.active.vignette + 1u) % PFX_VIG_COUNT; apply_change(); break;
    case BORDER:   s.active.border   = (s.active.border + 1u) % PFX_BORDER_COUNT; apply_change(); break;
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
    pfx_begin_ex(&s.dsp, s.picture.width, s.picture.height,
                 s.picture.posture, photo_seed(), s.photo_active, s.time_now);
    s.phase = pfx_needs_pass1(&s.dsp) ? PASS1_READ : READ_ROWS;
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
        p->width > PFX_WIDTH || !p->height || p->height > MAX_HEIGHT ||
        p->reserved[0] || p->reserved[1] || p->reserved[2]) {
        ++s.skip_count;
        s.last_refused = p->refused ? p->refused : (p->format ? FX_PHOTO_FORMAT : FX_PHOTO_SIZE);
        s.status_dirty = 1u;
        s.phase = DONE;
        return;
    }
    s.photo_active = s.active;
    if (s.photo_active.date || s.photo_active.leak) s.phase = TIME_QUERY;
    else begin_photo();
}

static int consume(const FxServiceReply *r) {
    int ok = r->result == FX_OK;
    uint64_t v = r->value[0];
    if (r->result == FX_BUSY && s.retries < RETRIES) { ++s.retries; return 1; }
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
        } else if (s.status_dirty) {
            s.phase = LIST;
        }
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
            s.saved0 = 0u;
            s.saved1 = 0u;
            if (s.saving) { s.note = UNSAVED; s.dirty_cfg = 1u; }
            else s.active = (PfxSettings){0};
        } else if (s.saving) {
            s.saved0 = packed0(s.active);
            s.saved1 = packed1(s.active);
            s.dirty_cfg = 0u;
        } else {
            s.active = unpack(s.saved0, s.saved1);
            s.dirty_cfg = 0u;
        }
        s.phase = CARD_RELEASE;
        break;
    case CARD_RELEASE:
        if (!ok) return 0;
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
            save_or_list();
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
            pfx_pass1_rows(&s.dsp, s.y, s.pass1_first, n, step, s.picture.width);
            s.pass1_first += n * step;
            if (s.pass1_first >= s.picture.height) {
                pfx_finish_pass1(&s.dsp);
                s.first = 0u;
                s.phase = READ_ROWS;
            }
        }
        break;
    case READ_ROWS:
    case WRITE_ROWS:
        if (!ok) {
            disarm(INTERRUPTED);
            if (r->result != FX_STALE && r->result != FX_STATE) s.phase = DONE;
        } else if (s.phase == READ_ROWS) {
            uint8_t *cp = pfx_needs_chroma(&s.dsp) ? s.c : 0;
            pfx_process(&s.dsp, s.y, cp, s.first, strip_rows(), s.picture.width);
            s.phase = WRITE_ROWS;
        } else {
            s.first += strip_rows();
            s.phase = s.first == s.picture.height ? DONE : READ_ROWS;
        }
        break;
    case DONE: {
        uint32_t changed = s.first != 0u;
        s.picture.lease = 0u;
        if (!ok || s.note == INTERRUPTED) {
            disarm(INTERRUPTED);
        } else {
            if (changed) { ++s.done_count; s.last_refused = 0u; s.status_dirty = 1u; }
            s.phase = s.status_dirty ? LIST : POLL;
        }
        break;
    }
    case UNREGISTER:
        if (!ok && r->result != FX_STALE && r->result != FX_STATE) return 0;
        s.phase = RELEASE;
        break;
    case RELEASE:
        if (!ok) return 0;
        s.photo = 0u;
        s.picture.lease = 0u;
        if (!any_enabled(s.active)) save_or_list();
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
