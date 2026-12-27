/* Nikon Z50II video recording start/stop beep plugin (recbeep.wlm).
 * Uses camera.video.rec_beep v1 (Slot 21) and z63.menu v2 list control.
 * Default OFF on every boot; session-only; closes service binding when OFF or stopping. */
#include "fenestra_sdk.h"
#include "port_menu.h"
#include "port_rec_beep.h"
#include <stddef.h>
#include <stdint.h>

#define RB_ITEMS 7u
#define RB_ITEM_OFF        0u
#define RB_ITEM_BOTH       1u
#define RB_ITEM_START_ONLY 2u
#define RB_ITEM_STOP_ONLY  3u
#define RB_ITEM_TONE       4u
#define RB_ITEM_VOLUME     5u
#define RB_ITEM_PREVIEW    6u

_Static_assert(RB_ITEMS <= FX_Z63_MENU2_LIST_CHUNK, "rec_beep list fits one chunk");

enum Phase {
    PH_MENU = 0u,
    PH_REGISTER,
    PH_UPDATE,
    PH_POLL,
    PH_SRV_OPEN,
    PH_SRV_CONFIG,
    PH_SRV_PREVIEW,
    PH_SRV_CLEAR,
    PH_SRV_CLOSE
};

static struct {
    FxSdkClient client;
    enum Phase phase;
    uint64_t menu, service;
    uint32_t owner, generation, row, retries, stopping;
    uint32_t mode, tone, volume;
    uint32_t want_mode, want_tone, want_volume;
    uint32_t want_preview, preview_kind, next_preview_kind;
    uint32_t failed, temp_close;
} st = {
    .volume = FX_Z502_REC_BEEP_VOL_DEFAULT,
    .want_volume = FX_Z502_REC_BEEP_VOL_DEFAULT
};

static const char k_row_id[] = "z502_recbeep";
static const uint16_t k_title_zh[FX_Z63_MENU2_TEXT_UTF16] = u"录像提示音";
static const uint16_t k_title_en[FX_Z63_MENU2_TEXT_UTF16] = u"Video rec beep";
static const uint16_t k_help_zh[FX_Z63_MENU2_HELP_UTF16] = u"开始/停止录像提示音，仅当前会话生效";
static const uint16_t k_help_en[FX_Z63_MENU2_HELP_UTF16] = u"Start/stop rec chimes (session only)";

static const uint16_t k_mode_labels[4][FX_Z63_MENU2_LIST_LABEL_UTF16 - 2u] = {
    [FX_Z502_REC_BEEP_OFF]        = u"关闭",
    [FX_Z502_REC_BEEP_BOTH]       = u"开始 + 停止",
    [FX_Z502_REC_BEEP_START_ONLY] = u"仅开始提示音",
    [FX_Z502_REC_BEEP_STOP_ONLY]  = u"仅停止提示音",
};
static const uint16_t k_off_failed[FX_Z63_MENU2_LIST_LABEL_UTF16 - 2u] = u"关闭 (重试)";

static const uint16_t k_tone_labels[3][FX_Z63_MENU2_LIST_LABEL_UTF16] = {
    [FX_Z502_REC_BEEP_TONE_CLASSIC] = u"  音色: 经典 (高/双低)",
    [FX_Z502_REC_BEEP_TONE_DOUBLE]  = u"  音色: 双音 (升/降)",
    [FX_Z502_REC_BEEP_TONE_SINGLE]  = u"  音色: 单音 (高/低)",
};

static const uint16_t k_vol_labels[3][FX_Z63_MENU2_LIST_LABEL_UTF16] = {
    u"  音量: 1级 (轻)",
    u"  音量: 2级 (中)",
    u"  音量: 3级 (响)",
};

static const uint16_t k_preview_labels[2][FX_Z63_MENU2_LIST_LABEL_UTF16] = {
    [FX_Z502_REC_BEEP_PREVIEW_START] = u"  试听: 开始音",
    [FX_Z502_REC_BEEP_PREVIEW_STOP]  = u"  试听: 停止音",
};

