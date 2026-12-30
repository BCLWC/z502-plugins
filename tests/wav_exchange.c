/* Host exchange for the auto-scanning shutter sound plugin: card.files directory scan,
 * paginated MENU2 list updates, multi-format WAV decoding (8/16/24/32-bit PCM, 32-bit float,
 * WAVE_FORMAT_EXTENSIBLE), camera.photo.wav_shutter publish/volume/silent_sound, and
 * filename-hash SHUTTR.CFG persistence. */
#include <assert.h>
#include <string.h>
#include "../common/plugin.h"
#include "port_wav_shutter.h"

extern int fenestra_module_entry(const FxModuleServices *);
static FxServiceExchange ex;
static FxServiceModule api;

enum { MENU_TOKEN = 51, ROW = 7, SILENT_ROW = 8, CFG_TOKEN = 77, SERVICE_TOKEN = 89 };
#define CFG_FD UINT64_C(0x100000005)
#define DIR_FD UINT64_C(0x200000009)
#define WAV_FD UINT64_C(0x30000000b)
#define MENU_OP(op) ((FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_##op)
#define Q ex.request

static void response(uint32_t rc, uint64_t value, const void *data, uint32_t n) {
    ex.reply = (FxServiceReply){.sequence = Q.sequence, .result = rc, .value = {value}, .bytes = n};
    if (data) memcpy(ex.reply.data, data, n);
}
static void step(void) {
    uint32_t seq = Q.sequence;
    assert(fenestra_module_entry(&api.base) == 0);
    assert(Q.sequence == seq + 1u && Q.generation == api.generation);
    assert(Q.operation == FX_S_PLATFORM);
}
static void step_any(void) {
    uint32_t seq = Q.sequence;
    assert(fenestra_module_entry(&api.base) == 0);
    assert(Q.sequence == seq + 1u && Q.generation == api.generation);
}
static void expect(uint32_t op, uint64_t token, uint32_t sub) {
    assert(Q.arg[0] == op && Q.arg[1] == token && Q.arg[2] == sub);
}
static int is_poll(void) {
    return Q.arg[0] == FX_BIND_CALL && Q.arg[1] == MENU_TOKEN && Q.arg[2] == MENU_OP(EVENT);
}

static const uint16_t label_off[] = u"关闭";
static const uint16_t label_retry[] = u"关闭（重试）";
static const uint16_t label_read_fail[] = u"关闭（读取失败）";
static const uint16_t label_bad_fmt[] = u"关闭（格式不支持）";
static const uint16_t label_no_files[] = u"无WAV(放SND文件夹)";
static const uint16_t label_cut[] = u"（截断）";
static const uint16_t volume_labels[5][FX_Z63_MENU2_LIST_LABEL_UTF16] = {
    u"音量 1级", u"音量 2级", u"音量 3级", u"音量 4级", u"音量 5级"
};
static const uint16_t volume_failed_labels[5][FX_Z63_MENU2_LIST_LABEL_UTF16] = {
    u"音量 1级!", u"音量 2级!", u"音量 3级!", u"音量 4级!", u"音量 5级!"
};

static int u16_eq(const uint16_t *a, const uint16_t *b, uint32_t cap) {
    for (uint32_t i = 0u; i < cap; ++i) {
        if (a[i] != b[i]) return 0;
        if (!a[i]) return 1;
    }
    return 0;
}
static int ascii_label_eq(const uint16_t *label, const char *ascii) {
    uint32_t n = (uint32_t)strlen(ascii);
    if (n > 21u) n = 21u;
    for (uint32_t i = 0u; i < n; ++i)
        if (label[i] != (uint8_t)ascii[i]) return 0;
    return label[n] == 0u;
}
static int ascii_has_cut(const uint16_t *a, const char *base) {
    uint32_t n = (uint32_t)strlen(base);
    if (n > 17u) n = 17u;
    for (uint32_t i = 0u; i < n; ++i)
        if (a[i] != (uint8_t)base[i]) return 0;
    return u16_eq(a + n, label_cut, 8u);
}

static uint32_t name_hash_key(const char *name) {
    uint32_t h = 2166136261u;
    for (; *name; ++name) {
        uint8_t c = (uint8_t)*name;
        if (c >= 'A' && c <= 'Z') c = (uint8_t)(c + ('a' - 'A'));
        h ^= c;
        h *= 16777619u;
    }
    if (h <= 60u) h |= UINT32_C(0x80000000);
    return h;
}

/* Synthetic virtual card directory & files. */
enum { MAX_MOCK_ENTRIES = 80, WAV_FILE_CAP = FX_Z502_WAV_MAX_PCM_BYTES + 128 };
typedef struct {
    int dir_idx; /* 0 = SND, 1 = SHUTTER_SOUND */
    uint16_t name[256];
    uint32_t attributes;
    uint64_t size_hint;
    char open_path[64];
    uint8_t data[1024]; /* small WAVs inline; large WAVs use shared large_buf */
    uint32_t len;
    int use_large;
} MockFile;

static MockFile mock_files[MAX_MOCK_ENTRIES];
static uint32_t mock_file_count;
static uint8_t large_buf[WAV_FILE_CAP];
static uint32_t large_len;
static int dir_missing[2];
static int open_dir_idx = -1;
static uint32_t open_dir_cursor;
static int open_wav_idx = -1;
static uint32_t open_wav_pos;
static uint32_t dir_opens, dir_closes, wav_opens, wav_closes;
static uint32_t wav_fail_open, wav_fail_read;

static void add_mock_raw(int dir_idx, const uint16_t *u16name, uint32_t attr, uint64_t sz) {
    assert(mock_file_count < MAX_MOCK_ENTRIES);
    MockFile *f = &mock_files[mock_file_count++];
    memset(f, 0, sizeof(*f));
    f->dir_idx = dir_idx;
    f->attributes = attr;
    f->size_hint = sz;
    uint32_t i = 0u;
    while (i < 255u && u16name[i]) { f->name[i] = u16name[i]; ++i; }
}

static MockFile *add_mock_wav(int dir_idx, const char *name, const uint8_t *data, uint32_t len) {
    assert(mock_file_count < MAX_MOCK_ENTRIES);
    MockFile *f = &mock_files[mock_file_count++];
    memset(f, 0, sizeof(*f));
    f->dir_idx = dir_idx;
    f->attributes = 0x20u;
    f->size_hint = len ? len : 64u;
    for (uint32_t i = 0u; name[i] && i < 255u; ++i) f->name[i] = (uint8_t)name[i];
    const char *prefix = dir_idx ? "SHUTTER_SOUND/" : "SND/";
    uint32_t pos = 0u;
    for (uint32_t i = 0u; prefix[i]; ++i) f->open_path[pos++] = prefix[i];
    for (uint32_t i = 0u; name[i] && pos + 1u < sizeof(f->open_path); ++i) f->open_path[pos++] = name[i];
    if (data && len) {
        if (len <= sizeof(f->data)) {
            memcpy(f->data, data, len);
            f->len = len;
        } else {
            assert(len <= sizeof(large_buf));
            memcpy(large_buf, data, len);
            large_len = len;
            f->len = len;
            f->use_large = 1;
        }
    }
    return f;
}

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }

