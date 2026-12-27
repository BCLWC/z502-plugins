/* Host exchange for the shutter sound plugin: menu list, z63.file reads, WAV conversion and
 * camera.photo.wav_shutter publish/clear, with synthetic card files instead of hardware. */
#include <assert.h>
#include <string.h>
#include "../common/plugin.h"
#include "port_wav_shutter.h"

extern int fenestra_module_entry(const FxModuleServices *);
static FxServiceExchange ex;
static FxServiceModule api;
enum { MENU_TOKEN = 51, ROW = 7, SILENT_ROW = 8, FILE_TOKEN = 61, CFG_TOKEN = 77,
       SERVICE_TOKEN = 89, FD = 3 };
/* Core file tokens include a nonzero slot generation. */
#define CFG_FD UINT64_C(0x100000005)
#define MENU_OP(op) ((FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_##op)
#define Q ex.request
#define WAV_CHUNK 768u
#define WAV_MANIFEST_PATH "SHUTTER_SOUND/PLAYLIST.TXT"
#define WAV_SHORT_MANIFEST_PATH "SND/PLAYLIST.TXT"

static void response(uint32_t rc, uint64_t value, const void *data, uint32_t n) {
    ex.reply = (FxServiceReply){.sequence = Q.sequence, .result = rc, .value = {value}, .bytes = n};
    if (data) memcpy(ex.reply.data, data, n);
}
static void step(void) {
    uint32_t seq = Q.sequence;
    assert(fenestra_module_entry(&api.base) == 0);
    assert(Q.sequence == seq + 1u && Q.generation == api.generation);
    assert(Q.operation == FX_S_PLATFORM && !Q.arg[3]);
}
/* A stop iteration may submit the FX_S_EVENT request instead of a platform call. */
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

/* Synthetic card files: WAV bytes per choice 1..8, empty length = missing file. */
enum { WAV_FILE_CAP = FX_Z502_WAV_MAX_PCM_BYTES + 64 };
static uint8_t wav_file[9][WAV_FILE_CAP];
static uint32_t wav_len[9], wav_pos;
static int open_file;
enum { FILE_NONE, FILE_MANIFEST, FILE_WAV };
static int file_purpose;
static uint8_t manifest_text[WAV_FILE_CAP];
static uint32_t manifest_len, manifest_pos, manifest_chunk = 256u;
static uint32_t manifest_opens, manifest_reads, manifest_closes, manifest_unbinds;
static uint32_t long_manifest_missing, short_sound_dir;
static const char *const default_names[8] = {
    "SHUT1.WAV", "SHUT2.WAV", "SHUT3.WAV", "SHUT4.WAV",
    "SHUT5.WAV", "SHUT6.WAV", "SHUT7.WAV", "SHUT8.WAV"
};
static char listed_names[8][49];
static char display_names[8][22];
static uint32_t listed_count = 8u;
static const uint16_t label_off[] = u"关闭", label_retry[] = u"关闭（重试）", label_cut[] = u"（截断）";
static const uint16_t volume_labels[5][FX_Z63_MENU2_LIST_LABEL_UTF16] = {
    u"音量 1级", u"音量 2级", u"音量 3级", u"音量 4级", u"音量 5级"
};
static const uint16_t volume_failed_labels[5][FX_Z63_MENU2_LIST_LABEL_UTF16] = {
    u"音量 1级!", u"音量 2级!", u"音量 3级!", u"音量 4级!", u"音量 5级!"
};
static int ascii_label_eq(const uint16_t *label, const char *ascii) {
    uint32_t n = (uint32_t)strlen(ascii);
    if (n > 21u) n = 21u;
    for (uint32_t i = 0u; i < n; ++i) if (label[i] != (uint8_t)ascii[i]) return 0;
    if (label[n]) return 0;
    return 1;
}

static int u16_eq(const uint16_t *a, const uint16_t *b, uint32_t cap) {
    for (uint32_t i = 0; i < cap; ++i) {
        if (a[i] != b[i]) return 0;
        if (!a[i]) return 1;
    }
    return 0;
}
static int ascii_has_cut(const uint16_t *a, const char *base) {
    uint32_t n = (uint32_t)strlen(base);
    if (n > 17u) n = 17u;
    for (uint32_t i = 0u; i < n; ++i) if (a[i] != (uint8_t)base[i]) return 0;
    return u16_eq(a + n, label_cut, 8u);
}

static void set_listed_names(const char *const *names, uint32_t count) {
    listed_count = count;
    for (uint32_t i = 0u; i < 8u; ++i) {
        const char *src = i < count ? names[i] : "";
        uint32_t total = (uint32_t)strlen(src);
        uint32_t stem = total >= 4u ? total - 4u : 0u;
        uint32_t n = 0u;
        while (n < stem && n < 21u) {
            display_names[i][n] = src[n];
            ++n;
        }
        display_names[i][n] = 0;
        for (uint32_t j = 0u; j < 49u; ++j) listed_names[i][j] = j <= strlen(src) ? src[j] : 0;
    }
}

static void manifest_add(const char *text) {
    while (*text) manifest_text[manifest_len++] = (uint8_t)*text++;
}
static void manifest_lines(const char *const *lines, uint32_t count) {
    manifest_len = 0u;
    manifest_add("# user shutter tapes\r\n");
    for (uint32_t i = 0u; i < count; ++i) {
        manifest_add(lines[i]);
        manifest_add(i & 1u ? "\n" : "\r\n");
    }
}

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }
static uint32_t make_wav(uint8_t *out, uint32_t rate, uint32_t ch, const int16_t *s, uint32_t frames) {
    const uint32_t data = frames * ch * 2u;
    memcpy(out, "RIFF", 4);
    put32(out + 4, 36u + data);
    memcpy(out + 8, "WAVE", 4);
    memcpy(out + 12, "fmt ", 4);
    put32(out + 16, 16u);
    put16(out + 20, 1u);
    put16(out + 22, ch);
    put32(out + 24, rate);
    put32(out + 28, rate * ch * 2u);
    put16(out + 32, ch * 2u);
    put16(out + 34, 16u);
    memcpy(out + 36, "data", 4);
    put32(out + 40, data);
    for (uint32_t i = 0; i < frames * ch; ++i) put16(out + 44u + i * 2u, (uint16_t)s[i]);
    return 44u + data;
}

static uint32_t last_selected = 99, list_updates, last_cut, last_off_failed, last_volume = 99;
static char last_off[32], last_choice[32];
static uint32_t file_opens, file_closes, file_unbinds, publishes, accepted, clears, service_closes;
static uint32_t queries, previews, pending_query, pending_preview;
static uint8_t got_pcm[FX_Z502_WAV_MAX_PCM_BYTES + 8];
static uint32_t got_pcm_bytes;
static FxZ63WavPublish got_pub;
static uint32_t srv_publish_rc = FX_OK, srv_open_rc = FX_OK;
static uint32_t srv_query_rc = FX_OK, srv_preview_rc = FX_OK;
static uint32_t srv_volume_rc = FX_OK;
static uint32_t busy_bind, busy_publish, busy_query, busy_preview, busy_volume; /* reply FX_BUSY this many times */
static uint32_t service_volume = FX_Z502_WAV_VOLUME_DEFAULT, volume_sets, volume_gets;
static uint32_t volume_get_wrong; /* reply with another level once while 1 */
static uint32_t service_silent_sound, silent_sets, silent_gets, silent_updates;
static uint32_t last_silent_val = 99u, last_silent_failed;
static uint32_t srv_silent_rc = FX_OK, silent_get_wrong;
/* Synthetic card.files record for <boot>:\FENESTRA\SHUTTR.CFG. */
static uint8_t cfg_data[Z502_CFG_BYTES];
static uint32_t cfg_len, cfg_writes, cfg_opens, cfg_closes;
static int cfg_no_bind, cfg_open;
static uint32_t cfg_fail_open, cfg_fail_write, cfg_fail_close, cfg_short_write, cfg_read_close_fail;
/* What the mock QUERY reports for an active sound; a test may change one field to model a mismatch. */
static uint32_t q_configured = 1u, q_allowed = 1u, q_selected = 1u, q_active = 1u;
static uint32_t q_reason = WAVS_READY, q_play = WAVS_AT_ONCE, q_bytes = (uint32_t)sizeof(WavsStatus);

static int query_consistent(void) {
    return srv_query_rc == FX_OK && q_bytes == sizeof(WavsStatus) && q_configured == 1u &&
           q_allowed == 1u && q_selected == 1u && q_active == 1u && q_reason == WAVS_READY &&
           q_play == WAVS_AT_ONCE;
}
static void reset_query(void) {
    q_configured = 1u; q_allowed = 1u; q_selected = 1u; q_active = 1u;
    q_reason = WAVS_READY; q_play = WAVS_AT_ONCE; q_bytes = (uint32_t)sizeof(WavsStatus);
}