static void copy_mem(void *dst, const void *src, size_t n) {
    uint8_t *d = dst;
    const uint8_t *s = src;
    for (size_t i = 0u; i < n; ++i) d[i] = s[i];
}

static FxResult menu_call(const FxServiceModule *api, uint32_t cmd,
                          const void *data, uint32_t bytes) {
    return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.menu,
                           (FX_Z63_MENU2_VERSION << 8) | cmd, 0u, data, bytes);
}

static FxResult submit_list_update(const FxServiceModule *api) {
    FxZ63Menu2ListChunk chunk = {0};
    chunk.handle = st.row;
    chunk.count = chunk.total = RB_ITEMS;
    chunk.selected = st.mode;
    for (uint32_t i = 0u; i < 4u; ++i) {
        chunk.labels[i][0] = i == st.mode ? (uint16_t)'*' : (uint16_t)' ';
        chunk.labels[i][1] = (uint16_t)' ';
        if (i == 0u && st.failed)
            copy_mem(chunk.labels[i] + 2u, k_off_failed, sizeof(k_off_failed));
        else
            copy_mem(chunk.labels[i] + 2u, k_mode_labels[i], sizeof(k_mode_labels[i]));
    }
    const uint32_t tone = st.tone <= FX_Z502_REC_BEEP_TONE_SINGLE ? st.tone : 0u;
    const uint32_t vol = (st.volume >= FX_Z502_REC_BEEP_VOL_MIN && st.volume <= FX_Z502_REC_BEEP_VOL_MAX)
                         ? st.volume : FX_Z502_REC_BEEP_VOL_DEFAULT;
    const uint32_t pkind = st.next_preview_kind ? 1u : 0u;
    copy_mem(chunk.labels[RB_ITEM_TONE], k_tone_labels[tone], sizeof(k_tone_labels[tone]));
    copy_mem(chunk.labels[RB_ITEM_VOLUME], k_vol_labels[vol - 1u], sizeof(k_vol_labels[vol - 1u]));
    copy_mem(chunk.labels[RB_ITEM_PREVIEW], k_preview_labels[pkind], sizeof(k_preview_labels[pkind]));
    return menu_call(api, FX_Z63_MENU2_LIST_SET, &chunk, sizeof(chunk));
}

static FxResult submit(const FxServiceModule *api) {
    switch (st.phase) {
    case PH_MENU:
        return fx_sdk_open(&st.client, api, FX_Z63_MENU_BINDING, FX_Z63_MENU_VERSION);
    case PH_REGISTER: {
        FxZ63Menu2Row row = {0};
        row.size = sizeof(row);
        row.version = FX_Z63_MENU2_VERSION;
        row.place = FX_Z63_MENU_PLACE_CAT_VIDEO;
        row.control = FX_Z63_MENU2_CONTROL_LIST;
        row.order = 20u;
        row.visible = row.enabled = 1u;
        copy_mem(row.id, k_row_id, sizeof(k_row_id));
        copy_mem(row.title_zh, k_title_zh, sizeof(k_title_zh));
        copy_mem(row.title_en, k_title_en, sizeof(k_title_en));
        copy_mem(row.help_zh, k_help_zh, sizeof(k_help_zh));
        copy_mem(row.help_en, k_help_en, sizeof(k_help_en));
        return menu_call(api, FX_Z63_MENU2_REGISTER, &row, sizeof(row));
    }
    case PH_UPDATE:
        return submit_list_update(api);
    case PH_POLL: {
        FxZ63MenuHandle h = {st.row, 0u};
        return menu_call(api, FX_Z63_MENU2_EVENT, &h, sizeof(h));
    }
    case PH_SRV_OPEN:
        return fx_sdk_open(&st.client, api, FX_Z502_REC_BEEP_BINDING, FX_Z502_REC_BEEP_VERSION);
    case PH_SRV_CONFIG: {
        FxZ502RecBeepConfig cfg = {st.want_mode, st.want_tone, st.want_volume, 0u};
        return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.service,
                               FX_Z502_REC_BEEP_OP_CONFIG_SET, 0u, &cfg, sizeof(cfg));
    }
    case PH_SRV_PREVIEW: {
        FxZ502RecBeepPreview p = {st.preview_kind, 0u};
        return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.service,
                               FX_Z502_REC_BEEP_OP_PREVIEW, 0u, &p, sizeof(p));
    }
    case PH_SRV_CLEAR:
        return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.service,
                               FX_Z502_REC_BEEP_OP_CLEAR, 0u, 0, 0u);
    case PH_SRV_CLOSE:
        return fx_sdk_platform(&st.client, api, FX_BIND_CLOSE, st.service, 0u, 0u, 0, 0u);
    }
    return FX_STATE;
}