static uint32_t make_wav(uint8_t *out, uint32_t rate, uint32_t ch, const int16_t *s, uint32_t frames) {
    const uint32_t data = frames * ch * 2u;
    memcpy(out, "RIFF", 4); put32(out + 4, 36u + data); memcpy(out + 8, "WAVE", 4);
    memcpy(out + 12, "fmt ", 4); put32(out + 16, 16u);
    put16(out + 20, 1u); put16(out + 22, ch); put32(out + 24, rate);
    put32(out + 28, rate * ch * 2u); put16(out + 32, ch * 2u); put16(out + 34, 16u);
    memcpy(out + 36, "data", 4); put32(out + 40, data);
    for (uint32_t i = 0u; i < frames * ch; ++i) put16(out + 44u + i * 2u, (uint16_t)s[i]);
    return 44u + data;
}

static uint32_t make_wav_8bit(uint8_t *out, uint32_t rate, uint32_t ch, const uint8_t *s, uint32_t frames) {
    const uint32_t data = frames * ch;
    memcpy(out, "RIFF", 4); put32(out + 4, 36u + data); memcpy(out + 8, "WAVE", 4);
    memcpy(out + 12, "fmt ", 4); put32(out + 16, 16u);
    put16(out + 20, 1u); put16(out + 22, ch); put32(out + 24, rate);
    put32(out + 28, rate * ch); put16(out + 32, ch); put16(out + 34, 8u);
    memcpy(out + 36, "data", 4); put32(out + 40, data);
    memcpy(out + 44, s, data);
    return 44u + data;
}

static uint32_t make_wav_24bit(uint8_t *out, uint32_t rate, uint32_t ch, const int32_t *s,
                               uint32_t frames, int extensible) {
    const uint32_t data = frames * ch * 3u;
    const uint32_t fmt_sz = extensible ? 40u : 16u;
    memcpy(out, "RIFF", 4); put32(out + 4, 20u + fmt_sz + 8u + data); memcpy(out + 8, "WAVE", 4);
    memcpy(out + 12, "fmt ", 4); put32(out + 16, fmt_sz);
    put16(out + 20, extensible ? 0xfffeu : 1u); put16(out + 22, ch); put32(out + 24, rate);
    put32(out + 28, rate * ch * 3u); put16(out + 32, ch * 3u); put16(out + 34, 24u);
    if (extensible) {
        static const uint8_t tail[14] = {0,0,0,0,0x10,0,0x80,0,0,0xaa,0,0x38,0x9b,0x71};
        put16(out + 36, 22u); put16(out + 38, 24u); put32(out + 40, ch == 2u ? 3u : 4u);
        put16(out + 44, 1u); memcpy(out + 46, tail, 14);
    }
    const uint32_t doff = 20u + fmt_sz;
    memcpy(out + doff, "data", 4); put32(out + doff + 4, data);
    for (uint32_t i = 0u; i < frames * ch; ++i) {
        uint32_t v = (uint32_t)s[i];
        out[doff + 8u + i * 3u + 0u] = (uint8_t)(v & 0xffu);
        out[doff + 8u + i * 3u + 1u] = (uint8_t)((v >> 8) & 0xffu);
        out[doff + 8u + i * 3u + 2u] = (uint8_t)((v >> 16) & 0xffu);
    }
    return doff + 8u + data;
}

static uint32_t make_wav_f32(uint8_t *out, uint32_t rate, uint32_t ch, const uint32_t *bits,
                             uint32_t frames, int extensible) {
    const uint32_t data = frames * ch * 4u;
    const uint32_t fmt_sz = extensible ? 40u : 16u;
    memcpy(out, "RIFF", 4); put32(out + 4, 20u + fmt_sz + 8u + data); memcpy(out + 8, "WAVE", 4);
    memcpy(out + 12, "fmt ", 4); put32(out + 16, fmt_sz);
    put16(out + 20, extensible ? 0xfffeu : 3u); put16(out + 22, ch); put32(out + 24, rate);
    put32(out + 28, rate * ch * 4u); put16(out + 32, ch * 4u); put16(out + 34, 32u);
    if (extensible) {
        static const uint8_t tail[14] = {0,0,0,0,0x10,0,0x80,0,0,0xaa,0,0x38,0x9b,0x71};
        put16(out + 36, 22u); put16(out + 38, 32u); put32(out + 40, ch == 2u ? 3u : 4u);
        put16(out + 44, 3u); memcpy(out + 46, tail, 14);
    }
    const uint32_t doff = 20u + fmt_sz;
    memcpy(out + doff, "data", 4); put32(out + doff + 4, data);
    for (uint32_t i = 0u; i < frames * ch; ++i) put32(out + doff + 8u + i * 4u, bits[i]);
    return doff + 8u + data;
}

/* Captured MENU2 list state across chunks. */
static uint16_t menu_labels[FX_Z63_MENU2_LIST_MAX][FX_Z63_MENU2_LIST_LABEL_UTF16];
static uint32_t menu_total, menu_selected = 99u, list_chunks;
static uint32_t publishes, accepted, clears, service_closes, queries, previews;
static uint32_t service_volume = FX_Z502_WAV_VOLUME_DEFAULT, volume_sets, volume_gets, volume_get_wrong;
static uint32_t service_silent_sound, silent_sets, silent_gets, silent_updates, silent_get_wrong;
static uint32_t last_silent_val = 99u, last_silent_failed;
static uint32_t srv_open_rc = FX_OK, srv_publish_rc = FX_OK, srv_query_rc = FX_OK;
/* The Fenestra master switch ended the service: every call on the open handle gets this result
 * until the handle is closed. srv_dead_next: the same for that many handles opened later. */
static uint32_t srv_dead, srv_dead_next;
static uint32_t srv_preview_rc = FX_OK, srv_volume_rc = FX_OK, srv_silent_rc = FX_OK;
static uint32_t busy_bind, busy_publish, busy_query, busy_preview, busy_volume;
static uint32_t q_configured = 1u, q_allowed = 1u, q_selected = 1u, q_active = 1u;
static uint32_t q_reason = WAVS_READY, q_play = WAVS_AT_ONCE, q_bytes = (uint32_t)sizeof(WavsStatus);
static uint8_t got_pcm[FX_Z502_WAV_MAX_PCM_BYTES + 8];
static uint32_t got_pcm_bytes, stream_bytes;
static FxZ63WavPublish got_pub;

/* Synthetic SHUTTR.CFG state. */
static uint8_t cfg_data[Z502_CFG_BYTES];
static uint32_t cfg_len, cfg_writes, cfg_opens, cfg_closes;
static int cfg_no_bind, cfg_open;
static uint32_t cfg_fail_open, cfg_fail_write, cfg_fail_close, cfg_short_write, cfg_read_close_fail;