static int pick_path(const FxFileRequest *req) {
    for (uint32_t i = 0u; i < listed_count; ++i) {
        if (!strcmp(req->name, listed_names[i])) return (int)i + 1;
    }
    return 0;
}

static void serve_cfg_call(void) {
    assert(Q.arg[0] == FX_BIND_CALL && Q.arg[1] == CFG_TOKEN);
    FxFileRequest req;
    if (Q.arg[2] == FX_FILE_OPEN || Q.arg[2] == FX_FILE_READ || Q.arg[2] == FX_FILE_CLOSE)
        assert(Q.bytes == sizeof(req));
    if (Q.arg[2] == FX_FILE_OPEN) {
        memcpy(&req, Q.data, sizeof(req));
        assert(!req.handle && !req.bytes && !strcmp(req.name, "SHUTTR.CFG"));
        assert(req.mode == FX_FILE_READ_ONLY || req.mode == FX_FILE_WRITE_TRUNCATE);
        ++cfg_opens;
        if (req.mode == FX_FILE_READ_ONLY) {
            if (!cfg_len) response(FX_EMPTY, 0, 0, 0);
            else { cfg_open = 1; response(FX_OK, CFG_FD, 0, 0); }
        } else if (cfg_fail_open) {
            --cfg_fail_open;
            response(FX_IO, 0, 0, 0);
        } else {
            /* Real truncate-mode open removes the old record before the write. */
            cfg_len = 0u;
            cfg_open = 1;
            response(FX_OK, CFG_FD, 0, 0);
        }
        step();
        return;
    }
    if (Q.arg[2] == FX_FILE_READ) {
        memcpy(&req, Q.data, sizeof(req));
        assert(cfg_open && req.handle == CFG_FD && req.bytes == Z502_CFG_BYTES);
        uint32_t n = cfg_len < Z502_CFG_BYTES ? cfg_len : Z502_CFG_BYTES;
        response(FX_OK, 0, cfg_data, n);
        step();
        return;
    }
    if (Q.arg[2] == FX_FILE_WRITE) {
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
    if (Q.arg[2] == FX_FILE_CLOSE) {
        memcpy(&req, Q.data, sizeof(req));
        assert(cfg_open && req.handle == CFG_FD);
        cfg_open = 0;
        ++cfg_closes;
        response(cfg_read_close_fail || cfg_fail_close ? FX_IO : FX_OK, 0, 0, 0);
        if (cfg_fail_close) --cfg_fail_close;
        cfg_read_close_fail = 0;
        step();
        return;
    }
    assert(0);
}

static void serve_one(void) {
    if (Q.arg[0] == FX_BIND_CALL && Q.arg[1] == CFG_TOKEN) {
        serve_cfg_call();
        return;
    }
    if (Q.arg[0] == FX_BIND_CALL && Q.arg[1] == MENU_TOKEN && Q.arg[2] == MENU_OP(REGISTER)) {
        FxZ63Menu2Row row;
        assert(Q.bytes == sizeof(row));
        memcpy(&row, Q.data, sizeof(row));
        assert(!strcmp(row.id, "z502_eshut") && row.control == FX_Z63_MENU2_CONTROL_CHOICE &&
               row.option_count == 2u && row.place == FX_Z63_MENU_PLACE_CAT_PHOTO);
        response(FX_OK, SILENT_ROW, 0, 0);
        step();
        return;
    }
    if (Q.arg[0] == FX_BIND_CALL && Q.arg[1] == MENU_TOKEN && Q.arg[2] == MENU_OP(UPDATE)) {
        FxZ63Menu2Update upd;
        assert(Q.bytes == sizeof(upd));
        memcpy(&upd, Q.data, sizeof(upd));
        assert(upd.handle == SILENT_ROW && upd.visible && upd.enabled && upd.value <= 1u && !upd.reserved);
        static const uint16_t s_off[] = u"关", s_retry[] = u"关（重试）", s_on[] = u"开";
        last_silent_val = upd.value;
        last_silent_failed = u16_eq(upd.options[0], s_retry, FX_Z63_MENU2_OPTION_UTF16) ? 1u : 0u;
        assert(last_silent_failed || u16_eq(upd.options[0], s_off, FX_Z63_MENU2_OPTION_UTF16));
        assert(u16_eq(upd.options[1], s_on, FX_Z63_MENU2_OPTION_UTF16));
        ++silent_updates;
        response(FX_OK, 0, 0, 0);
        step();
        return;
    }
    if (Q.arg[0] == FX_BIND_CALL && Q.arg[1] == MENU_TOKEN && Q.arg[2] == MENU_OP(LIST_SET)) {
        FxZ63Menu2ListChunk chunk;
        assert(Q.bytes == sizeof(chunk));
        memcpy(&chunk, Q.data, sizeof(chunk));
        assert(!pending_query && !pending_preview); /* a list update follows a finished query/preview */
        assert(chunk.handle == ROW && chunk.total == 10u && chunk.count == 10u && !chunk.reserved && !chunk.offset);
        last_selected = chunk.selected;
        last_cut = 0u;
        for (uint32_t i = 0; i < 10u; ++i) {
            const uint16_t *label = chunk.labels[i] + 2u;
            assert(chunk.labels[i][0] == (i == chunk.selected ? '*' : ' '));
            assert(chunk.labels[i][1] == ' ');
            if (i == 0u) {
                last_off_failed = u16_eq(label, label_retry, 22u) ? 1u : 0u;
                assert(last_off_failed || u16_eq(label, label_off, 22u));
                memcpy(last_off, last_off_failed ? "Off (retry)" : "Off", last_off_failed ? 12u : 4u);
            } else if (i <= listed_count) {
                if (!ascii_label_eq(label, display_names[i - 1u])) {
                    /* Only the selected choice can carry the truncation mark. */
                    assert(i == chunk.selected && ascii_has_cut(label, display_names[i - 1u]));
                    last_cut = 1u;
                }
            } else {
                last_volume = 99u;
                for (uint32_t v = 0u; v < 5u; ++v) {
                    if (u16_eq(label, volume_labels[v], 22u)) last_volume = v + 1u;
                    if (u16_eq(label, volume_failed_labels[v], 22u)) last_volume = 100u + v + 1u;
                }
                assert(last_volume != 99u);
            }
            if (i == chunk.selected && i > 0u && i <= listed_count)
                memcpy(last_choice, display_names[i - 1u], strlen(display_names[i - 1u]) + 1u);
            else if (i == chunk.selected) last_choice[0] = 0;
        }
        ++list_updates;
        response(FX_OK, 0, 0, 0);
        step();
        return;
    }
    if (Q.arg[0] == FX_BIND_OPEN) {
        assert(Q.arg[2] == 0 && Q.bytes == 64u);
        if (!strcmp((const char *)Q.data, FX_Z63_MENU_BINDING)) {
            assert(Q.arg[1] == FX_Z63_MENU_VERSION);
            response(FX_OK, MENU_TOKEN, 0, 0);
        } else if (!strcmp((const char *)Q.data, "z63.file")) {
            assert(Q.arg[1] == 1u);
            if (busy_bind) { --busy_bind; response(FX_BUSY, 0, 0, 0); }
            else response(FX_OK, FILE_TOKEN, 0, 0);
        } else if (!strcmp((const char *)Q.data, Z502_CFG_BINDING)) {
            assert(Q.arg[1] == Z502_CFG_VERSION);
            response(cfg_no_bind ? FX_CAPABILITY : FX_OK, cfg_no_bind ? 0 : CFG_TOKEN, 0, 0);
        } else {
            assert(!strcmp((const char *)Q.data, FX_Z63_WAV_SHUTTER_BINDING));
            assert(Q.arg[1] == WAVS_VERSION);
            response(srv_open_rc, srv_open_rc == FX_OK ? SERVICE_TOKEN : 0, 0, 0);
        }
        step();
        return;
    }
    if (Q.arg[0] == FX_BIND_CLOSE) {
        if (Q.arg[1] == SERVICE_TOKEN) ++service_closes;
        if (Q.arg[1] == CFG_TOKEN) ++cfg_closes;
        if (Q.arg[1] == FILE_TOKEN) {
            if (file_purpose == FILE_MANIFEST) ++manifest_unbinds;
            else ++file_unbinds;
            file_purpose = FILE_NONE;
        }
        assert(Q.bytes == 0);
        response(FX_OK, 0, 0, 0);
        step();
        return;
    }
    if (Q.arg[0] == FX_BIND_CALL && Q.arg[1] == FILE_TOKEN) {
        assert(Q.bytes == sizeof(FxFileRequest));
        FxFileRequest req;
        memcpy(&req, Q.data, sizeof(req));
        if (Q.arg[2] == FX_FILE_OPEN) {
            assert(req.mode == FX_FILE_READ_ONLY && req.handle == 0u);
            if (!strcmp(req.name, WAV_MANIFEST_PATH) || !strcmp(req.name, WAV_SHORT_MANIFEST_PATH)) {
                file_purpose = FILE_MANIFEST;
                manifest_pos = 0u;
                ++manifest_opens;
                const int missing = !manifest_len ||
                    (long_manifest_missing && !strcmp(req.name, WAV_MANIFEST_PATH));
                response(missing ? FX_EMPTY : FX_OK, missing ? 0 : FD, 0, 0);
                step();
                return;
            }
            if (!strncmp(req.name, "SND/", 4u)) {
                if (!short_sound_dir) {
                    response(FX_EMPTY, 0, 0, 0);
                    step();
                    return;
                }
            } else if (long_manifest_missing) {
                response(FX_EMPTY, 0, 0, 0);
                step();
                return;
            }
            FxFileRequest adjusted = req;
            if (!strncmp(req.name, "SHUTTER_SOUND/", 14u)) {
                memset(adjusted.name, 0, sizeof(adjusted.name));
                memcpy(adjusted.name, req.name + 14u, strlen(req.name + 14u));
            }
            if (short_sound_dir && !strncmp(req.name, "SND/", 4u)) {
                memset(adjusted.name, 0, sizeof(adjusted.name));
                memcpy(adjusted.name, req.name + 4u, strlen(req.name + 4u));
            }
            const int idx = pick_path(&adjusted);
            ++file_opens;
            if (!idx || !wav_len[idx]) {
                response(FX_EMPTY, 0, 0, 0);
            } else {
                file_purpose = FILE_WAV;
                open_file = idx;
                wav_pos = 0u;
                response(FX_OK, FD, 0, 0);
            }
        } else if (Q.arg[2] == FX_FILE_READ) {
            assert(req.handle == FD && req.bytes > 0u && req.bytes <= WAV_CHUNK);
            uint8_t chunk[WAV_CHUNK];
            uint32_t n;
            if (file_purpose == FILE_MANIFEST) {
                ++manifest_reads;
                const uint32_t left = manifest_len - manifest_pos;
                n = left < req.bytes ? left : req.bytes;
                if (n > manifest_chunk) n = manifest_chunk;
                memcpy(chunk, manifest_text + manifest_pos, n);
                manifest_pos += n;
            } else {
                assert(open_file != 0);
                const uint32_t left = wav_len[open_file] - wav_pos;
                n = left < req.bytes ? left : req.bytes;
                memcpy(chunk, wav_file[open_file] + wav_pos, n);
                wav_pos += n;
            }
            response(FX_OK, n, chunk, n);
        } else if (Q.arg[2] == FX_FILE_CLOSE) {
            assert(req.handle == FD);
            if (file_purpose == FILE_MANIFEST) {
                ++manifest_closes;
            } else {
                ++file_closes;
                open_file = 0;
            }
            response(FX_OK, 0, 0, 0);
        } else {
            assert(0);
        }
        step();
        return;
    }
    if (Q.arg[0] == FX_BIND_CALL && Q.arg[1] == SERVICE_TOKEN) {
        if (Q.arg[2] == FX_Z63_WAV_OP_VOLUME_SET) {
            FxZ63WavVolume v;
            assert(Q.bytes == sizeof(v));
            memcpy(&v, Q.data, sizeof(v));
            assert(v.level >= FX_Z502_WAV_VOLUME_MIN && v.level <= FX_Z502_WAV_VOLUME_MAX && !v.reserved);
            if (busy_volume) {
                --busy_volume;
                response(FX_BUSY, 0, 0, 0);
            } else if (srv_volume_rc != FX_OK) {
                response(srv_volume_rc, 0, 0, 0);
            } else {
                service_volume = v.level;
                ++volume_sets;
                v.reserved = 0u;
                response(FX_OK, 0, &v, sizeof(v));
            }
        } else if (Q.arg[2] == FX_Z63_WAV_OP_VOLUME_GET) {
            assert(Q.bytes == 0);
            ++volume_gets;
            FxZ63WavVolume v = {service_volume, 0u};
            if (volume_get_wrong) {
                --volume_get_wrong;
                v.level = service_volume == FX_Z502_WAV_VOLUME_MAX ? service_volume - 1u : service_volume + 1u;
            }
            response(FX_OK, 0, &v, sizeof(v));
        } else if (Q.arg[2] == FX_Z63_WAV_OP_PUBLISH) {
            assert(Q.bytes == sizeof(FxZ63WavPublish));
            memcpy(&got_pub, Q.data, sizeof(got_pub));
            assert(got_pub.preset == 1u && got_pub.sample_rate_hz == 48000u && got_pub.channels == 2u &&
                   got_pub.bytes_per_frame == 4u && got_pub.frame_count && (got_pub.pcm_bytes & 7u) == 0u &&
                   (uint64_t)got_pub.frame_count * 4u == got_pub.pcm_bytes &&
                   got_pub.pcm_bytes <= FX_Z502_WAV_MAX_PCM_BYTES && got_pub.reserved == WAVS_AT_ONCE);
            got_pcm_bytes = got_pub.pcm_bytes;
            if (busy_publish) {
                --busy_publish;
                response(FX_BUSY, 0, 0, 0);
            } else {
                if (srv_publish_rc == FX_OK) memcpy(got_pcm, (const void *)(uintptr_t)got_pub.module_address, got_pcm_bytes);
                ++publishes;
                if (srv_publish_rc == FX_OK) { ++accepted; pending_query = 1; }
                response(srv_publish_rc, 0, 0, 0);
            }
        } else if (Q.arg[2] == FX_Z63_WAV_OP_QUERY) {
            /* Exactly one QUERY follows each accepted PUBLISH, before any preview or clear. */
            assert(Q.bytes == 0 && pending_query && queries + 1u == accepted);
            if (busy_query) {
                --busy_query;
                response(FX_BUSY, 0, 0, 0);
            } else {
                pending_query = 0;
                ++queries;
                if (srv_query_rc != FX_OK) {
                    response(srv_query_rc, 0, 0, 0);
                } else {
                    WavsStatus st;
                    memset(&st, 0, sizeof(st));
                    st.v1.configured = q_configured;
                    st.v1.allowed = q_allowed;
                    st.v1.selected = q_selected;
                    st.v1.active = q_active;
                    st.reason = q_reason;
                    st.play = q_play;
                    st.requests = publishes;
                    st.replaced = publishes;
                    assert(q_bytes > 0u && q_bytes <= sizeof(st));
                    if (query_consistent()) pending_preview = 1;
                    response(FX_OK, 0, &st, q_bytes);
                }
            }
        } else if (Q.arg[2] == FX_Z63_WAV_OP_PREVIEW) {
            /* One automatic preview follows a consistent QUERY and precedes the menu update. */
            assert(Q.bytes == 0);
            if (busy_preview) {
                --busy_preview;
                response(FX_BUSY, 0, 0, 0);
            } else {
                pending_preview = 0;
                ++previews;
                response(srv_preview_rc, 0, 0, 0);
            }
        } else if (Q.arg[2] == FX_Z63_WAV_OP_SILENT_SOUND_SET) {
            FxZ502WavSilentSound cfg;
            assert(Q.bytes == sizeof(cfg));
            memcpy(&cfg, Q.data, sizeof(cfg));
            assert(cfg.enabled <= 1u && !cfg.reserved);
            if (srv_silent_rc != FX_OK) {
                response(srv_silent_rc, 0, 0, 0);
            } else {
                service_silent_sound = cfg.enabled;
                ++silent_sets;
                response(FX_OK, 0, &cfg, sizeof(cfg));
            }
        } else if (Q.arg[2] == FX_Z63_WAV_OP_SILENT_SOUND_GET) {
            assert(Q.bytes == 0);
            ++silent_gets;
            FxZ502WavSilentSound cfg = {service_silent_sound, 0u};
            if (silent_get_wrong) {
                --silent_get_wrong;
                cfg.enabled ^= 1u;
            }
            response(FX_OK, 0, &cfg, sizeof(cfg));
        } else if (Q.arg[2] == FX_Z63_WAV_OP_CLEAR) {
            assert(Q.bytes == 0);
            assert(!pending_query && !pending_preview);
            ++clears;
            response(FX_OK, 0, 0, 0);
        } else {
            assert(0);
        }
        step();
        return;
    }
    assert(0);
}

static void serve_idle(void) {
    for (unsigned guard = 0; guard < 2000u; ++guard) {
        if (is_poll()) {
            FxZ63MenuHandle h;
            assert(Q.bytes == sizeof(h));
            memcpy(&h, Q.data, sizeof(h));
            if (h.handle == ROW) return;
            assert(h.handle == SILENT_ROW && !h.reserved);
            response(FX_EMPTY, 0, 0, 0);
            step();
            continue;
        }
        serve_one();
    }
    assert(0);
}

static void poll_expect(void) {
    expect(FX_BIND_CALL, MENU_TOKEN, MENU_OP(EVENT));
    FxZ63MenuHandle h;
    assert(Q.bytes == sizeof(h));
    memcpy(&h, Q.data, sizeof(h));
    assert(h.handle == ROW && !h.reserved);
}

/* Let one idle menu round finish, including any pending saved-settings write. */
static void settle(void) {
    poll_expect();
    response(FX_EMPTY, 0, 0, 0);
    step();
    serve_idle();
}

static void toggle_silent(uint32_t value) {
    poll_expect();
    response(FX_EMPTY, 0, 0, 0);
    step();
    expect(FX_BIND_CALL, MENU_TOKEN, MENU_OP(EVENT));
    FxZ63MenuHandle h;
    assert(Q.bytes == sizeof(h));
    memcpy(&h, Q.data, sizeof(h));
    assert(h.handle == SILENT_ROW && !h.reserved);
    FxZ63Menu2Event event = {SILENT_ROW, 1, value, 0};
    response(FX_OK, 0, &event, sizeof(event));
    step();
    serve_idle();
    settle();
}

static void begin_choose(uint32_t value) {
    poll_expect();
    FxZ63Menu2Event event = {ROW, 1, value, 0};
    response(FX_OK, 0, &event, sizeof(event));
    step();
}

static void choose(uint32_t value) {
    begin_choose(value);
    serve_idle();
    settle();
}

/* Checks that the published PCM equals the linear-integer conversion of the given input. */
static void expect_pcm(uint32_t rate, uint32_t ch, const int16_t *s, uint32_t frames) {
    uint32_t bytes = 0u;
    static uint8_t expect[FX_Z502_WAV_MAX_PCM_BYTES];
    if (rate == 48000u) {
        for (uint32_t i = 0; i < frames; ++i) {
            const int16_t l = s[i * ch], r = ch == 2u ? s[i * ch + 1u] : l;
            put16(expect + bytes, (uint16_t)l);
            put16(expect + bytes + 2u, (uint16_t)r);
            bytes += 4u;
        }
    } else {
        int64_t pos = 0;
        uint32_t in_idx = 0;
        int32_t prev_l = 0, prev_r = 0;
        int have_prev = 0;
        for (uint32_t i = 0; i < frames; ++i) {
            const int32_t l = s[i * ch], r = ch == 2u ? s[i * ch + 1u] : l;
            if (!have_prev) {
                prev_l = l; prev_r = r; have_prev = 1;
                continue;
            }
            for (;;) {
                const uint32_t need = (uint32_t)(pos / 48000);
                if (need > in_idx) break;
                const uint32_t frac = (uint32_t)(pos % 48000);
                const int64_t a = (int64_t)(48000u - frac), b = (int64_t)frac;
                const int32_t ol = (int32_t)(((int64_t)prev_l * a + (int64_t)l * b) / 48000);
                const int32_t orr = (int32_t)(((int64_t)prev_r * a + (int64_t)r * b) / 48000);
                put16(expect + bytes, (uint16_t)(int16_t)ol);
                put16(expect + bytes + 2u, (uint16_t)(int16_t)orr);
                bytes += 4u;
                pos += rate;
            }
            prev_l = l; prev_r = r; in_idx += 1u;
        }
        /* Tail of the last input interval: the last frame is held. */
        if (have_prev) {
            for (;;) {
                const uint32_t need = (uint32_t)(pos / 48000);
                if (need > in_idx) break;
                put16(expect + bytes, (uint16_t)(int16_t)prev_l);
                put16(expect + bytes + 2u, (uint16_t)(int16_t)prev_r);
                bytes += 4u;
                pos += rate;
            }
        }
    }
    bytes &= ~7u;
    assert(got_pcm_bytes == bytes && !memcmp(got_pcm, expect, bytes));
}

int main(int argc, char **argv) {
    assert(argc == 3 && !strcmp(argv[2], plugin.service));
    const char *test = argv[1];
    api.base.abi = FX_ABI;
    api.base.bytes = sizeof(api);
    api.exchange = &ex;
    api.service_abi = FX_SERVICE_ABI;
    api.owner = 1;
    api.generation = 4;
    api.event = FX_EVENT_TICK;
    set_listed_names(default_names, 8u);
    if (!strcmp(test, "bad_api")) {
        assert(fenestra_module_entry(0) != 0);
        ++api.service_abi;
        assert(fenestra_module_entry(&api.base) != 0 && Q.sequence == 0);
        return 0;
    }

    static const char *const custom_names[8] = {
        "BIRD.WAV", "DRUM-1.wav", "very_long_custom_name_tail.wav", "A.WAV",
        "TWO.WORDS.WAV", "quiet.wav", "Z.WAV", "LAST.WAV"
    };
    if (!strcmp(test, "manifest")) {
        set_listed_names(custom_names, 8u);
        manifest_lines(custom_names, 8u);
        manifest_chunk = 7u;
    } else if (!strcmp(test, "short_dir")) {
        static const char *const short_names[8] = {
            "ALPHA.WAV", "BASS.WAV", "CLICK.WAV", "DOOR.WAV",
            "ECHO.WAV", "FLASH.WAV", "GATE.WAV", "HISS.WAV"
        };
        set_listed_names(short_names, 8u);
        manifest_lines(short_names, 8u);
        long_manifest_missing = 1u;
        short_sound_dir = 1u;
    } else if (!strcmp(test, "manifest_bad_name")) {
        static const char *const bad[] = {"GOOD.WAV", "../EVIL.WAV"};
        manifest_lines(bad, 2u);
    } else if (!strcmp(test, "manifest_duplicate")) {
        static const char *const bad[] = {"TONE.WAV", "tone.wav"};
        manifest_lines(bad, 2u);
    } else if (!strcmp(test, "manifest_nine")) {
        static const char *const bad[] = {"1.WAV", "2.WAV", "3.WAV", "4.WAV", "5.WAV",
                                         "6.WAV", "7.WAV", "8.WAV", "9.WAV"};
        manifest_lines(bad, 9u);
    } else if (!strcmp(test, "manifest_too_long")) {
        static const char *const bad[] = {"123456789012345678901234567890123456789012345.wav"};
        manifest_lines(bad, 1u);
    }

    /* Synthetic files are ready before boot so restored choices can publish. */
    int16_t s1[2 * 32], s2[2 * 240], s3[120];
    for (uint32_t i = 0; i < 32u; ++i) {
        s1[2u * i] = (int16_t)((int32_t)i * 900 - 13000);
        s1[2u * i + 1u] = (int16_t)(12000 - (int32_t)i * 500);
    }
    for (uint32_t i = 0; i < 240u; ++i) {
        s2[2u * i] = (int16_t)((int32_t)i * 3 - 300);
        s2[2u * i + 1u] = (int16_t)(300 - (int32_t)i * 2);
    }
    for (uint32_t i = 0; i < 120u; ++i) s3[i] = (int16_t)((int32_t)i * 200 - 10000);
    wav_len[1] = make_wav(wav_file[1], 24000u, 2u, s1, 32u);
    wav_len[2] = make_wav(wav_file[2], 48000u, 2u, s2, 240u);
    wav_len[3] = make_wav(wav_file[3], 48000u, 1u, s3, 120u);

    const int restore_active = !strcmp(test, "restore_active") ||
        !strcmp(test, "restore_with_silent") || !strcmp(test, "restore_failure_keeps") ||
        !strcmp(test, "cfg_read_close_error");
    const int restore_silent = !strcmp(test, "restore_with_silent") ||
        !strcmp(test, "restore_silent_only");
    if (restore_active || restore_silent) {
        uint32_t slot = restore_active ? 2u : 0u;
        z502_cfg_encode(cfg_data, "SHUTTR.CFG", slot, 4u, restore_silent ? 1u : 0u);
        cfg_len = Z502_CFG_BYTES;
        if (!strcmp(test, "cfg_read_close_error")) cfg_read_close_fail = 1;
    } else if (!strcmp(test, "cfg_corrupt")) {
        for (uint32_t i = 0; i < Z502_CFG_BYTES; ++i) cfg_data[i] = (uint8_t)(0x5au ^ i);
        cfg_len = Z502_CFG_BYTES;
    } else if (!strcmp(test, "cfg_short")) {
        z502_cfg_encode(cfg_data, "SHUTTR.CFG", 2u, 4u, 0u);
        cfg_len = Z502_CFG_BYTES - 1u;
    } else if (!strcmp(test, "cfg_bad_value")) {
        /* Correct checksum, but volume 9 and a non-boolean silent flag are invalid for format 1. */
        z502_cfg_encode(cfg_data, "SHUTTR.CFG", 2u, 9u, 7u);
        cfg_len = Z502_CFG_BYTES;
    } else if (!strcmp(test, "cfg_no_bind")) {
        cfg_no_bind = 1;
    } else if (!strcmp(test, "cfg_write_open")) cfg_fail_open = 1u;
    else if (!strcmp(test, "cfg_write_short")) cfg_short_write = 1u;
    else if (!strcmp(test, "cfg_write_io")) cfg_fail_write = 1u;
    else if (!strcmp(test, "cfg_write_close")) cfg_fail_close = 1u;

    /* Menu open, register and the initial Off list. */
    step();
    expect(FX_BIND_OPEN, 1, 0);
    assert(!strcmp((const char *)Q.data, FX_Z63_MENU_BINDING));
    response(FX_OK, MENU_TOKEN, 0, 0);
    step();
    expect(FX_BIND_CALL, MENU_TOKEN, MENU_OP(REGISTER));
    FxZ63Menu2Row row;
    assert(Q.bytes == sizeof(row));
    memcpy(&row, Q.data, sizeof(row));
    assert(row.version == 2 && row.size == sizeof(row) && !row.value && row.visible && row.enabled);
    assert(!row.option_count && row.control == FX_Z63_MENU2_CONTROL_LIST && row.place == FX_Z63_MENU_PLACE_CAT_PHOTO);
    assert(!strcmp(row.id, plugin.id) && plugin.version == WAVS_VERSION && !plugin.refresh_ms);
    static const uint16_t title_zh[] = u"自定义快门声", title_en[] = u"Shutter sound";
    static const uint16_t help_zh[] = u"选卡上 SHUT1-8.WAV 作快门声；末项切换音量；关闭恢复原厂。";
    static const uint16_t help_en[] = u"SHUT1-8.WAV; volume entry cycles 1-5.";
    assert(u16_eq(row.title_zh, title_zh, FX_Z63_MENU2_TEXT_UTF16) &&
           u16_eq(row.title_en, title_en, FX_Z63_MENU2_TEXT_UTF16));
    assert(u16_eq(row.help_zh, help_zh, FX_Z63_MENU2_HELP_UTF16) &&
           u16_eq(row.help_en, help_en, FX_Z63_MENU2_HELP_UTF16));
    assert(u16_eq(plugin.title, title_en, FX_Z63_MENU2_TEXT_UTF16) &&
           u16_eq(plugin.help, help_en, FX_Z63_MENU2_HELP_UTF16));
    response(FX_OK, ROW, 0, 0);
    step();
    serve_idle();
    poll_expect();
    assert(last_selected == (restore_active ? 2u : 0u));
    assert(!last_off_failed && !strcmp(last_off, "Off") && list_updates == 1u);
    assert(last_volume == (restore_active || restore_silent ? 4u : 5u));
    assert((manifest_len && !long_manifest_missing ? 1u : 2u) == manifest_opens &&
           manifest_unbinds == 1u);
    api.time_ms = 60000;

    if (restore_active || restore_silent) {
        if (restore_active) {
            assert(publishes == 1u && queries == 1u && file_opens == 1u && file_closes == 1u &&
                   file_unbinds == 1u);
            expect_pcm(48000u, 2u, s2, 240u);
        } else assert(publishes == 0u && queries == 0u);
        if (restore_silent) {
            assert(service_silent_sound == 1u && silent_sets == 1u && silent_gets == 1u);
            assert(last_silent_val == 1u && !last_silent_failed && silent_updates == 1u);
            assert(previews == (restore_active ? 2u : 1u));
        } else assert(previews == (restore_active ? 1u : 0u) && service_silent_sound == 0u);
        assert(cfg_writes == 0u && cfg_len == Z502_CFG_BYTES);
        uint32_t v[3];
        assert(z502_cfg_decode(cfg_data, cfg_len, "SHUTTR.CFG", v));
        if (!strcmp(test, "restore_failure_keeps")) {
            choose(4u); /* missing WAV: this attempt fails and must not erase the good record */
            assert(last_selected == 0u && last_off_failed && clears == 1u && service_closes == 1u);
            assert(cfg_writes == 0u && z502_cfg_decode(cfg_data, cfg_len, "SHUTTR.CFG", v) &&
                   v[0] == 2u && v[1] == 4u && v[2] == 0u);
        }
        return 0;
    }
    if (!strcmp(test, "cfg_corrupt") || !strcmp(test, "cfg_short") ||
        !strcmp(test, "cfg_bad_value")) {
        assert(publishes == 0u && previews == 0u && cfg_writes == 0u);
        return 0;
    }
    if (!strcmp(test, "cfg_no_bind")) {
        choose(2u); /* session still works when the persistence binding is refused */
        assert(last_selected == 2u && publishes == 1u && previews == 1u);
        assert(cfg_writes == 0u && cfg_len == 0u && cfg_opens == 0u);
        return 0;
    }
    if (!strcmp(test, "cfg_failure_not_saved")) {
        choose(4u); /* missing WAV: no confirmed choice, so no record appears */
        assert(last_selected == 0u && last_off_failed && cfg_writes == 0u && cfg_len == 0u);
        return 0;
    }
    if (!strncmp(test, "cfg_write_", 10)) {
        choose(1u); /* the first automatic save attempt consumes the injected fault */
        if (!strcmp(test, "cfg_write_close")) {
            assert(cfg_writes == 1u && cfg_len == Z502_CFG_BYTES);
        } else {
            assert(cfg_writes == 0u && cfg_len < Z502_CFG_BYTES);
            uint32_t v[3];
            assert(!z502_cfg_decode(cfg_data, cfg_len, "SHUTTR.CFG", v));
        }
        settle(); /* only FX_OK + full byte count + successful CLOSE is committed */
        uint32_t v[3];
        assert(cfg_writes == (!strcmp(test, "cfg_write_close") ? 2u : 1u));
        assert(cfg_len == Z502_CFG_BYTES && z502_cfg_decode(cfg_data, cfg_len, "SHUTTR.CFG", v));
        assert(v[0] == 1u && v[1] == 5u && v[2] == 0u && last_selected == 1u);
        return 0;
    }
    if (!strcmp(test, "cfg_persist")) {
        uint32_t v[3];
        choose(2u); /* slot and default volume */
        assert(cfg_writes == 1u && z502_cfg_decode(cfg_data, cfg_len, "SHUTTR.CFG", v) &&
               v[0] == 2u && v[1] == 5u && v[2] == 0u);
        choose(9u); /* live volume 5 -> 1 */
        assert(cfg_writes == 2u && last_volume == 1u &&
               z502_cfg_decode(cfg_data, cfg_len, "SHUTTR.CFG", v) &&
               v[0] == 2u && v[1] == 1u && v[2] == 0u);
        toggle_silent(1u); /* independent E-shutter row while custom sound stays active */
        assert(cfg_writes == 3u && service_silent_sound == 1u &&
               z502_cfg_decode(cfg_data, cfg_len, "SHUTTR.CFG", v) &&
               v[0] == 2u && v[1] == 1u && v[2] == 1u);
        choose(0u); /* Off clears the WAV but remembers volume and E-shutter preference */
        assert(cfg_writes == 4u && service_silent_sound == 1u &&
               z502_cfg_decode(cfg_data, cfg_len, "SHUTTR.CFG", v) &&
               v[0] == 0u && v[1] == 1u && v[2] == 1u);
        toggle_silent(0u);
        assert(cfg_writes == 5u && service_silent_sound == 0u && service_closes >= 1u &&
               z502_cfg_decode(cfg_data, cfg_len, "SHUTTR.CFG", v) &&
               v[0] == 0u && v[1] == 1u && v[2] == 0u);
        return 0;
    }

    if (!strcmp(test, "stale")) {
        response(FX_EMPTY, 0, 0, 0);
        step();
        ++api.generation;
        assert(fenestra_module_entry(&api.base) != 0);
        return 0;
    }
    if (!strcmp(test, "invalid_event")) {
        FxZ63Menu2Event bad = {ROW, 1, 10, 0};
        response(FX_OK, 0, &bad, sizeof(bad));
        assert(fenestra_module_entry(&api.base) != 0);
        return 0;
    }

    if (!strcmp(test, "short_dir")) {
        assert(manifest_opens == 2u && manifest_reads >= 2u && manifest_closes == 1u &&
               manifest_unbinds == 1u);
        wav_len[1] = make_wav(wav_file[1], 48000u, 2u, s2, 240u);
        choose(1u);
        assert(last_selected == 1u && !strcmp(last_choice, "ALPHA") && publishes == 1u &&
               file_opens == 1u && queries == 1u && previews == 1u);
        expect_pcm(48000u, 2u, s2, 240u);
        return 0;
    }

    if (!strcmp(test, "manifest")) {
        assert(manifest_opens == 1u && manifest_closes == 1u && manifest_unbinds == 1u &&
               manifest_reads == (manifest_len + 6u) / 7u + 1u);
        wav_len[1] = make_wav(wav_file[1], 24000u, 2u, s1, 32u);
        wav_len[3] = make_wav(wav_file[3], 48000u, 1u, s3, 120u);
        wav_len[8] = make_wav(wav_file[8], 48000u, 2u, s2, 240u);
        choose(1u);
        assert(last_selected == 1u && !strcmp(last_choice, "BIRD") && !last_cut &&
               publishes == 1u && last_volume == 5u);
        expect_pcm(24000u, 2u, s1, 32u);
        choose(3u);
        assert(last_selected == 3u && !strcmp(last_choice, "very_long_custom_name") && !last_cut &&
               publishes == 2u);
        expect_pcm(48000u, 1u, s3, 120u);
        choose(8u);
        assert(last_selected == 8u && !strcmp(last_choice, "LAST") && publishes == 3u);
        expect_pcm(48000u, 2u, s2, 240u);
        choose(9u);
        assert(last_selected == 8u && last_volume == 1u && previews == 4u && volume_sets == 4u);
        return 0;
    }
    if (!strncmp(test, "manifest_", 9u)) {
        /* A malformed playlist never becomes a path: every case falls back to SHUT1..8.WAV. */
        assert(manifest_opens == 1u && manifest_reads >= 2u && manifest_closes == 1u &&
               manifest_unbinds == 1u);
        wav_len[8] = make_wav(wav_file[8], 48000u, 2u, s2, 240u);
        choose(8u);
        assert(last_selected == 8u && !strcmp(last_choice, "SHUT8") && publishes == 1u);
        expect_pcm(48000u, 2u, s2, 240u);
        return 0;
    }

    if (!strcmp(test, "bad_wav")) {
        memcpy(wav_file[1], "JUNK", 4); /* keeps its length, fails the RIFF check */
        choose(1);
        assert(last_selected == 0u && !strcmp(last_off, "Off (retry)"));
        assert(publishes == 0u && queries == 0u && previews == 0u && clears == 0u);
        assert(file_closes == 1u && file_unbinds == 1u && service_closes == 0u);
        choose(2);
        assert(last_selected == 2u && !strcmp(last_choice, "SHUT2") && publishes == 1u);
        assert(queries == 1u && previews == 1u && clears == 0u);
        expect_pcm(48000u, 2u, s2, 240u);
        return 0;
    }
    if (!strcmp(test, "unavailable")) {
        srv_open_rc = FX_CAPABILITY;
        choose(2);
        assert(last_selected == 0u && !strcmp(last_off, "Off (retry)"));
        assert(publishes == 0u && queries == 0u && previews == 0u && clears == 0u);
        assert(file_closes == 1u && file_unbinds == 1u);
        return 0;
    }
    if (!strcmp(test, "publish_refused")) {
        srv_publish_rc = FX_STATE;
        choose(2);
        assert(publishes == 1u && clears == 1u && service_closes == 1u && file_closes == 1u);
        assert(queries == 0u && previews == 0u); /* no query or preview for a refused publish */
        assert(last_selected == 0u && !strcmp(last_off, "Off (retry)"));
        srv_publish_rc = FX_OK;
        choose(2);
        assert(last_selected == 2u && publishes == 2u && queries == 1u && previews == 1u);
        return 0;
    }
    if (!strcmp(test, "query_mismatch")) {
        /* Any inconsistent QUERY reply clears the sound and shows Off (retry), with no preview. */
        for (uint32_t k = 0; k < 6u; ++k) {
            reset_query();
            if (k == 0u) q_active = 0u;
            if (k == 1u) q_selected = 0u;
            if (k == 2u) q_reason = WAVS_FAILED;
            if (k == 3u) q_play = WAVS_AFTER_GAP;
            if (k == 4u) q_allowed = 0u;
            if (k == 5u) q_bytes = (uint32_t)sizeof(WavsStatus) - 4u;
            choose(2);
            assert(last_selected == 0u && !strcmp(last_off, "Off (retry)"));
            assert(publishes == k + 1u && queries == k + 1u && previews == 0u);
            assert(clears == k + 1u && service_closes == k + 1u && file_closes == k + 1u);
        }
        reset_query();
        choose(2);
        assert(last_selected == 2u && !strcmp(last_choice, "SHUT2"));
        assert(publishes == 7u && queries == 7u && previews == 1u && clears == 6u && service_closes == 6u);
        expect_pcm(48000u, 2u, s2, 240u);
        return 0;
    }
    if (!strcmp(test, "query_refused")) {
        srv_query_rc = FX_STATE;
        choose(2);
        assert(last_selected == 0u && !strcmp(last_off, "Off (retry)"));
        assert(publishes == 1u && queries == 1u && previews == 0u && clears == 1u && service_closes == 1u);
        srv_query_rc = FX_OK;
        choose(2);
        assert(last_selected == 2u && !strcmp(last_choice, "SHUT2"));
        assert(publishes == 2u && queries == 2u && previews == 1u && clears == 1u && service_closes == 1u);
        expect_pcm(48000u, 2u, s2, 240u);
        return 0;
    }
    if (!strcmp(test, "preview_refused")) {
        /* The sound is published and confirmed: a Port without audition keeps the selection. */
        srv_preview_rc = FX_CAPABILITY;
        choose(2);
        assert(last_selected == 2u && !strcmp(last_choice, "SHUT2"));
        assert(publishes == 1u && queries == 1u && previews == 1u && clears == 0u && service_closes == 0u);
        expect_pcm(48000u, 2u, s2, 240u);
        srv_preview_rc = FX_OK;
        choose(1);
        assert(last_selected == 1u && !strcmp(last_choice, "SHUT1"));
        assert(publishes == 2u && queries == 2u && previews == 2u && clears == 0u && service_closes == 0u);
        expect_pcm(24000u, 2u, s1, 32u);
        return 0;
    }
    if (!strcmp(test, "busy")) {
        /* FX_BUSY on the file bind, the publish, the query and the preview: the same request is
         * retried, and an entry with a pending reply submits nothing new. */
        poll_expect();
        const uint32_t seq = Q.sequence;
        assert(fenestra_module_entry(&api.base) == 0 && Q.sequence == seq);
        busy_bind = 1u; busy_publish = 1u; busy_query = 1u; busy_preview = 1u; busy_volume = 1u;
        FxZ63Menu2Event event = {ROW, 1, 2u, 0};
        response(FX_OK, 0, &event, sizeof(event));
        step();
        expect(FX_BIND_OPEN, 1, 0);
        assert(!strcmp((const char *)Q.data, "z63.file"));
        serve_idle();
        assert(!busy_bind && !busy_publish && !busy_query && !busy_preview && !busy_volume);
        assert(last_selected == 2u && !strcmp(last_choice, "SHUT2"));
        assert(publishes == 1u && queries == 1u && previews == 1u && clears == 0u && accepted == 1u);
        assert(file_opens == 1u && file_closes == 1u && file_unbinds == 1u && service_closes == 0u);
        assert(volume_sets == 1u && volume_gets == 1u && service_volume == 5u);
        expect_pcm(48000u, 2u, s2, 240u);
        return 0;
    }
    if (!strcmp(test, "retry_limit")) {
        /* Four FX_BUSY replies exhaust the three retries: load fails and shows Off (retry). */
        busy_bind = 4u;
        choose(2);
        assert(last_selected == 0u && !strcmp(last_off, "Off (retry)"));
        assert(publishes == 0u && queries == 0u && previews == 0u && file_opens == 0u && clears == 0u);
        busy_bind = 0u;
        choose(2);
        assert(last_selected == 2u && !strcmp(last_choice, "SHUT2"));
        assert(publishes == 1u && queries == 1u && previews == 1u && file_opens == 1u);
        return 0;
    }
    if (!strcmp(test, "close_error")) {
        /* A service close the platform rejects is a protocol error, as in the list plugins. */
        choose(2);
        assert(last_selected == 2u && publishes == 1u && queries == 1u && previews == 1u);
        begin_choose(0); /* Off: CLEAR, then close the service binding */
        serve_one();     /* CLEAR */
        expect(FX_BIND_CLOSE, SERVICE_TOKEN, 0);
        response(FX_STALE, 0, 0, 0);
        assert(fenestra_module_entry(&api.base) != 0);
        return 0;
    }
    if (!strcmp(test, "bad_data")) {
        /* Malformed WAV data: a data chunk shorter than one frame, and data before fmt. */
        put32(wav_file[1] + 40, 2u);
        choose(1);
        assert(last_selected == 0u && !strcmp(last_off, "Off (retry)"));
        assert(publishes == 0u && queries == 0u && previews == 0u && file_closes == 1u && file_unbinds == 1u);
        uint8_t *o = wav_file[1];
        memcpy(o, "RIFF", 4); put32(o + 4, 52u); memcpy(o + 8, "WAVE", 4);
        memcpy(o + 12, "data", 4); put32(o + 16, 16u);
        memset(o + 20, 0, 16u);
        memcpy(o + 36, "fmt ", 4); put32(o + 40, 16u); put16(o + 44, 1u); put16(o + 46, 2u);
        put32(o + 48, 48000u); put32(o + 52, 192000u); put16(o + 56, 4u); put16(o + 58, 16u);
        wav_len[1] = 60u;
        choose(1);
        assert(last_selected == 0u && !strcmp(last_off, "Off (retry)"));
        assert(publishes == 0u && queries == 0u && previews == 0u && file_closes == 2u && file_unbinds == 2u);
        choose(2);
        assert(last_selected == 2u && !strcmp(last_choice, "SHUT2") && !last_cut && publishes == 1u);
        assert(queries == 1u && previews == 1u);
        expect_pcm(48000u, 2u, s2, 240u);
        return 0;
    }
    if (!strcmp(test, "rates")) {
        /* 8 kHz mono, 44.1 kHz stereo and 96 kHz stereo all become 48 kHz stereo; the tail of the
         * last input interval is held, so the output length is ceil(frames * 48000 / rate). */
        static int16_t tone[2 * 960];
        for (uint32_t i = 0; i < 48u; ++i) tone[i] = (int16_t)((int32_t)i * 500 - 12000);
        wav_len[1] = make_wav(wav_file[1], 8000u, 1u, tone, 48u);
        choose(1);
        assert(last_selected == 1u && publishes == 1u && queries == 1u && previews == 1u);
        assert(got_pub.frame_count == 288u && got_pcm_bytes == 1152u);
        expect_pcm(8000u, 1u, tone, 48u);
        for (uint32_t i = 0; i < 441u; ++i) {
            tone[2u * i] = (int16_t)((int32_t)i * 37 - 4000);
            tone[2u * i + 1u] = (int16_t)(3000 - (int32_t)i * 11);
        }
        wav_len[2] = make_wav(wav_file[2], 44100u, 2u, tone, 441u);
        choose(2);
        assert(last_selected == 2u && publishes == 2u);
        assert(got_pub.frame_count == 480u && got_pcm_bytes == 1920u);
        expect_pcm(44100u, 2u, tone, 441u);
        for (uint32_t i = 0; i < 960u; ++i) {
            tone[2u * i] = (int16_t)((int32_t)i * 21 - 9000);
            tone[2u * i + 1u] = (int16_t)((int32_t)i * 7 - 3000);
        }
        wav_len[3] = make_wav(wav_file[3], 96000u, 2u, tone, 960u);
        choose(3);
        assert(last_selected == 3u && publishes == 3u);
        assert(got_pub.frame_count == 480u && got_pcm_bytes == 1920u);
        expect_pcm(96000u, 2u, tone, 960u);
        /* 8 kHz mono 2 frames becomes 12 frames (6 held). A 1-frame mono data chunk is only
         * 2 bytes, under the chunk guard, so it fails and clears the active sound; 96 kHz stereo
         * 1 frame stays at one frame, under the 8-byte publish minimum. */
        tone[0] = 1234; tone[1] = -2345;
        wav_len[1] = make_wav(wav_file[1], 8000u, 1u, tone, 2u);
        choose(1);
        assert(last_selected == 1u && publishes == 4u && got_pub.frame_count == 12u && got_pcm_bytes == 48u);
        expect_pcm(8000u, 1u, tone, 2u);
        wav_len[2] = make_wav(wav_file[2], 48000u, 1u, tone, 1u);
        choose(2);
        assert(last_selected == 0u && !strcmp(last_off, "Off (retry)") && publishes == 4u && clears == 1u);
        wav_len[2] = make_wav(wav_file[2], 96000u, 2u, tone, 1u);
        choose(2);
        assert(last_selected == 0u && !strcmp(last_off, "Off (retry)") && publishes == 4u && clears == 1u);
        return 0;
    }
    if (!strcmp(test, "truncated")) {
        /* A data chunk cut short inside a frame: complete frames before the cut count and the
         * partial frame is dropped (it used to spin the feed loop); audio under 8 bytes fails. */
        wav_len[1] = make_wav(wav_file[1], 48000u, 2u, s2, 101u);
        wav_len[1] = 44u + 402u; /* declares 404 bytes of data, 402 present */
        choose(1);
        assert(last_selected == 1u && !strcmp(last_choice, "SHUT1") && publishes == 1u);
        assert(got_pub.frame_count == 100u && got_pcm_bytes == 400u);
        expect_pcm(48000u, 2u, s2, 100u);
        wav_len[2] = make_wav(wav_file[2], 48000u, 2u, s2, 2u);
        wav_len[2] = 44u + 6u; /* declares 8 bytes of data, 6 present: one frame + 2 bytes */
        choose(2);
        assert(last_selected == 0u && !strcmp(last_off, "Off (retry)") && publishes == 1u && clears == 1u);
        wav_len[3] = make_wav(wav_file[3], 24000u, 2u, s1, 32u);
        wav_len[3] = 44u + 60u; /* 15 complete stereo frames out of 32 declared */
        choose(3);
        assert(last_selected == 3u && !strcmp(last_choice, "SHUT3") && publishes == 2u);
        assert(got_pub.frame_count == 30u && got_pcm_bytes == 120u);
        expect_pcm(24000u, 2u, s1, 15u);
        choose(0);
        assert(last_selected == 0u && !strcmp(last_off, "Off") && clears == 2u);
        /* A declared stereo data size that is not a multiple of 4 drops the odd byte and still
         * completes the resampled tail. */
        wav_len[1] = make_wav(wav_file[1], 24000u, 2u, s1, 2u);
        put32(wav_file[1] + 40, 9u); /* declares 9 data bytes, 8 present */
        choose(1);
        assert(last_selected == 1u && !strcmp(last_choice, "SHUT1") && publishes == 3u);
        assert(got_pub.frame_count == 4u && got_pcm_bytes == 16u);
        expect_pcm(24000u, 2u, s1, 2u);
        choose(0);
        assert(last_selected == 0u && !strcmp(last_off, "Off") && clears == 3u);
        wav_len[3] = make_wav(wav_file[3], 48000u, 1u, s3, 120u);
        choose(3);
        assert(last_selected == 3u && publishes == 4u);
        expect_pcm(48000u, 1u, s3, 120u);
        return 0;
    }
    if (!strcmp(test, "oversize")) {
        /* The 196,608-byte limit is exactly 49,152 stereo frames at 48 kHz and, after the held
         * tail, 8,192 mono frames at 8 kHz. One more frame is cut at the limit and the selected
         * choice carries the truncation mark; the other choices and Off do not. */
        static int16_t big[2 * 49153];
        for (uint32_t i = 0; i < 49153u; ++i) {
            big[2u * i] = (int16_t)((int32_t)(i % 600u) * 50 - 15000);
            big[2u * i + 1u] = (int16_t)(15000 - (int32_t)(i % 600u) * 50);
        }
        wav_len[1] = make_wav(wav_file[1], 48000u, 2u, big, 49152u);
        choose(1);
        assert(last_selected == 1u && !strcmp(last_choice, "SHUT1") && last_cut == 0u);
        assert(publishes == 1u && got_pub.frame_count == 49152u && got_pcm_bytes == FX_Z502_WAV_MAX_PCM_BYTES);
        expect_pcm(48000u, 2u, big, 49152u);
        wav_len[2] = make_wav(wav_file[2], 48000u, 2u, big, 49153u);
        choose(2);
        assert(last_selected == 2u && !strcmp(last_choice, "SHUT2") && last_cut == 1u);
        assert(publishes == 2u && got_pub.frame_count == 49152u && got_pcm_bytes == FX_Z502_WAV_MAX_PCM_BYTES);
        assert(got_pcm[0] == (uint8_t)(uint16_t)big[0] && got_pcm[1] == (uint8_t)((uint16_t)big[0] >> 8u));
        wav_len[3] = make_wav(wav_file[3], 8000u, 1u, big, 8192u);
        choose(3);
        assert(last_selected == 3u && !strcmp(last_choice, "SHUT3") && last_cut == 0u);
        assert(publishes == 3u && got_pub.frame_count == 49152u && got_pcm_bytes == FX_Z502_WAV_MAX_PCM_BYTES);
        expect_pcm(8000u, 1u, big, 8192u);
        wav_len[1] = make_wav(wav_file[1], 8000u, 1u, big, 8193u);
        choose(1);
        assert(last_selected == 1u && !strcmp(last_choice, "SHUT1") && last_cut == 1u);
        assert(publishes == 4u && got_pub.frame_count == 49152u && got_pcm_bytes == FX_Z502_WAV_MAX_PCM_BYTES);
        choose(0);
        assert(last_selected == 0u && !last_off_failed && !last_cut && clears == 1u);
        wav_len[2] = make_wav(wav_file[2], 48000u, 2u, s2, 240u);
        choose(2);
        assert(last_selected == 2u && !strcmp(last_choice, "SHUT2") && !last_cut && publishes == 5u);
        return 0;
    }
    if (!strcmp(test, "eight")) {
        for (uint32_t i = 5u; i <= 8u; ++i)
            wav_len[i] = make_wav(wav_file[i], 48000u, 2u, s2, 240u);
        for (uint32_t i = 5u; i <= 8u; ++i) {
            choose(i);
            assert(last_selected == i && !strcmp(last_choice, display_names[i - 1u]));
            assert(publishes == i - 4u && queries == i - 4u && previews == i - 4u);
            assert(!last_cut && last_off_failed == 0u && last_volume == 5u);
            expect_pcm(48000u, 2u, s2, 240u);
        }
        assert(volume_sets == 4u && volume_gets == 4u && service_volume == 5u);
        choose(8); /* the same eighth entry is already active */
        assert(publishes == 4u && last_selected == 8u && !strcmp(last_choice, "SHUT8"));
        choose(0);
        assert(last_selected == 0u && clears == 1u && service_closes == 1u && last_volume == 5u);
        return 0;
    }
    if (!strcmp(test, "volume")) {
        /* While Off the entry cycles the session choice locally without binding the camera service. */
        for (uint32_t want = 1u; want <= 5u; ++want) {
            choose(9u);
            assert(last_selected == 0u && last_volume == want && !last_off_failed);
        }
        choose(9u);
        assert(last_volume == 1u && volume_sets == 0u && volume_gets == 0u && publishes == 0u);
        for (uint32_t want = 2u; want <= 4u; ++want) {
            choose(9u);
            assert(last_volume == want && volume_sets == 0u);
        }
        /* Publishing sends that chosen level before PUBLISH, checks it with GET and previews once. */
        choose(2u);
        assert(last_selected == 2u && last_volume == 4u && publishes == 1u && queries == 1u &&
               previews == 1u && volume_sets == 1u && volume_gets == 1u && service_volume == 4u);
        expect_pcm(48000u, 2u, s2, 240u);
        /* Active changes are SET -> GET -> PREVIEW -> UPDATE and do not republish PCM. */
        choose(9u);
        assert(last_selected == 2u && last_volume == 5u && !last_off_failed && publishes == 1u &&
               queries == 1u && previews == 2u && volume_sets == 2u && volume_gets == 2u && service_volume == 5u);
        busy_volume = 2u;
        choose(9u);
        assert(!busy_volume && last_selected == 2u && last_volume == 1u && volume_sets == 3u &&
               volume_gets == 3u && service_volume == 1u && previews == 3u);
        /* A rejected live SET clears and closes the sound, restoring the Port's stock state. */
        srv_volume_rc = FX_STATE;
        choose(9u);
        assert(last_selected == 0u && last_off_failed && last_volume == 1u);
        assert(volume_sets == 3u && volume_gets == 3u && clears == 1u && service_closes == 1u &&
               publishes == 1u && previews == 3u);
        srv_volume_rc = FX_OK;
        choose(2u);
        assert(last_selected == 2u && last_volume == 1u && service_volume == 1u &&
               publishes == 2u && volume_sets == 4u && volume_gets == 4u && previews == 4u);
        /* A GET that disagrees with SET is rolled back to the confirmed level, not shown as active. */
        volume_get_wrong = 1u;
        choose(9u);
        assert(!volume_get_wrong && last_selected == 2u && last_volume == 101u && !last_off_failed);
        assert(publishes == 2u && queries == 2u && previews == 4u && volume_sets == 6u && volume_gets == 5u &&
               service_volume == 1u && clears == 1u);
        choose(9u);
        assert(last_selected == 2u && last_volume == 2u && !last_off_failed && service_volume == 2u &&
               volume_sets == 7u && volume_gets == 6u && previews == 5u);
        choose(0u);
        assert(last_selected == 0u && last_volume == 2u && clears == 2u && service_closes == 2u);
        return 0;
    }
    if (!strcmp(test, "silent_sound")) {
        /* 1) Turn ON E-shutter sound without custom WAV: binds service, enables silent sound, previews. */
        toggle_silent(1u);
        assert(service_silent_sound == 1u && silent_sets == 1u && silent_gets == 1u && previews == 1u);
        assert(last_silent_val == 1u && !last_silent_failed && silent_updates == 1u && service_closes == 0u);
        /* 2) Select a custom WAV while E-shutter sound is ON: reuses open binding. */
        choose(2u);
        assert(publishes == 1u && queries == 1u && previews == 2u && last_selected == 2u && service_closes == 0u);
        /* 3) Turn custom WAV Off: clears custom slots, keeps service open because E-shutter sound is ON. */
        choose(0u);
        assert(last_selected == 0u && clears == 1u && service_closes == 0u && service_silent_sound == 1u);
        /* 4) Turn E-shutter sound Off: disables silent sound and closes service cleanly. */
        toggle_silent(0u);
        assert(service_silent_sound == 0u && silent_sets == 2u && silent_gets == 2u);
        assert(last_silent_val == 0u && !last_silent_failed && service_closes == 1u);
        /* 5) Readback mismatch rolls back UI to Off (retry) and closes unused service. */
        silent_get_wrong = 1u;
        toggle_silent(1u);
        assert(last_silent_val == 0u && last_silent_failed == 1u && service_closes == 2u);
        /* 6) Retry succeeds cleanly. */
        toggle_silent(1u);
        assert(last_silent_val == 1u && !last_silent_failed && service_silent_sound == 1u);
        return 0;
    }
    if (!strcmp(test, "stopping")) {
        choose(2); /* service bound, sound published, queried and previewed */
        assert(publishes == 1u && queries == 1u && previews == 1u);
        begin_choose(3);
        expect(FX_BIND_OPEN, 1, 0); /* z63.file */
        serve_one();                /* FILE_OPEN */
        serve_one();                /* first FILE_READ now pending */
        ex.reply = (FxServiceReply){0};
        api.event = FX_EVENT_STOP;
        step();
        expect(FX_BIND_CLOSE, SERVICE_TOKEN, 0);
        step();
        expect(FX_BIND_CLOSE, FILE_TOKEN, 0);
        step();
        expect(FX_BIND_CLOSE, CFG_TOKEN, 0);
        step();
        expect(FX_BIND_CLOSE, MENU_TOKEN, 0);
        step_any();
        assert(Q.operation == FX_S_EVENT && Q.arg[0] == 0u && Q.bytes == 0u);
        return 0;
    }

    /* cycle: 24 kHz stereo -> 48 kHz stereo; 48 kHz stereo; 48 kHz mono; Off; missing file; retry.
     * Every accepted publish is followed by one QUERY and one PREVIEW before the list update. */
    choose(1);
    assert(publishes == 1u && queries == 1u && previews == 1u && !last_cut);
    assert(last_selected == 1u && !strcmp(last_choice, "SHUT1") && !strcmp(last_off, "Off"));
    expect_pcm(24000u, 2u, s1, 32u);
    assert(file_opens == 1u && file_closes == 1u && file_unbinds == 1u);
    choose(2);
    assert(publishes == 2u && queries == 2u && previews == 2u && !last_cut);
    assert(last_selected == 2u && !strcmp(last_choice, "SHUT2"));
    expect_pcm(48000u, 2u, s2, 240u);
    assert(service_closes == 0u); /* the same binding is reused for the second PUBLISH */
    choose(3);
    assert(publishes == 3u && queries == 3u && previews == 3u);
    assert(last_selected == 3u && !strcmp(last_choice, "SHUT3"));
    expect_pcm(48000u, 1u, s3, 120u);
    choose(3); /* choosing the active entry again is not a new publish */
    assert(publishes == 3u && queries == 3u && previews == 3u);
    assert(last_selected == 3u && !strcmp(last_choice, "SHUT3"));
    choose(0);
    assert(last_selected == 0u && !strcmp(last_off, "Off") && clears == 1u && service_closes == 1u);
    assert(publishes == 3u && queries == 3u && previews == 3u);
    choose(4); /* missing file: file close and unbind, then Off (retry) */
    assert(last_selected == 0u && !strcmp(last_off, "Off (retry)") && publishes == 3u);
    assert(queries == 3u && previews == 3u);
    assert(file_opens == 4u && file_closes == 3u && file_unbinds == 4u);
    /* A missing file while a sound is active also clears that sound. */
    choose(2);
    assert(publishes == 4u && queries == 4u && previews == 4u && last_selected == 2u);
    choose(4);
    assert(last_selected == 0u && !strcmp(last_off, "Off (retry)") && previews == 4u);
    assert(clears == 2u && service_closes == 2u);
    choose(1);
    assert(publishes == 5u && queries == 5u && previews == 5u);
    assert(last_selected == 1u && !strcmp(last_choice, "SHUT1"));
    return 0;
}