static void rollback(void) {
    st.mode = st.want_mode = FX_Z502_REC_BEEP_OFF;
    st.want_preview = 0u;
    st.temp_close = 0u;
    st.failed = 1u;
    st.phase = st.service ? PH_SRV_CLOSE : PH_UPDATE;
}

static int handle_menu_event(const FxServiceReply *reply) {
    FxZ63Menu2Event ev;
    if (reply->bytes != sizeof(ev)) return 0;
    copy_mem(&ev, reply->data, sizeof(ev));
    if (ev.handle != st.row || ev.reserved || ev.event != 1u || ev.value >= RB_ITEMS)
        return 0;
    st.failed = 0u;
    st.want_mode = st.mode;
    st.want_tone = st.tone;
    st.want_volume = st.volume;
    st.want_preview = 0u;
    st.temp_close = 0u;
    if (ev.value == RB_ITEM_OFF) {
        st.want_mode = FX_Z502_REC_BEEP_OFF;
        if (!st.service) {
            st.mode = FX_Z502_REC_BEEP_OFF;
            st.phase = PH_UPDATE;
        } else {
            st.phase = PH_SRV_CLEAR;
        }
        return 1;
    }
    if (ev.value <= RB_ITEM_STOP_ONLY) {
        st.want_mode = ev.value;
        st.want_preview = 1u;
        st.preview_kind = (ev.value == FX_Z502_REC_BEEP_STOP_ONLY)
                          ? FX_Z502_REC_BEEP_PREVIEW_STOP : FX_Z502_REC_BEEP_PREVIEW_START;
    } else if (ev.value == RB_ITEM_TONE) {
        st.want_tone = (st.tone + 1u) % 3u;
        st.want_preview = 1u;
        st.preview_kind = FX_Z502_REC_BEEP_PREVIEW_START;
        if (st.mode == FX_Z502_REC_BEEP_OFF) st.temp_close = 1u;
    } else if (ev.value == RB_ITEM_VOLUME) {
        st.want_volume = st.volume >= FX_Z502_REC_BEEP_VOL_MAX
                         ? FX_Z502_REC_BEEP_VOL_MIN : st.volume + 1u;
        st.want_preview = 1u;
        st.preview_kind = FX_Z502_REC_BEEP_PREVIEW_START;
        if (st.mode == FX_Z502_REC_BEEP_OFF) st.temp_close = 1u;
    } else {
        st.want_preview = 1u;
        st.preview_kind = st.next_preview_kind;
        st.next_preview_kind ^= 1u;
        if (st.mode == FX_Z502_REC_BEEP_OFF) st.temp_close = 1u;
    }
    st.phase = st.service ? PH_SRV_CONFIG : PH_SRV_OPEN;
    return 1;
}