static void serve_card_files(void) {
    assert(Q.arg[0] == FX_BIND_CALL && Q.arg[1] == CFG_TOKEN);
    const uint64_t op = Q.arg[2];
    if (op == FX_FILE_DIRECTORY_OPEN) {
        assert(!Q.arg[3] && Q.bytes > 0u && Q.bytes <= FX_FILE_PATH_BYTES);
        char dname[64] = {0};
        memcpy(dname, Q.data, Q.bytes < sizeof(dname) ? Q.bytes : sizeof(dname) - 1u);
        int idx = !strcmp(dname, "SND") ? 0 : !strcmp(dname, "SHUTTER_SOUND") ? 1 : -1;
        assert(idx >= 0);
        ++dir_opens;
        if (dir_missing[idx]) {
            response(FX_EMPTY, 0, 0, 0);
        } else {
            open_dir_idx = idx;
            open_dir_cursor = 0u;
            response(FX_OK, DIR_FD, 0, 0);
        }
        step();
        return;
    }
    if (op == FX_FILE_DIRECTORY_NEXT) {
        assert(Q.arg[3] == DIR_FD && !Q.bytes && open_dir_idx >= 0);
        while (open_dir_cursor < mock_file_count &&
               mock_files[open_dir_cursor].dir_idx != open_dir_idx)
            ++open_dir_cursor;
        if (open_dir_cursor >= mock_file_count) {
            response(FX_EMPTY, 0, 0, 0);
        } else {
            const MockFile *f = &mock_files[open_dir_cursor++];
            FxFileDirectoryEntry de;
            memset(&de, 0, sizeof(de));
            de.bytes = f->size_hint;
            de.attributes = f->attributes;
            memcpy(de.name, f->name, sizeof(de.name));
            response(FX_OK, 0, &de, sizeof(de));
        }
        step();
        return;
    }
    if (op == FX_FILE_DIRECTORY_CLOSE) {
        assert(Q.arg[3] == DIR_FD && !Q.bytes && open_dir_idx >= 0);
        open_dir_idx = -1;
        ++dir_closes;
        response(FX_OK, 0, 0, 0);
        step();
        return;
    }
    FxFileRequest req;
    if (op == FX_FILE_OPEN) {
        assert(Q.bytes == sizeof(req));
        memcpy(&req, Q.data, sizeof(req));
        if (!strcmp(req.name, "SHUTTR.CFG")) {
            assert(req.mode == FX_FILE_READ_ONLY || req.mode == FX_FILE_WRITE_TRUNCATE);
            ++cfg_opens;
            if (req.mode == FX_FILE_READ_ONLY) {
                if (!cfg_len) response(FX_EMPTY, 0, 0, 0);
                else { cfg_open = 1; response(FX_OK, CFG_FD, 0, 0); }
            } else if (cfg_fail_open) {
                --cfg_fail_open;
                response(FX_IO, 0, 0, 0);
            } else {
                cfg_len = 0u;
                cfg_open = 1;
                response(FX_OK, CFG_FD, 0, 0);
            }
            step();
            return;
        }
        assert(req.mode == FX_FILE_READ_ONLY);
        ++wav_opens;
        if (wav_fail_open) {
            --wav_fail_open;
            response(FX_EMPTY, 0, 0, 0);
            step();
            return;
        }
        int found = -1;
        for (uint32_t i = 0u; i < mock_file_count; ++i)
            if (mock_files[i].open_path[0] && !strcmp(mock_files[i].open_path, req.name)) {
                found = (int)i;
                break;
            }
        if (found < 0 || !mock_files[found].len) {
            response(FX_EMPTY, 0, 0, 0);
        } else {
            open_wav_idx = found;
            open_wav_pos = 0u;
            response(FX_OK, WAV_FD, 0, 0);
        }
        step();
        return;
    }
    if (op == FX_FILE_READ) {
        assert(Q.bytes == sizeof(req));
        memcpy(&req, Q.data, sizeof(req));
        assert(req.bytes > 0u && req.bytes <= FX_SERVICE_BYTES - sizeof(req));
        if (req.handle == CFG_FD) {
            assert(cfg_open && req.bytes == Z502_CFG_BYTES);
            uint32_t n = cfg_len < Z502_CFG_BYTES ? cfg_len : Z502_CFG_BYTES;
            response(FX_OK, n, cfg_data, n);
            step();
            return;
        }
        assert(req.handle == WAV_FD && open_wav_idx >= 0);
        if (wav_fail_read) {
            --wav_fail_read;
            response(FX_IO, 0, 0, 0);
            step();
            return;
        }
        const MockFile *f = &mock_files[open_wav_idx];
        const uint8_t *src = f->use_large ? large_buf : f->data;
        uint32_t left = open_wav_pos < f->len ? f->len - open_wav_pos : 0u;
        uint32_t n = req.bytes < left ? req.bytes : left;
        response(FX_OK, n, n ? src + open_wav_pos : 0, n);
        open_wav_pos += n;
        step();
        return;
    }
    if (op == FX_FILE_WRITE) {
        assert(cfg_open && Q.bytes == sizeof(Z502CfgWrite));
        Z502CfgWrite w;
        memcpy(&w, Q.data, sizeof(w));
        assert(w.req.handle == CFG_FD && w.req.bytes == Z502_CFG_BYTES);
        if (cfg_fail_write) {
            --cfg_fail_write;
            response(FX_IO, 0, 0, 0);
        } else if (cfg_short_write) {
            --cfg_short_write;
            memcpy(cfg_data, w.record, Z502_CFG_BYTES - 1u);
            cfg_len = Z502_CFG_BYTES - 1u;
            response(FX_OK, Z502_CFG_BYTES - 1u, 0, 0);
        } else {
            memcpy(cfg_data, w.record, Z502_CFG_BYTES);
            cfg_len = Z502_CFG_BYTES;
            ++cfg_writes;
            response(FX_OK, Z502_CFG_BYTES, 0, 0);
        }
        step();
        return;
    }
    if (op == FX_FILE_CLOSE) {
        assert(Q.bytes == sizeof(req));
        memcpy(&req, Q.data, sizeof(req));
        if (req.handle == CFG_FD) {
            assert(cfg_open);
            cfg_open = 0;
            ++cfg_closes;
            response(cfg_read_close_fail || cfg_fail_close ? FX_IO : FX_OK, 0, 0, 0);
            if (cfg_fail_close) --cfg_fail_close;
            cfg_read_close_fail = 0u;
            step();
            return;
        }
        assert(req.handle == WAV_FD && open_wav_idx >= 0);
        open_wav_idx = -1;
        ++wav_closes;
        response(FX_OK, 0, 0, 0);
        step();
        return;
    }
    assert(0);
}

static void serve_until_poll(const char *service) {
    for (uint32_t guard = 0u; guard < 2000u && !is_poll(); ++guard) {
        if (Q.arg[0] == FX_BIND_OPEN) {
            if (!strcmp((const char *)Q.data, Z502_CFG_BINDING)) {
                response(cfg_no_bind ? FX_EMPTY : FX_OK, cfg_no_bind ? 0u : CFG_TOKEN, 0, 0);
            } else if (!strcmp((const char *)Q.data, service)) {
                assert(!srv_dead); /* Core would return the same dead handle */
                if (srv_open_rc == FX_OK && srv_dead_next) { --srv_dead_next; srv_dead = FX_STALE; }
                if (busy_bind) { --busy_bind; response(FX_BUSY, 0, 0, 0); }
                else response(srv_open_rc, srv_open_rc == FX_OK ? SERVICE_TOKEN : 0u, 0, 0);
            } else assert(0);
            step();
        } else if (Q.arg[0] == FX_BIND_CALL && Q.arg[1] == CFG_TOKEN) {
            serve_card_files();
        } else if (Q.arg[0] == FX_BIND_CALL && Q.arg[1] == MENU_TOKEN && Q.arg[2] == MENU_OP(LIST_SET)) {
            FxZ63Menu2ListChunk c;
            assert(Q.bytes == sizeof(c));
            memcpy(&c, Q.data, sizeof(c));
            assert(c.handle == ROW && c.total <= FX_Z63_MENU2_LIST_MAX &&
                   c.count <= FX_Z63_MENU2_LIST_CHUNK && c.offset + c.count <= c.total);
            for (uint32_t j = 0u; j < c.count; ++j)
                memcpy(menu_labels[c.offset + j], c.labels[j], sizeof(c.labels[j]));
            menu_total = c.total;
            menu_selected = c.selected;
            ++list_chunks;
            response(FX_OK, 0, 0, 0);
            step();
        } else if (Q.arg[0] == FX_BIND_CALL && Q.arg[1] == MENU_TOKEN && Q.arg[2] == MENU_OP(UPDATE)) {
            FxZ63Menu2Update u;
            assert(Q.bytes == sizeof(u));
            memcpy(&u, Q.data, sizeof(u));
            assert(u.handle == SILENT_ROW);
            last_silent_val = u.value;
            last_silent_failed = u16_eq(u.options[0], u"关（重试）", FX_Z63_MENU2_OPTION_UTF16) ? 1u : 0u;
            ++silent_updates;
            response(FX_OK, 0, 0, 0);
            step();
        } else if (Q.arg[0] == FX_BIND_CALL && Q.arg[1] == SERVICE_TOKEN && srv_dead) {
            response(srv_dead, 0, 0, 0);
            step();
        } else if (Q.arg[0] == FX_BIND_CALL && Q.arg[1] == SERVICE_TOKEN) {
            if (Q.arg[2] == FX_Z63_WAV_OP_STREAM_BEGIN) {
                FxZ63WavStreamBegin beg;
                assert(Q.bytes == sizeof(beg));
                memcpy(&beg, Q.data, sizeof(beg));
                assert(beg.preset == 1u && beg.sample_rate_hz == 48000u && beg.channels == 2u &&
                       beg.bytes_per_frame == 4u && beg.reserved == 0u);
                stream_bytes = 0u;
                memset(&got_pub, 0, sizeof(got_pub));
                got_pub.preset = beg.preset;
                got_pub.sample_rate_hz = beg.sample_rate_hz;
                got_pub.channels = beg.channels;
                got_pub.bytes_per_frame = beg.bytes_per_frame;
                got_pub.reserved = beg.play_mode;
                response(FX_OK, 0, 0, 0);
            } else if (Q.arg[2] == FX_Z63_WAV_OP_STREAM_CHUNK) {
                assert(Q.bytes >= 4u && (Q.bytes & 3u) == 0u && stream_bytes + Q.bytes <= FX_Z502_WAV_MAX_PCM_BYTES);
                memcpy(got_pcm + stream_bytes, Q.data, Q.bytes);
                stream_bytes += Q.bytes;
                response(FX_OK, 0, 0, 0);
            } else if (Q.arg[2] == FX_Z63_WAV_OP_STREAM_COMMIT) {
                ++publishes;
                if (busy_publish) { --busy_publish; response(FX_BUSY, 0, 0, 0); }
                else {
                    assert(Q.bytes == 0u);
                    if (srv_publish_rc == FX_OK) {
                        uint32_t aligned = stream_bytes & ~7u;
                        assert(aligned >= 8u && aligned <= FX_Z502_WAV_MAX_PCM_BYTES);
                        got_pcm_bytes = aligned;
                        got_pub.pcm_bytes = aligned;
                        got_pub.frame_count = aligned / 4u;
                        ++accepted;
                    }
                    response(srv_publish_rc, 0, 0, 0);
                }
            } else if (Q.arg[2] == FX_Z63_WAV_OP_PUBLISH) {
                ++publishes;
                if (busy_publish) { --busy_publish; response(FX_BUSY, 0, 0, 0); }
                else {
                    assert(Q.bytes == sizeof(got_pub));
                    memcpy(&got_pub, Q.data, sizeof(got_pub));
                    if (srv_publish_rc == FX_OK) {
                        assert(got_pub.pcm_bytes <= FX_Z502_WAV_MAX_PCM_BYTES);
                        memcpy(got_pcm, (const void *)(uintptr_t)got_pub.module_address, got_pub.pcm_bytes);
                        got_pcm_bytes = got_pub.pcm_bytes;
                        ++accepted;
                    }
                    response(srv_publish_rc, 0, 0, 0);
                }
            } else if (Q.arg[2] == FX_Z63_WAV_OP_QUERY) {
                ++queries;
                if (busy_query) { --busy_query; response(FX_BUSY, 0, 0, 0); }
                else if (srv_query_rc != FX_OK) response(srv_query_rc, 0, 0, 0);
                else {
                    WavsStatus st = {.v1 = {q_configured, q_allowed, q_selected, q_active},
                                     .reason = q_reason, .play = q_play};
                    response(FX_OK, 0, &st, q_bytes);
                }
            } else if (Q.arg[2] == FX_Z63_WAV_OP_PREVIEW) {
                ++previews;
                if (busy_preview) { --busy_preview; response(FX_BUSY, 0, 0, 0); }
                else response(srv_preview_rc, 0, 0, 0);
            } else if (Q.arg[2] == FX_Z63_WAV_OP_CLEAR) {
                ++clears;
                response(FX_OK, 0, 0, 0);
            } else if (Q.arg[2] == FX_Z63_WAV_OP_VOLUME_SET) {
                FxZ63WavVolume v;
                assert(Q.bytes == sizeof(v));
                memcpy(&v, Q.data, sizeof(v));
                ++volume_sets;
                if (busy_volume) { --busy_volume; response(FX_BUSY, 0, 0, 0); }
                else if (srv_volume_rc != FX_OK) response(srv_volume_rc, 0, 0, 0);
                else { service_volume = v.level; response(FX_OK, 0, &v, sizeof(v)); }
            } else if (Q.arg[2] == FX_Z63_WAV_OP_VOLUME_GET) {
                ++volume_gets;
                FxZ63WavVolume v = {service_volume, 0u};
                if (volume_get_wrong) { --volume_get_wrong; v.level = service_volume == 1u ? 2u : 1u; }
                response(FX_OK, 0, &v, sizeof(v));
            } else if (Q.arg[2] == FX_Z63_WAV_OP_SILENT_SOUND_SET) {
                FxZ502WavSilentSound c;
                assert(Q.bytes == sizeof(c));
                memcpy(&c, Q.data, sizeof(c));
                ++silent_sets;
                if (srv_silent_rc != FX_OK) response(srv_silent_rc, 0, 0, 0);
                else { service_silent_sound = c.enabled; response(FX_OK, 0, &c, sizeof(c)); }
            } else if (Q.arg[2] == FX_Z63_WAV_OP_SILENT_SOUND_GET) {
                ++silent_gets;
                FxZ502WavSilentSound c = {service_silent_sound, 0u};
                if (silent_get_wrong) { --silent_get_wrong; c.enabled ^= 1u; }
                response(FX_OK, 0, &c, sizeof(c));
            } else assert(0);
            step();
        } else if (Q.arg[0] == FX_BIND_CLOSE && Q.arg[1] == SERVICE_TOKEN) {
            ++service_closes;
            srv_dead = 0u;
            response(FX_OK, 0, 0, 0);
            step();
        } else assert(0);
    }
    assert(is_poll());
}