static int consume(const FxServiceReply *reply) {
    if (reply->result == FX_BUSY && st.retries++ < 3u) return 1;
    st.retries = 0u;
    if (st.phase == PH_POLL && reply->result == FX_EMPTY) return 1;
    if (reply->result != FX_OK) {
        if (st.phase == PH_SRV_OPEN || st.phase == PH_SRV_CONFIG ||
            st.phase == PH_SRV_PREVIEW || st.phase == PH_SRV_CLEAR) {
            rollback();
            return 1;
        }
        return 0;
    }
    switch (st.phase) {
    case PH_MENU:
        if (!reply->value[0]) return 0;
        st.menu = reply->value[0];
        st.phase = PH_REGISTER;
        return 1;
    case PH_REGISTER:
        if (!reply->value[0] || reply->value[0] > UINT32_MAX) return 0;
        st.row = (uint32_t)reply->value[0];
        st.phase = PH_UPDATE;
        return 1;
    case PH_UPDATE:
        st.phase = PH_POLL;
        return 1;
    case PH_POLL:
        return handle_menu_event(reply);
    case PH_SRV_OPEN:
        if (!reply->value[0]) { rollback(); return 1; }
        st.service = reply->value[0];
        st.phase = PH_SRV_CONFIG;
        return 1;
    case PH_SRV_CONFIG: {
        FxZ502RecBeepStatus status;
        if (reply->bytes != sizeof(status)) { rollback(); return 1; }
        copy_mem(&status, reply->data, sizeof(status));
        if (!status.ready || status.reserved ||
            status.mode != st.want_mode || status.tone != st.want_tone ||
            status.volume != st.want_volume) {
            rollback();
            return 1;
        }
        st.mode = status.mode;
        st.tone = status.tone;
        st.volume = status.volume;
        if (st.want_preview) {
            st.want_preview = 0u;
            st.phase = PH_SRV_PREVIEW;
        } else if (st.temp_close) {
            st.temp_close = 0u;
            st.phase = PH_SRV_CLOSE;
        } else {
            st.phase = PH_UPDATE;
        }
        return 1;
    }
    case PH_SRV_PREVIEW:
        if (st.temp_close) {
            st.temp_close = 0u;
            st.phase = PH_SRV_CLOSE;
        } else {
            st.phase = PH_UPDATE;
        }
        return 1;
    case PH_SRV_CLEAR:
        st.mode = FX_Z502_REC_BEEP_OFF;
        st.phase = PH_SRV_CLOSE;
        return 1;
    case PH_SRV_CLOSE:
        st.service = 0u;
        st.phase = PH_UPDATE;
        return 1;
    }
    return 0;
}

static FxResult stop(const FxServiceModule *api) {
    st.stopping = 1u;
    st.client.pending = 0u;
    uint64_t handle = st.service ? st.service : st.menu;
    if (!handle) return fx_sdk_submit(&st.client, api, FX_S_EVENT, 0u, 0u, 0u);
    if (st.service) st.service = 0u;
    else st.menu = 0u;
    return fx_sdk_platform(&st.client, api, FX_BIND_CLOSE, handle, 0u, 0u, 0, 0u);
}

int fenestra_module_entry(const FxModuleServices *base) {
    if (!base || base->bytes != sizeof(FxServiceModule) || base->abi != FX_ABI) return 1;
    const FxServiceModule *api = (const FxServiceModule *)base;
    if (!api->exchange || api->service_abi != FX_SERVICE_ABI || !api->owner || !api->generation)
        return 2;
    if (!st.owner) {
        st.owner = api->owner;
        st.generation = api->generation;
    }
    if (api->owner != st.owner || api->generation != st.generation) return 3;
    if (api->event == FX_EVENT_STOP || st.stopping) return stop(api) == FX_OK ? 0 : 4;
    if (st.client.pending) {
        FxServiceReply reply;
        FxResult rc = fx_sdk_take(&st.client, api, &reply);
        if (rc == FX_BUSY) return 0;
        if (rc != FX_OK || !consume(&reply)) return 5;
    }
    return submit(api) == FX_OK ? 0 : 6;
}