static void boot(const char *service) {
    api = (FxServiceModule){.base = {.bytes = sizeof(api), .abi = FX_ABI}, .service_abi = FX_SERVICE_ABI,
                            .owner = 9, .generation = 3, .exchange = &ex};
    step();
    expect(FX_BIND_OPEN, FX_Z63_MENU_VERSION, 0);
    assert(!strcmp((const char *)Q.data, FX_Z63_MENU_BINDING));
    response(FX_OK, MENU_TOKEN, 0, 0); step();
    expect(FX_BIND_CALL, MENU_TOKEN, MENU_OP(REGISTER));
    response(FX_OK, ROW, 0, 0); step();
    expect(FX_BIND_CALL, MENU_TOKEN, MENU_OP(REGISTER));
    response(FX_OK, SILENT_ROW, 0, 0); step();
    serve_until_poll(service);
}

static void pick_choice(const char *service, uint32_t value) {
    assert(is_poll());
    FxZ63MenuHandle h;
    memcpy(&h, Q.data, sizeof(h));
    if (h.handle == SILENT_ROW) {
        response(FX_EMPTY, 0, 0, 0);
        step();
        assert(is_poll());
    }
    FxZ63Menu2Event ev = {ROW, 1u, value, 0u};
    response(FX_OK, 0, &ev, sizeof(ev));
    step();
    serve_until_poll(service);
}

static void pick_silent(const char *service, uint32_t value) {
    assert(is_poll());
    /* Advance PH_POLL (FX_EMPTY) -> PH_POLL_SILENT, then deliver event. */
    response(FX_EMPTY, 0, 0, 0); step();
    if (!is_poll()) serve_until_poll(service); /* drain any pending cfg write first */
    FxZ63MenuHandle h;
    memcpy(&h, Q.data, sizeof(h));
    if (h.handle == ROW) {
        response(FX_EMPTY, 0, 0, 0); step();
    }
    memcpy(&h, Q.data, sizeof(h));
    assert(h.handle == SILENT_ROW);
    FxZ63Menu2Event ev = {SILENT_ROW, 1u, value, 0u};
    response(FX_OK, 0, &ev, sizeof(ev));
    step();
    serve_until_poll(service);
}

static void flush_cfg(const char *service) {
    for (int i = 0; i < 4; ++i) {
        assert(is_poll());
        response(FX_EMPTY, 0, 0, 0);
        step();
        if (!is_poll()) serve_until_poll(service);
    }
}

/* Master switch off: the Port drops the sound and the silent mode sound. */
static void lose_service(uint32_t rc) {
    srv_dead = rc;
    service_silent_sound = 0u;
    got_pcm_bytes = 0u;
}

static void expect_saved(uint32_t key, uint32_t volume, uint32_t silent) {
    uint32_t v[3] = {0};
    assert(z502_cfg_decode(cfg_data, cfg_len, "SHUTTR.CFG", v));
    assert(v[0] == key && v[1] == volume && v[2] == silent);
}

static int16_t pcm_l(uint32_t frame) {
    return (int16_t)(uint16_t)((uint32_t)got_pcm[frame * 4u] | ((uint32_t)got_pcm[frame * 4u + 1u] << 8u));
}

int main(int argc, char **argv) {
    assert(argc == 3);
    const char *test = argv[1], *service = argv[2];
    const int16_t tone[4] = {1000, -1000, 2000, -2000};
    uint8_t base_wav[128];
    const uint32_t base_len = make_wav(base_wav, 48000u, 1u, tone, 4u);

    if (!strcmp(test, "bad_api")) {
        api = (FxServiceModule){.base = {.bytes = sizeof(api), .abi = FX_ABI}, .service_abi = FX_SERVICE_ABI,
                                .owner = 9, .generation = 3, .exchange = &ex};
        assert(fenestra_module_entry(0) == 1);
        api.base.abi = 99u; assert(fenestra_module_entry(&api.base) == 1);
        api.base.abi = FX_ABI; api.service_abi = 99u; assert(fenestra_module_entry(&api.base) == 2);
        return 0;
    }

    if (!strcmp(test, "folder_scan")) {
        /* Mix valid, dotfiles, subdirs, non-wav, duplicates, Chinese, and space filenames. */
        add_mock_raw(0, u".", 0x10u, 0);
        add_mock_raw(0, u"..", 0x10u, 0);
        add_mock_raw(0, u"._Z9.wav", 0x20u, 4096);
        add_mock_raw(0, u"SUBDIR.WAV", 0x10u, 0);
        add_mock_raw(0, u"readme.txt", 0x20u, 100);
        add_mock_raw(0, u"中文快门.wav", 0x20u, 100);
        add_mock_raw(0, u"CON.wav", 0x20u, 100);
        add_mock_wav(0, "Z9 Click.wav", base_wav, base_len);
        add_mock_wav(0, "alpha.WAV", base_wav, base_len);
        add_mock_wav(1, "ALPHA.wav", base_wav, base_len); /* duplicate of SND/alpha.WAV -> ignored */
        add_mock_wav(1, "leica_m11.wav", base_wav, base_len);
        boot(service);
        assert(menu_total == 5u && menu_selected == 0u);
        assert(u16_eq(menu_labels[0] + 2, label_off, 21));
        assert(ascii_label_eq(menu_labels[1] + 2, "alpha"));
        assert(ascii_label_eq(menu_labels[2] + 2, "leica_m11"));
        assert(ascii_label_eq(menu_labels[3] + 2, "Z9 Click"));
        assert(u16_eq(menu_labels[4] + 2, volume_labels[FX_Z502_WAV_VOLUME_DEFAULT - 1u], 21));
        /* Pick "Z9 Click" (index 3) and "leica_m11" from SHUTTER_SOUND/ (index 2). */
        pick_choice(service, 3u);
        assert(menu_selected == 3u && accepted == 1u && got_pub.frame_count == 4u);
        pick_choice(service, 2u);
        assert(menu_selected == 2u && accepted == 2u);
        return 0;
    }

    if (!strcmp(test, "empty_and_rescan")) {
        dir_missing[1] = 1;
        boot(service);
        assert(menu_total == 3u && menu_selected == 0u);
        assert(u16_eq(menu_labels[1] + 2, label_no_files, 21));
        assert(u16_eq(menu_labels[2] + 2, volume_labels[FX_Z502_WAV_VOLUME_DEFAULT - 1u], 21));
        /* Add a WAV and click the empty-folder hint -> triggers rescan! */
        add_mock_wav(0, "camera.wav", base_wav, base_len);
        pick_choice(service, 1u);
        assert(menu_total == 3u && menu_selected == 0u);
        assert(ascii_label_eq(menu_labels[1] + 2, "camera"));
        pick_choice(service, 1u);
        assert(menu_selected == 1u && accepted == 1u);
        return 0;
    }

    if (!strcmp(test, "paginated_many")) {
        dir_missing[1] = 1;
        for (uint32_t i = 0u; i < 25u; ++i) {
            char nm[16];
            nm[0] = 's'; nm[1] = (char)('0' + (i / 10u)); nm[2] = (char)('0' + (i % 10u));
            memcpy(nm + 3, ".wav", 5);
            add_mock_wav(0, nm, base_wav, base_len);
        }
        boot(service);
        assert(menu_total == 27u && list_chunks == 3u); /* 12 + 12 + 3 */
        assert(ascii_label_eq(menu_labels[1] + 2, "s00"));
        assert(ascii_label_eq(menu_labels[25] + 2, "s24"));
        assert(u16_eq(menu_labels[26] + 2, volume_labels[FX_Z502_WAV_VOLUME_DEFAULT - 1u], 21));
        pick_choice(service, 20u);
        assert(menu_selected == 20u && accepted == 1u);
        return 0;
    }

    if (!strcmp(test, "formats_pcm_float")) {
        uint8_t w8[128], w24[128], w24e[160], wf32[128], wf32e[160];
        const uint8_t s8[4] = {128u, 192u, 64u, 255u};
        const int32_t s24[4] = {0x00400000, -0x00400000, 0x00100000, -0x00100000};
        /* +0.5f, -0.5f, +1.5f (clamp), -1.5f (clamp) */
        const uint32_t sf32[4] = {0x3f000000u, 0xbf000000u, 0x3fc00000u, 0xbfc00000u};
        add_mock_wav(0, "f1_8bit.wav", w8, make_wav_8bit(w8, 48000u, 1u, s8, 4u));
        add_mock_wav(0, "f2_24bit.wav", w24, make_wav_24bit(w24, 48000u, 1u, s24, 4u, 0));
        add_mock_wav(0, "f3_24ext.wav", w24e, make_wav_24bit(w24e, 48000u, 1u, s24, 4u, 1));
        add_mock_wav(0, "f4_float.wav", wf32, make_wav_f32(wf32, 48000u, 1u, sf32, 4u, 0));
        add_mock_wav(0, "f5_fext.wav", wf32e, make_wav_f32(wf32e, 48000u, 1u, sf32, 4u, 1));
        boot(service);
        assert(menu_total == 7u);
        pick_choice(service, 1u); /* 8-bit */
        assert(menu_selected == 1u && pcm_l(0) == 0 && pcm_l(1) == 16384 && pcm_l(2) == -16384);
        pick_choice(service, 2u); /* 24-bit */
        assert(menu_selected == 2u && pcm_l(0) == 16384 && pcm_l(1) == -16384);
        pick_choice(service, 3u); /* 24-bit extensible */
        assert(menu_selected == 3u && pcm_l(0) == 16384 && pcm_l(2) == 4096);
        pick_choice(service, 4u); /* 32-bit float */
        assert(menu_selected == 4u && pcm_l(0) == 16384 && pcm_l(1) == -16384 &&
               pcm_l(2) == 32767 && pcm_l(3) == -32768);
        pick_choice(service, 5u); /* 32-bit float extensible */
        assert(menu_selected == 5u && pcm_l(0) == 16384 && pcm_l(3) == -32768);
        return 0;
    }

    if (!strcmp(test, "rates")) {
        uint8_t w1[128], w2[128], w3[128];
        const int16_t tone8[8] = {1000, -1000, 2000, -2000, 1000, -1000, 2000, -2000};
        add_mock_wav(0, "r1_24k.wav", w1, make_wav(w1, 24000u, 1u, tone, 4u));
        add_mock_wav(0, "r2_96k.wav", w2, make_wav(w2, 96000u, 1u, tone, 4u));
        add_mock_wav(0, "r3_192k.wav", w3, make_wav(w3, 192000u, 1u, tone8, 8u));
        boot(service);
        pick_choice(service, 1u);
        assert(menu_selected == 1u && got_pub.frame_count == 8u);
        pick_choice(service, 2u);
        assert(menu_selected == 2u && got_pub.frame_count == 2u);
        pick_choice(service, 3u);
        assert(menu_selected == 3u && got_pub.frame_count == 2u);
        return 0;
    }

    if (!strcmp(test, "truncated")) {
        static int16_t big[FX_Z502_WAV_MAX_PCM_BYTES / 4u + 32u];
        static uint8_t big_wav[WAV_FILE_CAP];
        for (uint32_t i = 0u; i < sizeof(big) / sizeof(big[0]); ++i) big[i] = 1234;
        uint32_t blen = make_wav(big_wav, 48000u, 1u, big, FX_Z502_WAV_MAX_PCM_BYTES / 4u + 16u);
        add_mock_wav(0, "long_sound.wav", big_wav, blen);
        boot(service);
        pick_choice(service, 1u);
        assert(menu_selected == 1u && got_pub.pcm_bytes == FX_Z502_WAV_MAX_PCM_BYTES);
        assert(ascii_has_cut(menu_labels[1] + 2, "long_sound"));
        return 0;
    }

    /* Default fixture for remaining lifecycle, error, volume, silent, and cfg tests. */
    add_mock_wav(0, "a_canon.wav", base_wav, base_len);
    add_mock_wav(0, "b_leica.wav", base_wav, base_len);
    add_mock_wav(0, "c_nikon.wav", base_wav, base_len);

    if (!strcmp(test, "cycle")) {
        boot(service);
        assert(menu_total == 5u && menu_selected == 0u);
        pick_choice(service, 2u);
        assert(menu_selected == 2u && accepted == 1u && previews == 1u);
        pick_choice(service, 0u);
        assert(menu_selected == 0u && clears == 1u && service_closes == 1u);
        return 0;
    }

    if (!strcmp(test, "bad_wav")) {
        const uint8_t garbage[32] = "NOT A RIFF WAVE FILE AT ALL!!!!";
        add_mock_wav(0, "d_broken.wav", garbage, sizeof(garbage));
        boot(service);
        /* Corrupt format -> 关闭（格式不支持） */
        pick_choice(service, 4u);
        assert(menu_selected == 0u && u16_eq(menu_labels[0] + 2, label_bad_fmt, 21));
        /* File open failure -> 关闭（读取失败） */
        wav_fail_open = 1u;
        pick_choice(service, 1u);
        assert(menu_selected == 0u && u16_eq(menu_labels[0] + 2, label_read_fail, 21));
        /* File read IO failure -> 关闭（读取失败） */
        wav_fail_read = 1u;
        pick_choice(service, 1u);
        assert(menu_selected == 0u && u16_eq(menu_labels[0] + 2, label_read_fail, 21));
        return 0;
    }

    if (!strcmp(test, "busy")) {
        busy_bind = 2u; busy_publish = 2u; busy_query = 2u; busy_preview = 2u; busy_volume = 2u;
        boot(service);
        pick_choice(service, 1u);
        assert(menu_selected == 1u && accepted == 1u);
        return 0;
    }

    if (!strcmp(test, "unavailable")) {
        srv_open_rc = FX_EMPTY;
        boot(service);
        pick_choice(service, 1u);
        assert(menu_selected == 0u && u16_eq(menu_labels[0] + 2, label_retry, 21));
        return 0;
    }

    if (!strcmp(test, "publish_refused")) {
        srv_publish_rc = FX_STATE;
        boot(service);
        pick_choice(service, 1u);
        assert(menu_selected == 0u && clears == 1u && service_closes == 1u);
        assert(u16_eq(menu_labels[0] + 2, label_retry, 21));
        return 0;
    }

    if (!strcmp(test, "query_mismatch") || !strcmp(test, "query_refused")) {
        if (!strcmp(test, "query_mismatch")) q_active = 0u;
        else srv_query_rc = FX_IO;
        boot(service);
        pick_choice(service, 1u);
        assert(menu_selected == 0u && clears == 1u && u16_eq(menu_labels[0] + 2, label_retry, 21));
        return 0;
    }

    if (!strcmp(test, "preview_refused")) {
        srv_preview_rc = FX_IO;
        boot(service);
        pick_choice(service, 1u);
        assert(menu_selected == 1u && accepted == 1u);
        return 0;
    }

    if (!strcmp(test, "volume")) {
        boot(service);
        /* Cycle volume while Off (item 4). */
        const uint32_t next_vol = FX_Z502_WAV_VOLUME_DEFAULT >= 5u ? 1u : FX_Z502_WAV_VOLUME_DEFAULT + 1u;
        const uint32_t next2_vol = next_vol >= 5u ? 1u : next_vol + 1u;
        pick_choice(service, 4u);
        assert(u16_eq(menu_labels[4] + 2, volume_labels[next_vol - 1u], 21));
        /* Activate sound 1, then cycle volume again, then test GET mismatch rollback. */
        pick_choice(service, 1u);
        assert(service_volume == next_vol);
        pick_choice(service, 4u);
        assert(service_volume == next2_vol && u16_eq(menu_labels[4] + 2, volume_labels[next2_vol - 1u], 21));
        volume_get_wrong = 1u;
        pick_choice(service, 4u);
        assert(service_volume == next2_vol && u16_eq(menu_labels[4] + 2, volume_failed_labels[next2_vol - 1u], 21));
        return 0;
    }

    if (!strcmp(test, "silent_sound")) {
        boot(service);
        pick_silent(service, 1u);
        assert(service_silent_sound == 1u && last_silent_val == 1u && !last_silent_failed && previews == 1u);
        pick_silent(service, 0u);
        assert(service_silent_sound == 0u && last_silent_val == 0u && service_closes == 1u);
        return 0;
    }

    if (!strcmp(test, "cfg_persist")) {
        boot(service);
        pick_choice(service, 2u); /* b_leica.wav */
        flush_cfg(service);
        uint32_t v[3] = {0};
        assert(cfg_writes >= 1u && z502_cfg_decode(cfg_data, cfg_len, "SHUTTR.CFG", v));
        assert(v[0] == name_hash_key("b_leica.wav") && v[1] == FX_Z502_WAV_VOLUME_DEFAULT && v[2] == 0u);
        return 0;
    }

    if (!strcmp(test, "restore_by_name_hash")) {
        /* Saved hash for "c_nikon.wav", now prepend "00_new.wav" so slot index shifts 3 -> 4! */
        add_mock_wav(0, "00_new.wav", base_wav, base_len);
        z502_cfg_encode(cfg_data, "SHUTTR.CFG", name_hash_key("c_nikon.wav"), 4u, 0u);
        cfg_len = Z502_CFG_BYTES;
        boot(service);
        assert(menu_selected == 4u && accepted == 1u && service_volume == 4u && previews == 0u);
        assert(ascii_label_eq(menu_labels[4] + 2, "c_nikon"));
        return 0;
    }

    if (!strcmp(test, "restore_legacy_slot")) {
        /* Legacy SHUTTR.CFG storing 1-based slot index 2 -> resolves to sorted item 2. */
        z502_cfg_encode(cfg_data, "SHUTTR.CFG", 2u, 2u, 0u);
        cfg_len = Z502_CFG_BYTES;
        boot(service);
        assert(menu_selected == 2u && accepted == 1u && service_volume == 2u && previews == 0u);
        return 0;
    }

    if (!strcmp(test, "restore_with_silent")) {
        z502_cfg_encode(cfg_data, "SHUTTR.CFG", name_hash_key("a_canon.wav"), 5u, 1u);
        cfg_len = Z502_CFG_BYTES;
        boot(service);
        assert(menu_selected == 1u && accepted == 1u && service_volume == 5u && service_silent_sound == 1u && previews == 0u);
        return 0;
    }

    if (!strcmp(test, "restore_silent_only")) {
        z502_cfg_encode(cfg_data, "SHUTTR.CFG", 0u, 2u, 1u);
        cfg_len = Z502_CFG_BYTES;
        boot(service);
        assert(menu_selected == 0u && accepted == 0u && service_silent_sound == 1u && previews == 0u && service_closes == 0u);
        return 0;
    }

    if (!strcmp(test, "restore_failure_keeps")) {
        z502_cfg_encode(cfg_data, "SHUTTR.CFG", name_hash_key("b_leica.wav"), 3u, 0u);
        cfg_len = Z502_CFG_BYTES;
        srv_publish_rc = FX_STATE;
        boot(service);
        flush_cfg(service);
        assert(menu_selected == 0u && cfg_writes == 0u);
        return 0;
    }

    if (!strcmp(test, "cfg_no_bind")) {
        cfg_no_bind = 1;
        boot(service);
        assert(menu_total == 3u && menu_selected == 0u);
        return 0;
    }

    if (!strcmp(test, "cfg_corrupt") || !strcmp(test, "cfg_short") || !strcmp(test, "cfg_bad_value")) {
        if (!strcmp(test, "cfg_corrupt")) {
            z502_cfg_encode(cfg_data, "SHUTTR.CFG", name_hash_key("a_canon.wav"), 3u, 0u);
            cfg_data[0] ^= 0xffu;
            cfg_len = Z502_CFG_BYTES;
        } else if (!strcmp(test, "cfg_short")) {
            cfg_len = 8u;
        } else {
            z502_cfg_encode(cfg_data, "SHUTTR.CFG", name_hash_key("a_canon.wav"), 99u, 0u);
            cfg_len = Z502_CFG_BYTES;
        }
        boot(service);
        assert(menu_selected == 0u && accepted == 0u);
        return 0;
    }

    if (!strcmp(test, "cfg_failure_not_saved")) {
        boot(service);
        srv_publish_rc = FX_STATE;
        pick_choice(service, 1u);
        flush_cfg(service);
        assert(cfg_writes == 0u);
        return 0;
    }

    if (!strcmp(test, "cfg_read_close_error")) {
        z502_cfg_encode(cfg_data, "SHUTTR.CFG", name_hash_key("a_canon.wav"), 3u, 0u);
        cfg_len = Z502_CFG_BYTES;
        cfg_read_close_fail = 1u;
        boot(service);
        assert(menu_selected == 1u && accepted == 1u);
        return 0;
    }

    if (!strcmp(test, "cfg_write_open") || !strcmp(test, "cfg_write_short") ||
        !strcmp(test, "cfg_write_io") || !strcmp(test, "cfg_write_close")) {
        boot(service);
        if (!strcmp(test, "cfg_write_open")) cfg_fail_open = 1u;
        else if (!strcmp(test, "cfg_write_short")) cfg_short_write = 1u;
        else if (!strcmp(test, "cfg_write_io")) cfg_fail_write = 1u;
        else cfg_fail_close = 1u;
        pick_choice(service, 1u);
        flush_cfg(service);
        uint32_t v[3] = {0};
        assert(z502_cfg_decode(cfg_data, cfg_len, "SHUTTR.CFG", v));
        assert(v[0] == name_hash_key("a_canon.wav"));
        return 0;
    }

    if (!strcmp(test, "invalid_event")) {
        boot(service);
        FxZ63Menu2Event bad = {ROW, 1u, 99u, 0u};
        response(FX_OK, 0, &bad, sizeof(bad));
        assert(fenestra_module_entry(&api.base) == 5);
        return 0;
    }

    if (!strcmp(test, "stale")) {
        boot(service);
        api.generation = 4u;
        assert(fenestra_module_entry(&api.base) == 3);
        return 0;
    }

    if (!strncmp(test, "lost_", 5)) {
        /* Saved: a_canon with the silent mode sound. Then the master switch goes off and on. */
        const uint32_t canon = name_hash_key("a_canon.wav"), leica = name_hash_key("b_leica.wav");
        z502_cfg_encode(cfg_data, "SHUTTR.CFG", canon, 2u, 1u);
        cfg_len = Z502_CFG_BYTES;
        boot(service);
        assert(menu_selected == 1u && service_silent_sound == 1u && !service_closes && previews == 0u);
        lose_service(FX_STALE);
        if (!strcmp(test, "lost_off")) {
            /* Off closes the dead handle; the silent mode sound is still wanted and comes back. */
            pick_choice(service, 0u);
            flush_cfg(service);
            assert(service_closes == 1u && menu_selected == 0u && u16_eq(menu_labels[0] + 2, label_off, 21));
            assert(service_silent_sound == 1u && last_silent_val == 1u && !last_silent_failed);
            expect_saved(0u, 2u, 1u);
            pick_choice(service, 1u);
            assert(menu_selected == 1u && got_pcm_bytes);
        } else if (!strcmp(test, "lost_choice")) {
            pick_choice(service, 2u);
            flush_cfg(service);
            assert(service_closes == 1u && menu_selected == 2u && got_pcm_bytes);
            assert(service_volume == 2u && service_silent_sound == 1u && last_silent_val == 1u);
            expect_saved(leica, 2u, 1u);
        } else if (!strcmp(test, "lost_volume")) {
            pick_choice(service, 4u);
            flush_cfg(service);
            assert(menu_selected == 1u && got_pcm_bytes && service_volume == 3u && service_silent_sound == 1u);
            assert(u16_eq(menu_labels[4] + 2, volume_labels[2], 21));
            expect_saved(canon, 3u, 1u);
        } else if (!strcmp(test, "lost_silent")) {
            pick_silent(service, 0u);
            flush_cfg(service);
            assert(menu_selected == 1u && got_pcm_bytes);
            assert(service_silent_sound == 0u && last_silent_val == 0u && !last_silent_failed);
            expect_saved(canon, 2u, 0u);
        } else if (!strcmp(test, "lost_twice")) {
            /* Dead again right after the reopen: give up, keep the record, work on the next choice. */
            srv_dead_next = 1u;
            pick_choice(service, 2u);
            flush_cfg(service);
            assert(service_closes == 2u && menu_selected == 0u && u16_eq(menu_labels[0] + 2, label_retry, 21));
            assert(last_silent_val == 0u && last_silent_failed && !cfg_writes);
            expect_saved(canon, 2u, 1u);
            pick_choice(service, 2u);
            assert(menu_selected == 2u && got_pcm_bytes);
        } else if (!strcmp(test, "lost_master_off")) {
            /* The switch is still off: Off is saved, the silent mode sound stays On in the record. */
            lose_service(FX_INTERRUPTED);
            srv_open_rc = FX_INTERRUPTED;
            pick_choice(service, 0u);
            flush_cfg(service);
            assert(service_closes == 1u && menu_selected == 0u && last_silent_val == 0u && last_silent_failed);
            expect_saved(0u, 2u, 1u);
            srv_open_rc = FX_OK;
            pick_silent(service, 1u);
            assert(service_silent_sound == 1u && last_silent_val == 1u && !last_silent_failed);
        } else assert(0);
        return 0;
    }

    if (!strcmp(test, "stopping")) {
        boot(service);
        pick_choice(service, 1u);
        api.event = FX_EVENT_STOP;
        step_any(); expect(FX_BIND_CLOSE, SERVICE_TOKEN, 0);
        response(FX_OK, 0, 0, 0);
        step_any(); expect(FX_BIND_CLOSE, CFG_TOKEN, 0);
        response(FX_OK, 0, 0, 0);
        step_any(); expect(FX_BIND_CLOSE, MENU_TOKEN, 0);
        response(FX_OK, 0, 0, 0);
        step_any(); assert(Q.operation == FX_S_EVENT);
        return 0;
    }

    if (!strcmp(test, "retry_limit")) {
        busy_bind = 10u;
        boot(service);
        pick_choice(service, 1u);
        assert(menu_selected == 0u);
        return 0;
    }

    if (!strcmp(test, "close_error")) {
        boot(service);
        pick_choice(service, 1u);
        FxZ63Menu2Event ev = {ROW, 1u, 0u, 0u};
        response(FX_OK, 0, &ev, sizeof(ev)); step(); /* PH_SRV_CLEAR */
        response(FX_OK, 0, 0, 0); step(); /* PH_SRV_CLOSE */
        response(FX_IO, 0, 0, 0);
        assert(fenestra_module_entry(&api.base) == 5);
        return 0;
    }

    assert(0);
    return 1;
}
