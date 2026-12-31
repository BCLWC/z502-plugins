/* Menu and requests. One request for each call of the entry, the answer comes with the next call.
 * Fast: the recipe becomes settings of the camera's colour hardware (grade_fit.h). Exact: a table for each pixel, which is
 * computed piece by piece while it is sent, so there is no copy of it here. That is about photos. Live view has the
 * settings in both modes: for exact photos it gets its own, before the table, so that a choice is seen at once.
 * The menu is a page of its own: the filters are one level further down, and the rows beside them say what is going on.
 * The recipes are also in a third row of the photo i menu, if the Port has it. It is asked between the other requests
 * and does nothing by itself: a choice there is the same as one in the menu. So is one with the Picture Control button on
 * the shooting screen, if the user wants that.
 * What the user has set beside the filter is kept on the card. It is read before the list, at the start. */
#include "fenestra_sdk.h"
#include "port_color_lut.h"
#include "port_menu.h"
#include "port_imenu_row.h"
#include "cube.h"
#include "recipes.h"
#include "grade_fit.h"
#include "log.h"
#include "../../common/cfg.h"

#define SETTINGS "COLORLUT.CFG"
#define FOLDER "LUTS\\"
enum { ROW_MS = 60, ROW_AGAIN_MS = 1000, LOOK_MS = 250, WATCH_MS = 1000, LOG_MS = 250, QUIET_MS = 3000 };     /* QUIET: nothing is written while photos are taken */
enum { TRIES = 80, FILE_BYTES_MAX = 16u << 20, TEXT_BYTES_MAX = 64u << 10, NONE = UINT32_MAX };
enum { LOG_FILES = 999, SAVE_TRIES = 3 };
enum { SETTLE_MS = 500 };                   /* settings are written this long after the last change: the camera may be switched off soon */
enum { STRENGTHS = 4, REMEMBERS = 1u, IS_NEUTRAL = 2u, MODE_AT = 2u, MODES = 3u, HAS_BUTTON = 16u, WEAKER_AT = 8u };     /* the first word of the settings */
enum { ON_NEUTRAL = 2u };                   /* flag of BEGIN, COLOR_LUT_NEUTRAL in newer SDKs. An older Port refuses it, and it is left out */
enum { FOR_BUTTON = 4u };                  /* operation of the row, FX_IMENU_ROW_BUTTON in newer SDKs, with a word: 1 or 0. An older Port refuses it */
/* The recipe list is read by itself right after the start, and again after a while if the card was not ready. The filter of
 * last time follows: photos have it only then, so the menu, where nobody is yet, is asked less often meanwhile. */
enum { START_MS = 2000, START_TRIES = 4, RECALL_LOOK_MS = 750 };
/* The settings of a recipe are small. They are kept, and made for all recipes while there is nothing else to do, those
 * beside the one in use first: then a choice needs neither the card nor the computation. READY_NEAR: how long it goes on
 * without a pause after the user was on the third row. */
enum { READY_START_MS = 10000, READY_PAUSE_MS = 400, READY_LOOK_MS = 300, READY_FIT_LOOK_MS = 1500, READY_NEAR_MS = 5000 };
enum Ready { NOT_READY_YET, IS_READY, CANNOT };
#define ALREADY_THERE 0x80000002u           /* the camera's answer when a new file has the name of an old one */
typedef uint16_t Text[FX_Z63_MENU2_LIST_LABEL_UTF16];
_Static_assert((int)RECIPE_NAME + 2 <= (int)FX_Z63_MENU2_LIST_LABEL_UTF16, "marker and name fit the label");
_Static_assert(RECIPE_MAX + 1 <= FX_Z63_MENU2_LIST_MAX, "all filters fit the list");
_Static_assert(RECIPE_MAX + 1 <= (int)FX_IMENU_ROW_MAX && (int)FX_Z63_MENU2_LIST_LABEL_UTF16 <= (int)FX_IMENU_ROW_NAME, "and the i menu");
_Static_assert((int)LUT_MAX_GRID == (int)COLOR_LUT_GRID_MAX, "grid");

/* The rows of the page in their order, after the one that opens it. A choice is one of these, or a filter: 0 is Off. */
enum Row { PAGE, FILTER, MODE, LIVE_VIEW, STRENGTH, NEUTRAL, REMEMBER, BUTTON, LOAD, STATE, PHOTOS, LAST, LOG_ROW, ROWS };
enum { CHOICE = 1000u };
static const uint8_t asked_rows[] = {FILTER, MODE, LIVE_VIEW, STRENGTH, NEUTRAL, REMEMBER, BUTTON, LOAD, LOG_ROW};     /* the others are only read */
enum { ASKED = sizeof(asked_rows), ALWAYS = 3 };        /* the first ones are asked at each look while a recipe loads, one of the rest in turn */

enum { NOT_AS_SHOWN = 2, OUTDATED = RECIPE_MAX + 1, FOREIGN };
enum Phase { MENU, REGISTER, LIST, SHOW, POLL, FILES, OPEN, READ, CLOSE, FILES_DONE,
             SERVICE, FIT, BEGIN, CHUNK, COMMIT, LIVE, QUERY, SERVICE_DONE, RESTORE,
             LOG, SAVE_BIND, SAVE_OPEN, SAVE_WRITE, SAVE_CLOSE, SAVE_DONE };
enum Job { IDLE, TEXT, RECIPE, WATCH, LOGGING, MAKING, SHOWING, KEEPING };      /* MAKING: a recipe ready for later. SHOWING: the one in use, for live view alone.
                                                                             * KEEPING: the settings */
enum Blind { NOT_BLIND, THIS_TIME, FOR_GOOD };   /* the camera did not take the settings beside a table. Tried again with the next choice, or a new list */
enum View { VIEW_FINE, VIEW_BUSY, VIEW_MISSING, VIEW_FAILED, VIEW_ENDING };
enum LogView { LOG_FINE, LOG_GONE, LOG_MISSING, LOG_FAILED, LOG_CARD, LOG_FULL };
enum Rowing { NOT_ROWING, ROW_BIND, ROW_LIST, ROW_ASK, ROW_BUTTON, ROW_CLOSE };
enum Note { FINE, NO_LIST, LIST_LINE, NO_CUBE, CUBE_LINE, CUBE_KIND, CUBE_SHORT, CARD, BUSY, MEMORY, NOT_READY, SWITCHED_OFF, FAILED };

static struct {
    FxSdkClient client;
    enum Phase phase;
    enum Job job;
    enum Note note;
    uint64_t menu, files, file, service, card, out;
    uint32_t owner, generation, stopping, tries;
    uint32_t row[ROWS], row_no, list_at;    /* handles; row_no: the one that is registered or sent */
    uint32_t want, to;                      /* the last choice, or NONE; to: what a switch was set to */
    uint32_t polled, turn;                  /* the row that is asked for a choice, in asked_rows; whose turn it is of those after ALWAYS */
    FxZ63Menu2Update menu_has[ROWS];            /* what the menu shows */
    uint32_t active, chosen, failed;        /* recipe + 1, 0: none */
    uint32_t number, read, slot, sent, crc, status_known;
    uint64_t now, looked, watched;          /* ms */
    uint32_t looking;                       /* asks for a choice while a recipe is loading */
    uint32_t old_list, ignored;             /* choices up to the next FX_EMPTY were made on the list before */
    uint32_t reopened;
    uint32_t live;                          /* the recipe in live view too */
    uint32_t previewed;                     /* recipe + 1: the camera has it for live view alone. OUTDATED: not as strong as it should be now,
                                             * FOREIGN: photos have got another one since */
    uint32_t showing;                       /* what is being made or sent is for live view alone */
    uint32_t fresh;                         /* BEGIN comes next, and prepare() before it */
    uint32_t fast, no_hardware, floats;     /* fast: wanted; the others say whether it is possible */
    uint32_t live_set;                      /* the user or the list has said something about live view */
    uint32_t graded;                        /* what is being sent is a grade */
    uint32_t fitting;                       /* s.fit has begun */
    uint32_t interrupted;                   /* the recipe that was loading when the mode was changed */
    uint32_t held;                          /* the camera has live view with a recipe */
    enum View view;                         /* why it is off */
    enum Blind blind;
    uint32_t weaker, neutral, remember;     /* what the user has set. weaker: 0 is all of the recipe, 3 a quarter */
    uint32_t mode;                          /* the one that the user chose last, as in Recipes. 0: never did. Not the one that memory was left for */
    uint32_t no_neutral;                    /* the camera cannot */
    uint32_t button, no_button, has_button; /* the Picture Control button changes the filter: wanted; it cannot; what the Port knows, NONE: maybe nothing */
    uint32_t last;                          /* the filter that was chosen last, as a hash of its name. 0: Off */
    uint32_t settled;                       /* the settings were read, or need not be */
    uint32_t kept[2], unkept, keep_tries, not_kept;     /* what the card has; to be written; it could not be */
    uint64_t changed, shot;                 /* ms: the last change of them, and the last time that a photo was seen */
    uint32_t loaded;                        /* the camera has something of a recipe, also a part of one */
    uint32_t log, logging;                  /* wanted; the camera records */
    uint32_t from;                          /* the next entry to ask for */
    uint64_t asked, grown;                  /* ms: the last time, and the last time that there was something */
    enum LogView log_view, wrong;           /* why it is off; what went wrong while saving */
    uint64_t started;                       /* ms: the start, then the last time that the list was read by itself */
    uint32_t begun;                         /* how often that was */
    uint32_t recalled;                      /* the filter of last time is being loaded, and the user has not chosen anything */
    uint32_t save_tries, no_card, mark;     /* mark: begin with the UTF-8 mark */
    uint32_t saves;                         /* the number of the last log file that is known */
    uint64_t imenu, rowed;                  /* the row of the i menu, and ms: its last answer */
    enum Rowing rowing;                     /* this request is one for the row. phase and job stay as they are */
    uint32_t no_row, row_shown, row_at, row_turn;
    uint32_t log_turn;                      /* the log has just had its turn */
    uint32_t near_turn;                     /* the row has just had its turn while the user is on it */
    uint32_t lists, row_lists;              /* the number of the recipe list, and of the one in the i menu */
    enum Note row_note;                     /* what it says about "Off" */
    uint32_t row_number;
    LutLog lines;
    struct { FxFileRequest file; char text[FX_SERVICE_BYTES - sizeof(FxFileRequest)]; } write;
    ColorLutStatus status;
    char cube_name[2][RECIPE_FILE];         /* what cube[] holds */
    Recipes recipes;
    LutParser parser;
    LutBake bake;
    ColorLutChunk chunk;
    GradeFit fit;
    LutRaw cube[2];
    uint32_t making;                        /* recipe + 1 */
    uint64_t made, on_row;                  /* ms: the last time that one was made ready, and that the user was on the third row */
    uint8_t ready[RECIPE_MAX];              /* enum Ready */
    ColorLutGrade grade[RECIPE_MAX];
} s;

static void copy(void *to, const void *from, size_t n) {
    for (size_t i = 0; i < n; ++i) ((uint8_t *)to)[i] = ((const uint8_t *)from)[i];
}

static int same(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

/* ---- list ---- */
static uint32_t add(Text t, uint32_t at, const char *text) {
    while (*text && at + 1u < FX_Z63_MENU2_LIST_LABEL_UTF16) t[at++] = (uint8_t)*text++;
    return at;
}

static uint32_t add_number(Text t, uint32_t at, uint32_t v) {
    char digits[11];
    uint32_t n = 10u;
    digits[n] = 0;
    do digits[--n] = (char)('0' + v % 10u); while (v /= 10u);
    return add(t, at, digits + n);
}

static uint32_t rows(void) { return 1u + s.recipes.count; }

static int hardware(void) { return s.floats && !s.no_hardware; }
static int fast(void) { return s.fast && hardware(); }
/* costs nothing, so it is on unless somebody said otherwise */
static void live_as_usual(void) {
    if (hardware() && s.live_set && s.view != VIEW_MISSING) return;
    s.live = hardware() ? 1u : 0u;
    s.view = s.live ? VIEW_FINE : VIEW_MISSING;
}

static void off_row(Text t) {
    static const char *const text[] = {"Off", "Off (no RECIPES.TXT)", "Off (list line ", "Off (no cube file)", "Off (cube line ",
        "Off (cube not usable)", "Off (cube too short)", "Off (card error)", "Off (camera busy)", "Off (no memory)",
        "Off (not installed)", "Off (switched off)", "Off (failed)"};
    uint32_t at = add(t, 2u, text[s.note]);
    if (s.note == LIST_LINE || s.note == CUBE_LINE) add(t, add_number(t, at, s.number), ")");
}

static void filter_label(uint32_t i, Text t) {
    const uint32_t busy = s.phase == LIST && s.job == RECIPE ? s.chosen : 0u;
    t[0] = i == s.active ? '*' : ' ';
    t[1] = ' ';
    if (!i) { off_row(t); return; }
    if (i == busy) t[0] = '~';
    else if (i == s.failed && i != s.active) t[0] = '!';         /* the one in use keeps its mark */
    copy(t + 2, s.recipes.item[i - 1u].name, sizeof(s.recipes.item[0].name));
}

/* ---- the other rows ---- */
static void filter_text(Text t) {
    const uint32_t i = s.job == RECIPE ? s.chosen : s.active;
    if (i) copy(t, s.recipes.item[i - 1u].name, sizeof(s.recipes.item[0].name));
    else add(t, 0u, "Off");
}

static void state_text(Text t) {
    if (s.job == RECIPE) { add(t, 0u, "loading"); return; }
    if (s.note == FINE) { add(t, 0u, s.active ? "in use" : s.recipes.count ? "ready" : "no list yet"); return; }
    Text off = {0};
    off_row(off);                               /* what it says between the brackets */
    for (uint32_t i = 0, k = sizeof("  Off (") - 1u; off[k] && off[k] != ')'; ++i, ++k) t[i] = off[k];
}

static void photos_text(Text t) {
    if (!s.status_known) { add(t, 0u, "-"); return; }
    const uint32_t at = add_number(t, add(t, add_number(t, 0u, s.status.applied), " / "), s.status.skipped);
    /* no memory for the cache: correct, but each picture takes much longer */
    if (s.active && !s.status.cache_bytes && s.status.active_grid != COLOR_LUT_GRID_GRADE) add(t, at, ", slow");
}

/* what is needed to find out why pictures stay as they are */
static void last_text(Text t) {
    static const char *const why[] = {"", "unreadable", "format ", "size ", "mem ", "busy "};
    uint32_t at = 0u;
    if (!s.status_known) { add(t, at, "-"); return; }
    if (s.status.active_grid == COLOR_LUT_GRID_GRADE) {
        add(t, at, s.status.skip == COLOR_LUT_SKIP_FORMAT ? "HEIF: no LUT" : s.status.skip ? "failed" :
                   s.status.applied ? "done" : "none yet");
        return;
    }
    if (!s.status.skip) {
        if (!s.status.last_size) add(t, at, "none yet");
        else add(t, add_number(t, add(t, at, "done, "), s.status.last_us / 1000u), " ms");
        return;
    }
    at = add(t, at, s.status.skip <= COLOR_LUT_SKIP_LOCKED ? why[s.status.skip] : "? ");
    if (s.status.skip == COLOR_LUT_SKIP_UNREADABLE) return;
    const uint32_t pair = s.status.skip == COLOR_LUT_SKIP_FORMAT ? s.status.last_format : s.status.last_size;
    at = add(t, add_number(t, at, pair & 0xffffu), s.status.skip == COLOR_LUT_SKIP_FORMAT ? "/" : "x");
    add_number(t, at, pair >> 16);
}

static void log_text(Text t, const char *state, int with) {
    const uint32_t at = add(t, 0u, state);
    if (with && s.lines.photo) add(t, add_number(t, add(t, at, ", "), s.lines.photo), " photos");
}

static void option(FxZ63Menu2Update *u, uint32_t i, const Text t) {
    for (uint32_t k = 0; k + 1u < FX_Z63_MENU2_OPTION_UTF16; ++k) u->options[i][k] = t[k];
}

static void strengths(FxZ63Menu2Update *u) {
    for (uint32_t i = 0; i < STRENGTHS; ++i) {
        Text t = {0};
        add(t, add_number(t, 0u, 25u * (i + 1u)), "%");
        option(u, i, t);
    }
}

static int cannot_button(void) { return s.no_button || s.no_row; }

static void row_now(uint32_t row, FxZ63Menu2Update *u) {
    static const char *const why[] = {"off", "busy", "not here", "failed", "ending"};
    static const char *const log_why[] = {"off", "switched off", "not here", "failed", "card error", "too many files"};
    Text a = {0}, b = {0};
    *u = (FxZ63Menu2Update){.handle = s.row[row], .visible = 1u, .enabled = 1u};
    switch (row) {
    case FILTER: filter_text(a); break;
    case MODE: u->value = !s.fast; add(a, 0u, s.fast && !fast() ? "exact only" : "fast"); add(b, 0u, "exact"); break;
    case LIVE_VIEW: u->value = s.live; add(a, 0u, why[s.view]); add(b, 0u, "on"); break;
    case STRENGTH: u->value = STRENGTHS - 1u - s.weaker; strengths(u); return;
    case NEUTRAL: u->value = s.neutral && !s.no_neutral; add(a, 0u, s.no_neutral ? "not here" : "off"); add(b, 0u, "on"); break;
    case BUTTON: u->value = s.button && !cannot_button(); add(a, 0u, cannot_button() ? "not here" : "camera"); add(b, 0u, "next filter"); break;
    case REMEMBER: u->value = s.remember; add(a, 0u, s.not_kept ? "off, not saved" : "off"); add(b, 0u, s.not_kept ? "on, not saved" : "on"); break;
    case STATE: state_text(a); break;
    case PHOTOS: photos_text(a); break;
    case LAST: last_text(a); break;
    case LOG_ROW: u->value = s.log; log_text(a, log_why[s.log_view], !s.log_view); log_text(b, "on", 1); break;
    default: break;
    }
    option(u, 0u, a);
    option(u, 1u, b);
}

/* the first row from `row` on that the menu does not show as it is now, or ROWS */
static uint32_t due(uint32_t row, FxZ63Menu2Update *u) {
    for (; row < ROWS; ++row) {
        row_now(row, u);
        uint32_t differs = u->value != s.menu_has[row].value;
        for (uint32_t i = 0; i < FX_Z63_MENU2_OPTIONS; ++i)
            for (uint32_t k = 0; k < FX_Z63_MENU2_OPTION_UTF16; ++k) differs |= u->options[i][k] != s.menu_has[row].options[i][k];
        if (differs) break;
    }
    return row;
}

/* 0: nothing to send. A choice that has not been taken yet is right in the menu and still wrong here */
static int show_rows(void) {
    FxZ63Menu2Update u;
    if (s.want != NONE) return 0;
    s.row_no = due(FILTER, &u);
    if (s.row_no == ROWS) return 0;
    s.phase = SHOW;
    return 1;
}

static void texts(uint32_t row, FxZ63Menu2Row *r) {
    static const struct { const char *id; const uint16_t *zh, *en; uint32_t control, options; } is[ROWS] = {
        [PAGE] = {"z502_color_lut", u"\u8272\u5f69 LUT", u"Color LUT", FX_Z63_MENU2_CONTROL_SUBPAGE, 0u},
        [FILTER] = {"z502_color_lut_filter", u"\u6ee4\u955c", u"Filter", FX_Z63_MENU2_CONTROL_LIST, 1u},
        [MODE] = {"z502_color_lut_mode", u"\u6a21\u5f0f", u"Mode", FX_Z63_MENU2_CONTROL_CHOICE, 2u},
        [LIVE_VIEW] = {"z502_color_lut_live", u"\u5b9e\u65f6\u53d6\u666f", u"Live view", FX_Z63_MENU2_CONTROL_CHOICE, 2u},
        [STRENGTH] = {"z502_color_lut_strength", u"\u5f3a\u5ea6", u"Strength", FX_Z63_MENU2_CONTROL_CHOICE, STRENGTHS},
        [NEUTRAL] = {"z502_color_lut_neutral", u"\u56fa\u5b9a\u81ea\u7136\u6821\u51c6", u"Neutral base", FX_Z63_MENU2_CONTROL_CHOICE, 2u},
        [REMEMBER] = {"z502_color_lut_remember", u"\u8bb0\u4f4f\u6ee4\u955c", u"Remember filter", FX_Z63_MENU2_CONTROL_CHOICE, 2u},
        [BUTTON] = {"z502_color_lut_button", u"\u8272\u5f69\u6309\u94ae", u"Picture Ctrl key", FX_Z63_MENU2_CONTROL_CHOICE, 2u},
        [LOAD] = {"z502_color_lut_load", u"\u91cd\u65b0\u8bfb\u53d6\u5217\u8868", u"Reload list", FX_Z63_MENU2_CONTROL_ACTION, 0u},
        [STATE] = {"z502_color_lut_state", u"\u72b6\u6001", u"Status", FX_Z63_MENU2_CONTROL_STATUS, 1u},
        [PHOTOS] = {"z502_color_lut_photos", u"\u5b8c\u6210 / \u8df3\u8fc7", u"Done / skipped", FX_Z63_MENU2_CONTROL_STATUS, 1u},
        [LAST] = {"z502_color_lut_last", u"\u4e0a\u4e00\u5f20", u"Last photo", FX_Z63_MENU2_CONTROL_STATUS, 1u},
        [LOG_ROW] = {"z502_color_lut_log", u"\u65e5\u5fd7", u"Log", FX_Z63_MENU2_CONTROL_CHOICE, 2u},
    };
    static const uint16_t help_zh[] = u"\u76f4\u51fa JPEG \u5957\u7528 LUTS/RECIPES.TXT \u4e2d\u7684\u914d\u65b9";
    static const uint16_t help_en[] = u"JPEG photos: recipes of LUTS/RECIPES.TXT";
    _Static_assert(sizeof(help_zh) <= sizeof(r->help_zh) && sizeof(help_en) <= sizeof(r->help_en), "texts fit");
    r->size = sizeof(*r);
    r->version = FX_Z63_MENU2_VERSION;
    r->place = row == PAGE ? FX_Z63_MENU_PLACE_CAT_PHOTO : FX_Z63_MENU_PLACE_OWN_PAGE;
    r->order = row == PAGE ? 15 : (int32_t)row;     /* 20 is that of the other plugins: their rows change places */
    r->control = is[row].control;
    r->visible = r->enabled = 1u;
    r->option_count = is[row].options;
    for (uint32_t i = 0; is[row].id[i]; ++i) r->id[i] = is[row].id[i];
    for (uint32_t i = 0; is[row].zh[i]; ++i) r->title_zh[i] = is[row].zh[i];
    for (uint32_t i = 0; is[row].en[i]; ++i) r->title_en[i] = is[row].en[i];
    copy(r->help_zh, help_zh, sizeof(help_zh));
    copy(r->help_en, help_en, sizeof(help_en));
}

/* ---- the row of the i menu ---- */
static uint32_t row_items(void) { return 1u + s.recipes.count; }

/* the same words as in the menu, as far as the row has the letters */
static void row_name(uint32_t i, char *to) {
    Text t = {0};
    if (i) copy(t + 2, s.recipes.item[i - 1u].name, sizeof(s.recipes.item[0].name));
    else off_row(t);
    uint32_t n = 0;
    while (t[n + 2u] >= 0x20u && t[n + 2u] <= 0x7eu) { to[n] = (char)t[n + 2u]; ++n; }
    if (!t[n + 2u] && n) return;
    for (uint32_t k = 0; k < FX_Z63_MENU2_LIST_LABEL_UTF16; ++k) t[k] = 0;
    add_number(t, add(t, 0u, "LUT "), i);
    for (n = 0; n < FX_IMENU_ROW_NAME; ++n) to[n] = n < FX_Z63_MENU2_LIST_LABEL_UTF16 ? (char)t[n] : 0;
}

static int on_the_row(void) { return s.on_row && s.now - s.on_row < READY_NEAR_MS; }
static uint32_t row_active(void) { return s.job == RECIPE ? s.chosen : s.active; }

/* it has the list as it is now */
static int row_current(void) { return s.row_shown && s.row_lists == s.lists && s.row_note == s.note && s.row_number == s.number; }

/* What the row needs now. 0: nothing */
static int row_next(void) {
    if ((s.no_row && !s.imenu) || s.now - s.rowed < (s.imenu ? ROW_MS : ROW_AGAIN_MS)) return 0;
    if (!s.imenu) { s.rowing = ROW_BIND; return 1; }
    if (s.no_row) { s.rowing = ROW_CLOSE; return 1; }
    s.rowing = ROW_ASK;
    if (row_current()) {
        if (!s.no_button && s.has_button != s.button) s.rowing = ROW_BUTTON;
        return 1;
    }
    s.rowing = ROW_LIST;
    s.row_shown = s.row_at = 0;
    s.row_lists = s.lists;
    s.row_note = s.note;
    s.row_number = s.number;
    return 1;
}

static FxResult submit_row(const FxServiceModule *api) {
    switch (s.rowing) {
    case ROW_BIND:
        return fx_sdk_open(&s.client, api, FX_IMENU_ROW_BINDING, FX_IMENU_ROW_VERSION);
    case ROW_LIST: {
        FxImenuRowList list = {0};
        const uint32_t left = row_items() - s.row_at;
        list.total = (uint16_t)row_items();
        list.offset = (uint16_t)s.row_at;
        list.count = (uint16_t)(left < FX_IMENU_ROW_CHUNK ? left : FX_IMENU_ROW_CHUNK);
        list.active = (uint16_t)row_active();
        copy(list.label, "LUT", 4u);
        for (uint32_t i = 0; i < list.count; ++i) row_name(s.row_at + i, list.name[i]);
        return fx_sdk_platform(&s.client, api, FX_BIND_CALL, s.imenu, FX_IMENU_ROW_LIST, 0u, &list, sizeof(list));
    }
    case ROW_ASK: {
        const FxImenuRowAsk ask = {(uint16_t)row_active(), s.job == RECIPE};
        return fx_sdk_platform(&s.client, api, FX_BIND_CALL, s.imenu, FX_IMENU_ROW_ASK, 0u, &ask, sizeof(ask));
    }
    case ROW_BUTTON:
        return fx_sdk_platform(&s.client, api, FX_BIND_CALL, s.imenu, FOR_BUTTON, 0u, &s.button, sizeof(s.button));
    default:
        return fx_sdk_platform(&s.client, api, FX_BIND_CLOSE, s.imenu, 0u, 0u, 0, 0u);
    }
}

/* Whatever is wrong with the row, the module goes on without it. */
static void row_answer(const FxServiceReply *reply) {
    const enum Rowing was = s.rowing;
    const uint32_t result = reply->result;
    s.rowing = NOT_ROWING;
    s.rowed = s.now;
    if (result == FX_BUSY) return;              /* later again, a list from its beginning */
    if (was == ROW_CLOSE) { s.imenu = 0; return; }
    if (was == ROW_BUTTON && result == FX_OK) { s.has_button = s.button; return; }
    if (was == ROW_BUTTON && result != FX_INTERRUPTED && result != FX_STALE) { s.no_button = 1u; return; }      /* the row stays */
    if (result != FX_OK) {
        s.has_button = NONE;                    /* it may have forgotten that with the list */
        if (was == ROW_ASK && result == FX_STATE) { s.row_shown = 0; return; }      /* it has forgotten the list */
        if (result != FX_INTERRUPTED && result != FX_STALE) s.no_row = 1u;
        s.row_shown = 0;
        if (was != ROW_BIND) s.rowing = ROW_CLOSE;
        return;
    }
    if (was == ROW_BIND) { s.imenu = reply->value[0]; s.rowed = 0; s.has_button = NONE; s.no_row = s.imenu ? 0u : 1u; return; }
    if (was == ROW_LIST) {
        s.row_at += FX_IMENU_ROW_CHUNK;
        if (s.row_at < row_items()) s.rowing = ROW_LIST;
        else s.row_shown = 1u;
        return;
    }
    FxImenuRowReply a;
    if (reply->bytes != sizeof(a)) { s.no_row = 1u; s.rowing = ROW_CLOSE; return; }
    copy(&a, reply->data, sizeof(a));
    if (a.flags & FX_IMENU_ROW_FOCUS) s.on_row = s.now;
    if (a.flags & FX_IMENU_ROW_CHOSEN && a.item < row_items()) { s.want = a.item; s.recalled = 0; }
    else if (a.flags & FX_IMENU_ROW_ENTERED && !s.recipes.count && s.want == NONE) s.want = CHOICE + LOAD;
}

/* ---- what comes next ---- */
static uint32_t recipe_at(void) { return (s.job == MAKING ? s.making : s.job == SHOWING ? s.active : s.chosen) - 1u; }
/* Photos get a table, so live view needs settings of its own. The camera also uses them for photos that come too fast for a
 * table (C15, C30), so it has them while live view is off too. */
static int apart(void) { return hardware() && !fast() && !s.blind; }
static void set_showing(void) { s.showing = s.job == SHOWING || (s.job == RECIPE && apart() && s.previewed != s.chosen); }
static int is_grade(void) { return fast() || s.showing || s.job == MAKING; }
static int is_ready(void) { return is_grade() && s.ready[recipe_at()] == IS_READY; }
/* Live view has another recipe than photos, or none: the recipe failed that it shows already */
static int shows_another(void) {
    return s.active && s.service && !s.blind && s.previewed != s.active && (apart() || (fast() && s.previewed));
}

/* ... and it cannot get that of the photos. Fast photos would have the wrong one, and only all of it can be taken back: the
 * recipe in use is sent again after that. */
static int has_another(void) {
    return s.active && s.service && s.blind && s.previewed && s.previewed != s.active && s.previewed != OUTDATED;
}

static const char *file_of(uint32_t which) {
    const Recipe *q = &s.recipes.item[recipe_at()];
    return q->strength[which] ? q->file[which] : "";
}

/* ---- settings ---- */
static uint32_t name_hash(const uint16_t *name) {
    uint32_t h = 2166136261u;
    for (; *name; ++name) h = (h ^ *name) * 16777619u;
    return h ? h : 1u;
}

static void words(uint32_t to[2]) {
    to[0] = (s.remember ? REMEMBERS : 0u) | (s.neutral ? IS_NEUTRAL : 0u) | s.mode << MODE_AT |
            (s.button ? HAS_BUTTON : 0u) | s.weaker << WEAKER_AT;
    to[1] = s.remember ? s.last : 0u;
}

/* The user has changed something: from now on that counts, not what the card says */
static void change(void) {
    uint32_t now[2];
    words(now);
    s.settled = 1u;
    s.keep_tries = 0;
    s.changed = s.now;
    s.unkept = s.not_kept || now[0] != s.kept[0] || now[1] != s.kept[1];
}

static void settings_read(const uint8_t *data, uint32_t bytes) {
    uint32_t v[3];
    if (!z502_cfg_decode(data, bytes, SETTINGS, v) || v[2] || v[0] & ~(REMEMBERS | IS_NEUTRAL | MODES << MODE_AT | HAS_BUTTON | (STRENGTHS - 1u) << WEAKER_AT)) return;
    const uint32_t mode = v[0] >> MODE_AT & MODES;
    if (mode == MODES) return;
    s.remember = v[0] & REMEMBERS ? 1u : 0u;
    s.neutral = v[0] & IS_NEUTRAL ? 1u : 0u;
    s.button = v[0] & HAS_BUTTON ? 1u : 0u;
    s.weaker = v[0] >> WEAKER_AT;
    s.mode = mode;
    if (mode) s.fast = mode == 2u;
    live_as_usual();
    s.last = s.remember ? v[1] : 0u;
    words(s.kept);
}

/* The new list is there: the filter of last time, unless the user was faster */
static void recall(void) {
    for (uint32_t i = 0; s.remember && s.last && s.want == NONE && i < s.recipes.count; ++i)
        if (name_hash(s.recipes.item[i].name) == s.last) { s.want = i + 1u; s.recalled = 1u; }
}

/* Not while photos are taken: the card is theirs. */
static int keep_due(void) { return s.unkept && s.now - s.changed >= SETTLE_MS && !(s.shot && s.now - s.shot < QUIET_MS); }
static int keep_next(void) {
    if (!keep_due()) return 0;
    s.job = KEEPING;
    s.phase = SAVE_BIND;
    s.tries = 0;
    return 1;
}

static int keep_answer(const FxServiceReply *reply) {
    const int fine = reply->result == FX_OK;
    if (reply->result == FX_BUSY && s.tries++ < TRIES) return 1;
    s.tries = 0;
    switch (s.phase) {
    case SAVE_BIND:
        s.card = fine ? reply->value[0] : 0u;
        s.not_kept = 1u;                    /* until it is written and closed */
        s.phase = s.card ? SAVE_OPEN : SAVE_DONE;
        if (s.card) return 1;
        break;
    case SAVE_OPEN:
        s.out = fine ? reply->value[0] : 0u;
        s.phase = s.out ? SAVE_WRITE : SAVE_DONE;
        return 1;
    case SAVE_WRITE:
        s.unkept = !(fine && reply->value[0] == Z502_CFG_BYTES);
        s.phase = SAVE_CLOSE;
        return 1;
    case SAVE_CLOSE:
        s.out = 0;
        if (fine && !s.unkept) s.not_kept = 0;
        s.phase = SAVE_DONE;
        return 1;
    case SAVE_DONE:
        s.card = 0;
        break;
    default:
        return 0;
    }
    s.unkept = s.not_kept;
    if (!s.not_kept) { s.keep_tries = 0; words(s.kept); }
    else if (++s.keep_tries >= SAVE_TRIES) s.unkept = 0;        /* the row says so. Again after the next change */
    s.changed = s.now;
    s.job = IDLE;
    s.phase = POLL;
    return 1;
}

/* the slot that holds this file, or NONE */
static uint32_t slot_of(const char *name) {
    for (uint32_t i = 0; i < 2u; ++i) if (s.cube[i].grid && same(name, s.cube_name[i])) return i;
    return NONE;
}

/* a file of the recipe that has to be read first, and a slot for it */
static const char *missing(void) {
    for (uint32_t i = 0; i < 2u; ++i) {
        const char *name = file_of(i), *other = file_of(1u - i);
        if (!*name || slot_of(name) != NONE) continue;
        s.slot = *other && slot_of(other) == 0u ? 1u : 0u;
        return name;
    }
    return 0;
}

static void show_list(void) { s.phase = LIST; s.list_at = 0; }

static void next(void) {
    s.tries = 0;
    if (s.job == IDLE && s.want == NONE && shows_another()) s.job = SHOWING;
    if (s.job == IDLE && has_another()) {
        s.job = RECIPE;
        s.chosen = s.active;
        s.active = 0;
        s.phase = RESTORE;
        return;
    }
    set_showing();
    const int loads = s.job == RECIPE || s.job == MAKING || s.job == SHOWING;
    /* a new list starts with the camera's own colours */
    if (s.job == TEXT && s.service) s.phase = SERVICE_DONE;
    else if (s.job == TEXT || (loads && !is_ready() && missing())) s.phase = s.files ? OPEN : FILES;
    else if (s.files) s.phase = FILES_DONE;
    else if (loads && s.job != MAKING && !s.service) s.phase = SERVICE;
    else if (loads) { s.phase = BEGIN; s.fresh = 1u; }
    /* Closing makes the camera use its own colours and gives back all memory. It also ends the log. */
    else if (s.service && !s.active && !s.log && !s.logging) s.phase = SERVICE_DONE;
    else if (s.service && !s.active && s.loaded) s.phase = RESTORE;
    /* the switch was used while a recipe was loading, or the camera could not do it */
    else if (s.service && s.active && s.live != s.held && (!s.live || fast() || s.previewed)) s.phase = LIVE;
    else show_list();
}

/* Only live view cannot have it: photos do not depend on that. */
static void not_shown(enum View why) {
    if (s.live) s.view = why;
    s.live = 0;
    s.blind = why == VIEW_MISSING ? FOR_GOOD : THIS_TIME;
    if (s.job == SHOWING) { s.job = IDLE; s.file = 0; }
    next();
}

/* The recipe in use stays in use: the camera changes tables only when a new one is complete. */
static void give_up(enum Note note, uint32_t number) {
    if (s.job == MAKING) {                  /* nobody has asked for it. Chosen, it says what is wrong */
        s.ready[recipe_at()] = CANNOT;
        s.job = IDLE;
        s.file = 0;
        s.phase = s.files ? FILES_DONE : POLL;
        return;
    }
    if (s.job == SHOWING && note != SWITCHED_OFF) { not_shown(VIEW_FAILED); return; }
    s.note = note;
    s.number = number;
    s.recalled = 0;
    if (s.job == RECIPE) s.failed = s.chosen;
    if (s.job == TEXT) {
        s.recipes.count = 0;
        ++s.lists;
        if (!s.changed) s.settled = 0;      /* no card yet: both again */
    }
    s.job = IDLE;
    s.file = 0;
    next();
}

static void turn_live(void) {
    s.live = !s.live && hardware();
    s.live_set = 1u;
    s.blind = NOT_BLIND;
    s.view = hardware() ? VIEW_FINE : VIEW_MISSING;
}

static int unsaved(void) { return s.lines.at < s.lines.count || s.lines.lost; }

static void turn_log(void) {
    s.log = !s.log;
    s.log_view = LOG_FINE;
    if (!s.log) return;
    s.save_tries = s.no_card = 0;
    if (s.logging) return;                  /* it has not even ended */
    s.from = 0;
    if (!unsaved()) lut_log_begin(&s.lines);
}

/* What the log needs now, while there is nothing else to do. 0: nothing */
static int log_next(void) {
    const int ended = !s.log && !s.logging, quiet = s.log && s.asked > s.grown && s.now - s.grown >= QUIET_MS;
    if (unsaved() && s.no_card && (ended || quiet)) { lut_log_drop(&s.lines); return 0; }
    /* before the next question: that one is always due when a round of the menu takes longer than LOG_MS */
    if (unsaved() && (ended || quiet)) { s.wrong = LOG_FINE; s.phase = SAVE_BIND; }
    else if (!ended && (!s.log || s.now - s.asked >= LOG_MS)) s.phase = s.service ? LOG : SERVICE;
    else return 0;
    s.job = LOGGING;
    s.tries = 0;
    return 1;
}

/* `recipe` is sent, once more or for the first time */
static void again(uint32_t recipe) {
    if (!recipe) { next(); return; }
    s.note = FINE;
    s.failed = 0;
    s.job = RECIPE;
    s.chosen = recipe;
    show_list();
}

/* The other mode, with the recipe that is in use or was about to be. */
static void turn_mode(uint32_t recipe) {
    const int was = fast();
    s.fast = !s.fast;
    s.blind = NOT_BLIND;
    live_as_usual();
    again(was == fast() && recipe == s.active ? 0u : recipe);
}

/* What was made or sent before is not what the user wants now. */
static void turn_strength(void) {
    s.weaker = s.to;
    for (uint32_t i = 0; i < RECIPE_MAX; ++i) s.ready[i] = NOT_READY_YET;
}
static void outdated(void) { if (s.previewed) s.previewed = OUTDATED; }

static void turn_remember(void) {
    if (s.remember == s.to) return;
    s.remember = s.to;
    change();
}

static void turn_button(void) {
    if (s.button == s.to && !s.no_button) return;
    s.button = s.to;
    s.no_button = 0;
    change();
}
/* These have nothing to do with the recipe, also while one is loading. */
static int turn_aside(uint32_t row) {
    if (row == CHOICE + REMEMBER) turn_remember();
    else if (row == CHOICE + BUTTON) turn_button();
    else return 0;
    return 1;
}

static void choose(uint32_t row) {
    const uint32_t interrupted = s.interrupted;
    s.reopened = s.interrupted = 0;
    if (s.blind == THIS_TIME) s.blind = NOT_BLIND;
    if (row == CHOICE + STRENGTH || row == CHOICE + NEUTRAL) {
        const int other = row == CHOICE + STRENGTH ? s.weaker != s.to : s.neutral != s.to || s.no_neutral;
        if (other && row == CHOICE + STRENGTH) turn_strength();
        else if (other) { s.neutral = s.to; s.no_neutral = 0; }
        if (other) { outdated(); change(); }
        again(interrupted ? interrupted : other ? s.active : 0u);
        return;
    }
    if (turn_aside(row)) { next(); return; }
    if (row == CHOICE + MODE) {
        s.mode = s.to ? 2u : 1u;
        change();
        if (s.fast == s.to) again(interrupted);     /* there and back again */
        else turn_mode(interrupted ? interrupted : s.active);
        return;
    }
    if (row == CHOICE + LIVE_VIEW) {
        if (s.live != s.to) turn_live();
        next();
        if (s.job == IDLE && s.active && s.service && (!s.live || fast() || s.previewed)) s.phase = LIVE;
        return;
    }
    if (row == CHOICE + LOG_ROW) { if (s.log != s.to) turn_log(); next(); return; }
    if (row != CHOICE + LOAD && row >= rows()) { next(); return; }      /* the list got shorter meanwhile */
    s.note = FINE;
    s.failed = 0;
    if (!row) { s.active = s.last = 0; if (s.remember) change(); }
    else if (row < CHOICE) { s.job = RECIPE; s.chosen = row; }
    else {
        /* the files may be others now */
        s.job = TEXT;
        s.no_hardware = s.no_neutral = s.no_button = 0;
        s.blind = NOT_BLIND;
        s.old_list = 1u;
        s.active = s.cube[0].grid = s.cube[1].grid = 0;
        s.status_known = 0;
        for (uint32_t i = 0; i < RECIPE_MAX; ++i) s.ready[i] = NOT_READY_YET;
    }
    set_showing();
    if (s.job == RECIPE && !is_ready()) show_list();        /* show the mark first */
    else next();
}

/* The list without being asked for it, so that the menu and the third row have it from the beginning. Nothing is put
 * into use. A card that is not ready yet gets another try; after the user has loaded a list this has no more to do. */
static int load_at_start(void) {
    if (s.begun >= START_TRIES || s.lists != s.begun || (s.begun && s.now - s.started < START_MS)) return 0;
    if (s.begun && s.note != NO_LIST && s.note != CARD && s.note != BUSY && s.note != FAILED) return 0;
    s.started = s.now;
    ++s.begun;
    return 1;
}

/* Another recipe to make ready, now that there is nothing else to do. 0: none */
static int make_next(void) {
    const int near = on_the_row();
    const uint32_t n = rows();
    if (!(fast() || apart()) || s.old_list || (!near && (s.now < s.started + READY_START_MS || s.now < s.made + READY_PAUSE_MS))) return 0;
    for (uint32_t i = 0; i < 2u * n; ++i) {     /* in use, one after, one before, two after ... */
        const uint32_t far = (i + 1u) / 2u % n, at = (i & 1u ? s.active + far : s.active + n - far) % n;
        if (!at || s.ready[at - 1u] != NOT_READY_YET) continue;
        s.making = at;
        s.job = MAKING;
        next();
        return 1;
    }
    return 0;
}

/* ---- table ---- */
static uint32_t crc32(uint32_t crc, const uint8_t *data, uint32_t bytes) {
    crc = ~crc;
    while (bytes--) {
        crc ^= *data++;
        for (int i = 0; i < 8; ++i) crc = crc >> 1 ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static uint32_t grid(void) { return s.graded ? COLOR_LUT_GRID_GRADE : s.bake.grid; }
static uint32_t bytes(void) { return s.graded ? sizeof(ColorLutGrade) : grid() * grid() * grid() * COLOR_LUT_NODE_BYTES; }

static void next_chunk(void) {
    _Static_assert(COLOR_LUT_CHUNK_MAX % COLOR_LUT_NODE_BYTES == 0u, "whole nodes");
    uint32_t n = bytes() - s.sent;
    if (!n) { s.phase = COMMIT; return; }
    if (n > COLOR_LUT_CHUNK_MAX) n = COLOR_LUT_CHUNK_MAX;
    s.chunk.offset = s.sent;
    s.chunk.bytes = n;
    if (s.graded) copy(s.chunk.data, (const uint8_t *)&s.grade[recipe_at()] + s.sent, n);
    else lut_bake_nodes(&s.bake, s.sent / COLOR_LUT_NODE_BYTES, n / COLOR_LUT_NODE_BYTES, s.chunk.data);
    s.crc = crc32(s.crc, s.chunk.data, n);
    s.sent += n;
    s.phase = CHUNK;
}

static int prepare(void) {
    const Recipe *q = &s.recipes.item[recipe_at()];
    const uint32_t base = slot_of(file_of(0)), style = slot_of(file_of(1));
    const LutRecipe r = {
        .base = base != NONE ? &s.cube[base] : 0, .style = style != NONE ? &s.cube[style] : 0,
        .base_strength = (uint32_t)q->strength[0], .style_strength = (uint32_t)q->strength[1],
        .wb_ab = q->wb_ab, .wb_gm = q->wb_gm, .highlight = q->highlight, .shadow = q->shadow,
        .saturation = q->saturation, .chrome = (uint32_t)q->chrome, .chrome_blue = (uint32_t)q->chrome_blue,
        .keep = 25u * s.weaker,
    };
    s.sent = s.crc = 0;
    s.graded = is_grade() ? 1u : 0u;
    if (is_ready()) return s.job != MAKING;
    if (lut_bake_begin(&s.bake, &r) != LUT_OK) return 0;
    if (s.graded) {
        s.fitting = 0;
        s.phase = FIT;
    }
    return 1;
}

/* next() has decided on BEGIN: what is sent there */
static void prepare_next(void) {
    while (s.fresh) {
        s.fresh = 0;
        if (s.phase == BEGIN && !prepare()) give_up(FAILED, 0u);
    }
}

static uint32_t begin_flags(void) {
    return (s.recipes.swap_chroma && !s.graded ? COLOR_LUT_SWAP_CHROMA : 0u) | (s.neutral && !s.no_neutral ? ON_NEUTRAL : 0u);
}

/* ---- requests ---- */
static FxResult bind(const FxServiceModule *api, uint64_t handle, uint32_t op, const void *data, uint32_t bytes) {
    return fx_sdk_platform(&s.client, api, FX_BIND_CALL, handle, op, 0u, data, bytes);
}

static FxResult close(const FxServiceModule *api, uint64_t handle) {
    return fx_sdk_platform(&s.client, api, FX_BIND_CLOSE, handle, 0u, 0u, 0, 0u);
}

static FxResult menu(const FxServiceModule *api, uint32_t op, const void *data, uint32_t bytes) {
    return bind(api, s.menu, (FX_Z63_MENU2_VERSION << 8) | op, data, bytes);
}

static FxResult submit(const FxServiceModule *api) {
    if (s.rowing) return submit_row(api);
    FxFileRequest file = {0};
    switch (s.looking ? POLL : s.phase) {
    case MENU:
        return fx_sdk_open(&s.client, api, FX_Z63_MENU_BINDING, FX_Z63_MENU_VERSION);
    case REGISTER: {
        FxZ63Menu2Row row = {0};
        FxZ63Menu2Update *const u = &s.menu_has[s.row_no];
        texts(s.row_no, &row);
        row_now(s.row_no, u);
        row.value = u->value;
        copy(row.options, u->options, sizeof(row.options));
        return menu(api, FX_Z63_MENU2_REGISTER, &row, sizeof(row));
    }
    case LIST: {
        FxZ63Menu2ListChunk list = {0};
        list.handle = s.row[FILTER];
        list.total = rows();
        list.offset = s.list_at;
        list.count = list.total - s.list_at < FX_Z63_MENU2_LIST_CHUNK ? list.total - s.list_at : FX_Z63_MENU2_LIST_CHUNK;
        list.selected = s.active;
        for (uint32_t i = 0; i < list.count; ++i) filter_label(s.list_at + i, list.labels[i]);
        return menu(api, FX_Z63_MENU2_LIST_SET, &list, sizeof(list));
    }
    case SHOW: {
        FxZ63Menu2Update *const u = &s.menu_has[s.row_no];
        row_now(s.row_no, u);
        return menu(api, FX_Z63_MENU2_UPDATE, u, sizeof(*u));
    }
    case POLL: {
        const FxZ63MenuHandle handle = {s.row[asked_rows[s.polled]], 0u};
        return menu(api, FX_Z63_MENU2_EVENT, &handle, sizeof(handle));
    }
    case FILES:
        return fx_sdk_open(&s.client, api, "z63.file", 1u);
    case OPEN: {
        const char *name = s.job == TEXT ? s.settled ? "RECIPES.TXT" : SETTINGS : missing();
        const uint32_t at = s.job == TEXT && !s.settled ? 0u : sizeof(FOLDER) - 1u;
        _Static_assert(sizeof(FOLDER) - 1u + RECIPE_FILE <= sizeof(file.name), "path fits");
        copy(file.name, FOLDER, at);
        for (uint32_t i = 0; name && name[i]; ++i) file.name[at + i] = name[i];
        return bind(api, s.files, FX_FILE_OPEN, &file, sizeof(file));
    }
    case READ:
        file.handle = s.file;
        file.bytes = FX_SERVICE_BYTES;
        return bind(api, s.files, FX_FILE_READ, &file, sizeof(file));
    case CLOSE:
        file.handle = s.file;
        return bind(api, s.files, FX_FILE_CLOSE, &file, sizeof(file));
    case FILES_DONE:
        return close(api, s.files);
    case SERVICE:
        return fx_sdk_open(&s.client, api, COLOR_LUT_NAME, COLOR_LUT_VERSION);
    case BEGIN: {
        const ColorLutBegin b = {s.graded ? COLOR_LUT_KIND_GRADE : COLOR_LUT_KIND_3D_YCC, s.showing ? COLOR_LUT_DOMAIN_LIVE : COLOR_LUT_DOMAIN_PHOTO, grid(),
                                 bytes(), begin_flags(), 0u};
        return bind(api, s.service, COLOR_LUT_STAGE_BEGIN, &b, sizeof(b));
    }
    case CHUNK:
        return bind(api, s.service, COLOR_LUT_STAGE_CHUNK, &s.chunk, (uint32_t)offsetof(ColorLutChunk, data) + s.chunk.bytes);
    case COMMIT: {
        const ColorLutCommit c = {s.crc, 0u};
        return bind(api, s.service, COLOR_LUT_COMMIT, &c, sizeof(c));
    }
    case LIVE: {
        const ColorLutLive v = {s.live, 0u};
        if (s.live) s.held = 1u;
        return bind(api, s.service, COLOR_LUT_LIVE, &v, sizeof(v));
    }
    case FIT:                                   /* any request that succeeds: the next call comes at once */
    case QUERY:
        return bind(api, s.service, COLOR_LUT_QUERY, 0, 0u);
    case SERVICE_DONE:
        return close(api, s.service);
    case RESTORE:
        return bind(api, s.service, COLOR_LUT_RESTORE, 0, 0u);
    case LOG: {
        const ColorLutLog v = {s.log, s.from};
        return bind(api, s.service, COLOR_LUT_LOG, &v, sizeof(v));
    }
    case SAVE_BIND:
        return fx_sdk_open(&s.client, api, "card.files", 1u);
    case SAVE_OPEN:
        if (s.job == KEEPING) {
            file.mode = FX_FILE_WRITE_TRUNCATE;
            z502_cfg_name(&file, SETTINGS);
            return bind(api, s.card, FX_FILE_OPEN, &file, sizeof(file));
        }
        /* Always a new file: READ_WRITE cannot open one that exists, what is written over an existing file can be lost
         * at power-off, and exFAT cards refuse to empty one. */
        file.mode = FX_FILE_CREATE_EXCLUSIVE;
        copy(file.name, "LUT_000.CSV", 12u);
        for (uint32_t i = 6u, n = s.saves + 1u; i > 3u; --i, n /= 10u) file.name[i] = (char)('0' + n % 10u);
        return bind(api, s.card, FX_FILE_OPEN, &file, sizeof(file));
    case SAVE_WRITE:
        if (s.job == KEEPING) {
            uint32_t v[2];
            words(v);
            s.write.file = (FxFileRequest){.handle = s.out, .bytes = Z502_CFG_BYTES};
            z502_cfg_encode((uint8_t *)s.write.text, SETTINGS, v[0], v[1], 0u);
        }
        return bind(api, s.card, FX_FILE_WRITE, &s.write, (uint32_t)sizeof(s.write.file) + s.write.file.bytes);
    case SAVE_CLOSE:
        file.handle = s.out;
        return bind(api, s.card, FX_FILE_CLOSE, &file, sizeof(file));
    case SAVE_DONE:
        return close(api, s.card);
    }
    return FX_STATE;
}

/* ---- answers ---- */
static void error(uint32_t result) {
    enum Note note = FAILED;
    /* The main switch of Fenestra takes the table away. After it is on again the service has to be opened anew. */
    const int gone = result == FX_STALE || result == FX_INTERRUPTED;
    if (gone && s.phase >= FIT && s.phase <= QUERY) {
        s.active = 0;
        if (s.job == MAKING) { s.job = IDLE; s.phase = SERVICE_DONE; return; }
        if (s.job == RECIPE && !s.reopened) { s.reopened = 1u; s.phase = SERVICE_DONE; return; }
        note = SWITCHED_OFF;
    }
    /* The same without the Neutral Picture Control: an older Port, or something else is at its places */
    else if (s.phase == BEGIN && begin_flags() & ON_NEUTRAL && (result == FX_CAPABILITY || result == FX_ARGUMENT)) {
        s.no_neutral = 1u;
        return;
    }
    /* Settings are not there, or not to be read: those of the beginning */
    else if (s.job == TEXT && !s.settled && s.phase >= OPEN && s.phase <= CLOSE) {
        s.settled = 1u;
        s.file = 0;
        if (s.phase == OPEN) next();
        else s.phase = FILES_DONE;
        return;
    }
    /* an older Port, or something else is at the places: the exact way does not need them */
    else if (s.phase == BEGIN && s.graded && (result == FX_CAPABILITY || result == FX_STATE || result == FX_ARGUMENT)) {
        if (s.showing) { not_shown(VIEW_MISSING); return; }
        s.no_hardware = 1u;
        live_as_usual();
        next();                     /* the cubes may not be there: only the settings were kept */
        return;
    }
    else if (s.showing && s.phase >= BEGIN && s.phase <= COMMIT) { not_shown(result == FX_BUSY ? VIEW_BUSY : VIEW_FAILED); return; }
    else if (s.phase == LIVE) {     /* only the preview: the recipe is in use for photos, or its table comes now */
        if (s.job != RECIPE || !s.showing) s.job = IDLE;
        if (result == FX_BUSY) {    /* watch() ends it as soon as the camera has time */
            s.view = s.live ? VIEW_BUSY : VIEW_ENDING;
            s.live = 0;
            s.tries = 0;
            show_list();
            return;
        }
        /* an older Port does not know the request, and one that refuses to end it has nothing to give back */
        if (!s.live || result == FX_ARGUMENT) s.held = 0;
        if (s.live) s.view = result == FX_ARGUMENT || result == FX_STATE ? VIEW_MISSING : VIEW_FAILED;
        s.live = 0;
        next();
        return;
    }
    else if (result == FX_INTERRUPTED && s.phase == SERVICE) note = SWITCHED_OFF;
    else if (result == FX_BUSY) note = BUSY;
    else if (result == FX_BUDGET) {
        note = MEMORY;
        if (s.phase == BEGIN && s.status_known && s.active) {
            /* Many plugins leave no room for two tables. Then the one in use goes first, and photos taken in the next
             * second have the camera's colours. */
            if (s.status.active_grid != COLOR_LUT_GRID_GRADE) { s.active = 0; s.phase = RESTORE; return; }
            s.fast = 1u;        /* not even for one: the filter stays in the hardware */
            live_as_usual();
        }
    }
    else if (s.phase == OPEN && result == FX_EMPTY) note = s.job == TEXT ? NO_LIST : NO_CUBE;
    else if (s.phase >= FILES && s.phase <= CLOSE) note = CARD;
    else if (s.phase == SERVICE || s.phase == BEGIN) note = NOT_READY;
    give_up(note, 0u);
}

static void read_done(void) {
    if (s.job == TEXT) {
        if (!recipes_end(&s.recipes)) { give_up(LIST_LINE, s.recipes.wrong); return; }
    } else {
        const LutResult r = lut_parse_end(&s.parser);
        if (r != LUT_OK) { give_up(r == LUT_E_INCOMPLETE ? CUBE_SHORT : CUBE_LINE, s.parser.line_no); return; }
    }
    s.phase = CLOSE;
}

static void read_some(const FxServiceReply *reply) {
    if (s.job == TEXT && !s.settled) { settings_read(reply->data, reply->bytes); s.phase = CLOSE; return; }     /* all of it at once */
    if (!reply->bytes) { read_done(); return; }
    s.read += reply->bytes;
    if (s.job == TEXT) {
        if (s.read > TEXT_BYTES_MAX) give_up(CARD, 0u);
        else if (!recipes_feed(&s.recipes, reply->data, reply->bytes)) give_up(LIST_LINE, s.recipes.wrong);
        return;
    }
    const LutResult r = lut_parse_feed(&s.parser, reply->data, reply->bytes);
    if (r != LUT_OK || s.read > FILE_BYTES_MAX) give_up(r == LUT_E_SYNTAX ? CUBE_LINE : CUBE_KIND, s.parser.line_no);
}

static int chosen(const FxServiceReply *reply) {
    FxZ63Menu2Event event;
    if (reply->bytes != sizeof(event)) return 0;
    copy(&event, reply->data, sizeof(event));
    const uint32_t row = asked_rows[s.polled];
    if (event.handle != s.row[row] || event.event != 1u || event.reserved) return 0;
    s.menu_has[row].value = event.value;            /* the menu has set it already */
    s.recalled = 0;
    if (row == FILTER && s.old_list) s.ignored = 1u;
    else if (row == FILTER) s.want = event.value < CHOICE ? event.value : CHOICE;
    else {
        s.want = CHOICE + row;
        s.to = row == MODE ? !event.value : row != STRENGTH ? event.value != 0u : event.value < STRENGTHS ? STRENGTHS - 1u - event.value : 0u;
    }
    return 1;
}

/* 1: the next row has to be asked. All choices in one row are taken first, only the last of them counts. */
static int ask_next(void) {
    if (s.want == NONE && !(s.looking && s.recalled) && (!s.looking || s.polled < ALWAYS) && ++s.polled < ASKED) {
        if (s.looking && s.polled == ALWAYS) s.polled = ALWAYS + s.turn++ % (ASKED - ALWAYS);
        return 1;
    }
    s.polled = 0;
    return 0;
}

static void looked(void);
/* The answer to a look at the menu while a recipe is loading. Another choice ends the loading, POLL then does it. */
static int look(const FxServiceReply *reply) {
    if (reply->result == FX_OK) return chosen(reply);       /* there may be more */
    if (reply->result != FX_EMPTY && reply->result != FX_BUSY) return 0;
    if (ask_next()) return 1;
    if (s.want == NONE && (s.row_shown || s.recalled) && row_next()) return 1;       /* right after the start it has none yet */
    looked();
    return 1;
}

static void looked(void) {
    s.looking = 0;
    s.looked = s.now;
    if (turn_aside(s.want)) s.want = NONE;
    if (s.job == MAKING || s.job == SHOWING) {
        /* one made ready beforehand can wait, the settings cannot: the user may switch off now */
        const int waits = s.job == MAKING && keep_due();
        if (!waits && (s.want == NONE || s.want == CHOICE + LOG_ROW)) return;
        if (s.job == MAKING && s.want == s.making) {               /* just this one: go on, now for the user */
            s.job = RECIPE;
            s.chosen = s.want;
            s.want = NONE;
            s.note = FINE;
            s.failed = s.reopened = s.interrupted = 0;
            set_showing();
            return;
        }
        s.job = IDLE;
        s.file = 0;
        s.phase = s.files ? FILES_DONE : POLL;
        return;
    }
    if (s.want == s.chosen) s.want = NONE;
    else if (s.want == CHOICE + LIVE_VIEW) {      /* takes effect after COMMIT */
        s.want = NONE;
        if (s.live != s.to) turn_live();
    }
    else if ((s.want == CHOICE + MODE && s.fast == s.to) || (s.want == CHOICE + STRENGTH && s.weaker == s.to)) s.want = NONE;
    else if (s.want != NONE && s.want != CHOICE + LOG_ROW) {              /* the log can wait */
        if (s.want == CHOICE + MODE || s.want == CHOICE + STRENGTH || s.want == CHOICE + NEUTRAL) s.interrupted = s.chosen;
        s.job = IDLE;
        s.file = 0;
        next();
    }
}

/* Is the table still in use, and in live view as the list says? The list is sent again only if not. */
static int watch(const FxServiceReply *reply) {
    ColorLutStatus now;
    s.watched = s.now;
    if (s.phase == LIVE) {
        ColorLutLiveStatus v = {0};
        if (reply->result == FX_OK) {
            if (reply->bytes != sizeof(v)) return 0;
            copy(&v, reply->data, sizeof(v));
        }
        s.job = IDLE;
        if (reply->result == FX_BUSY || (reply->result == FX_OK && s.live && v.on)) { s.phase = POLL; return 1; }
        s.tries = 0;
        return NOT_AS_SHOWN;
    }
    if (reply->result == FX_OK) {
        if (reply->bytes != sizeof(now)) return 0;
        copy(&now, reply->data, sizeof(now));
    }
    if (reply->result == FX_BUSY || (reply->result == FX_OK && now.active_grid)) {
        if (reply->result == FX_OK && s.status_known && (now.applied != s.status.applied || now.skipped != s.status.skipped)) s.shot = s.now;
        if (reply->result == FX_OK) { copy(&s.status, &now, sizeof(now)); s.status_known = 1u; }      /* the idle time shows it */
        if (reply->result == FX_OK && s.held) { s.phase = LIVE; return 1; }
        s.job = IDLE;
        s.phase = POLL;
        return 1;
    }
    s.active = 0;
    give_up(SWITCHED_OFF, 0u);
    return 1;
}

/* ---- log ---- */
static void log_rests(void) { s.job = IDLE; s.phase = POLL; }

static void log_ends(enum LogView why) {
    s.log = s.logging = 0;
    s.log_view = why;
    s.job = IDLE;
    next();
}

static void saved(void) {
    if (!s.wrong) s.save_tries = 0;
    else if (++s.save_tries < SAVE_TRIES) s.grown = s.now;      /* later again */
    else {
        lut_log_drop(&s.lines);
        s.no_card = 1u;
        s.log = 0;
        s.log_view = s.wrong;
    }
    s.job = IDLE;
    next();
}

static void save_leaves(void) {
    s.tries = 0;
    if (s.out) s.phase = SAVE_CLOSE;
    else if (s.card) s.phase = SAVE_DONE;
    else saved();
}

static void next_lines(void) {
    uint32_t n = 0;
    if (s.mark) { copy(s.write.text, "\xef\xbb\xbf", 3u); n = 3u; s.mark = 0; }
    n += lut_log_text(&s.lines, s.write.text + n, (uint32_t)sizeof(s.write.text) - n);
    s.write.file = (FxFileRequest){.handle = s.out, .bytes = n};
    if (n) s.phase = SAVE_WRITE;
    else save_leaves();
}

static int log_page(const FxServiceReply *reply) {
    static ColorLutLogPage page;
    const uint32_t head = (uint32_t)offsetof(ColorLutLogPage, entry);
    if (reply->bytes < head || reply->bytes > sizeof(page)) return 0;
    copy(&page, reply->data, reply->bytes);
    if (page.count > COLOR_LUT_LOG_PAGE || reply->bytes != head + page.count * sizeof(page.entry[0]) || !page.next) return 0;
    lut_log_put(&s.lines, page.entry, page.count, page.lost);
    if (page.count || page.lost) s.grown = s.now;
    s.from = page.next;
    s.asked = s.now;
    s.logging = page.on;
    if (page.count == COLOR_LUT_LOG_PAGE) return 1;             /* more */
    log_rests();
    if (!s.log) next();
    return 1;
}

static int log_answer(const FxServiceReply *reply) {
    const uint32_t result = reply->result;
    const int fine = result == FX_OK, saving = s.phase >= SAVE_BIND;
    if (result == FX_BUSY && s.tries++ < TRIES) return 1;
    s.tries = 0;
    if (!saving && !fine) {
        log_ends(result == FX_STALE || result == FX_INTERRUPTED ? LOG_GONE :
                 s.phase == SERVICE || result == FX_ARGUMENT ? LOG_MISSING : LOG_FAILED);
        return 1;
    }
    switch (s.phase) {
    case SERVICE:
        if (!(s.service = reply->value[0])) return 0;
        s.phase = LOG;
        return 1;
    case LOG:
        return log_page(reply);
    case SAVE_BIND:
        if (!fine || !reply->value[0]) break;
        s.card = reply->value[0];
        s.phase = SAVE_OPEN;
        if (s.saves < LOG_FILES) return 1;
        s.wrong = LOG_FULL;
        s.save_tries = SAVE_TRIES;
        break;
    case SAVE_OPEN:
        if (result == FX_IO && (uint32_t)reply->value[3] == ALREADY_THERE) {
            if (++s.saves < LOG_FILES) return 1;                /* the next number */
            s.wrong = LOG_FULL;
            s.save_tries = SAVE_TRIES;
            break;
        }
        if (!fine || !reply->value[0]) break;
        s.out = reply->value[0];
        ++s.saves;
        s.mark = s.lines.head = 1u;
        next_lines();
        return 1;
    case SAVE_WRITE:
        if (fine && reply->value[0] == s.write.file.bytes) { next_lines(); return 1; }
        s.save_tries = SAVE_TRIES;                              /* a part may be there: not a second time */
        break;
    case SAVE_CLOSE:
        s.out = 0;
        if (fine) { save_leaves(); return 1; }
        break;
    case SAVE_DONE:
        s.card = 0;
        saved();
        return 1;
    default:
        return 0;
    }
    if (!s.wrong) s.wrong = LOG_CARD;
    save_leaves();
    return 1;
}

/* Live view has it. The table for photos is next, which takes longer: the list says so meanwhile */
static void shown_now(void) {
    if (s.job == RECIPE) { show_list(); return; }
    s.job = IDLE;
    next();
}

/* 0: nothing sensible can be done, leave. The Port then takes everything back. */
static int consume(const FxServiceReply *reply) {
    if (s.rowing) {
        row_answer(reply);
        if (!s.rowing && (s.looking || (s.job == MAKING && s.want != NONE))) looked();
        return 1;
    }
    if (s.looking) return look(reply);
    if (s.job == LOGGING) return log_answer(reply);
    if (s.job == KEEPING) return keep_answer(reply);
    if (s.job == WATCH) {
        const int done = watch(reply);
        if (done != NOT_AS_SHOWN) return done;
    }
    if (s.phase == POLL && reply->result == FX_EMPTY) {
        s.tries = 0;
        s.looked = s.now;
        if (asked_rows[s.polled] == FILTER) {
            s.old_list = 0;
            /* the menu has moved its own mark to the choice that was ignored */
            if (s.ignored) { s.ignored = 0; show_list(); return 1; }
        }
        /* each answer without news costs a pause: the row where the user is does not wait for all the others. Nor does the
         * button, but then the user is about to take photos: the filters are made ready as slowly as ever. */
        if (s.want == NONE && s.row_shown && (on_the_row() || s.has_button == 1u)) {
            if (!s.near_turn && row_next()) { s.near_turn = 1u; return 1; }     /* and what may be chosen next is made between its questions */
            s.near_turn = 0;
            if (on_the_row() && (keep_next() || (row_current() && make_next()))) return 1;       /* the choice first: all the others take seconds */
        }
        if (!s.begun && s.want == NONE && load_at_start()) s.want = CHOICE + LOAD;      /* not after a whole round */
        if (ask_next()) {
            /* a round takes seconds, and the camera keeps no more than one or two of C30 */
            if (s.log && s.service && s.want == NONE && s.now - s.asked >= LOG_MS) { s.job = LOGGING; s.phase = LOG; }
            return 1;
        }
        if (s.want == NONE && load_at_start()) s.want = CHOICE + LOAD;
        /* only the last of several quick choices counts */
        if (s.want != NONE) {
            const uint32_t row = s.want;
            s.want = NONE;
            choose(row);
        }
        else if (show_rows()) return 1;
        else if (!s.row_turn && row_next()) { s.row_turn = 1u; return 1; }      /* then the others have their turn */
        else if (keep_next() || (!s.log_turn && log_next())) { s.row_turn = 0; s.log_turn = 1u; return 1; }
        else {
            s.log_turn = 0;
            const uint64_t ago = s.active && s.service ? s.now - s.watched : 0u;
            if ((ago >= 5u * WATCH_MS || !make_next()) && ago >= WATCH_MS) { s.job = WATCH; s.phase = QUERY; }
        }
        s.row_turn = 0;
        return 1;
    }
    if (reply->result == FX_BUSY && s.tries++ < TRIES) return 1;
    /* already closed is as good */
    const int closed = reply->result == FX_STALE && (s.phase == FILES_DONE || s.phase == SERVICE_DONE);
    if (reply->result != FX_OK && s.phase == RESTORE) { s.phase = SERVICE_DONE; return 1; }     /* does the same */
    if (reply->result != FX_OK && !closed) {
        if (s.phase <= POLL || s.phase == FILES_DONE || s.phase == SERVICE_DONE) return 0;
        error(reply->result);
        return 1;
    }
    s.tries = 0;
    switch (s.phase) {
    case MENU:
        if (!(s.menu = reply->value[0])) return 0;
        s.phase = REGISTER;
        s.row_no = 0;
        break;
    case REGISTER:
        if (!reply->value[0] || reply->value[0] > UINT32_MAX) return 0;
        s.row[s.row_no] = (uint32_t)reply->value[0];
        if (++s.row_no < ROWS) break;
        next();
        break;
    case LIST:
        s.list_at += FX_Z63_MENU2_LIST_CHUNK;
        if (s.list_at < rows() || show_rows()) break;
        if (s.job != IDLE) next();
        else s.phase = POLL;
        break;
    case SHOW:
        if (show_rows()) break;
        if (s.job != IDLE) next();
        else s.phase = POLL;
        break;
    case POLL:
        if (!chosen(reply)) return 0;
        break;
    case FILES:
        if (!(s.files = reply->value[0])) return 0;
        next();
        break;
    case OPEN:
        if (!(s.file = reply->value[0])) return 0;
        s.read = 0;
        if (s.job == TEXT) { if (s.settled) recipes_begin(&s.recipes); }
        else {
            const char *name = missing();
            uint32_t i = 0;
            if (!name) return 0;
            do s.cube_name[s.slot][i] = name[i]; while (name[i++]);
            (void)lut_parse_begin(&s.parser, &s.cube[s.slot]);      /* not valid until it is complete */
        }
        s.phase = READ;
        break;
    case READ:
        if (reply->bytes > FX_SERVICE_BYTES) return 0;
        read_some(reply);
        break;
    case CLOSE:
        s.file = 0;
        if (s.job == TEXT && !s.settled) s.settled = 1u;
        else if (s.job == TEXT) {
            s.job = IDLE;
            ++s.lists;
            if (s.recipes.mode && !s.mode) s.fast = s.recipes.mode == 2u;     /* the list is for those who have not chosen */
            if (s.recipes.live_view) { s.live = s.recipes.live_view == 2u; s.live_set = 1u; s.view = VIEW_FINE; }
            live_as_usual();
            recall();
        }
        next();
        break;
    case FILES_DONE:
        s.files = 0;
        next();
        break;
    case SERVICE:
        if (!(s.service = reply->value[0])) return 0;
        next();
        break;
    case BEGIN:
    case CHUNK:
        s.loaded = 1u;
        next_chunk();
        break;
    case COMMIT:
    case QUERY:
        if (reply->bytes != sizeof(s.status)) return 0;
        copy(&s.status, reply->data, sizeof(s.status));
        s.status_known = 1u;
        if (s.phase == COMMIT && s.showing) {       /* the status is about photos */
            s.previewed = recipe_at() + 1u;
            if (s.live && !s.held) s.phase = LIVE;
            else shown_now();
            break;
        }
        if (s.phase == COMMIT) {
            if (s.status.active_crc32 != s.crc || s.status.active_grid != grid()) return 0;
            s.active = s.chosen;
            s.recalled = 0;
            if (s.graded) s.previewed = 0;          /* live view has that of the photos */
            else if (s.previewed && s.previewed != s.active) s.previewed = FOREIGN;
            if (s.last != name_hash(s.recipes.item[s.active - 1u].name)) {
                s.last = name_hash(s.recipes.item[s.active - 1u].name);
                if (s.remember) change();
            }
            lut_log_name(&s.lines, s.crc, s.recipes.item[s.active - 1u].name);
        }
        if (s.live && s.active && (fast() || s.previewed == s.active)) { s.phase = LIVE; break; }
        s.job = IDLE;
        next();
        break;
    case LIVE: {
        ColorLutLiveStatus v;
        if (reply->bytes != sizeof(v)) return 0;
        copy(&v, reply->data, sizeof(v));
        if (s.live && !v.on) { s.live = 0; s.view = VIEW_FAILED; break; }      /* and off with it */
        if (!s.live) {
            s.held = 0;
            if (s.view == VIEW_ENDING) s.view = VIEW_FINE;
        }
        if (s.showing) { shown_now(); break; }
        s.job = IDLE;
        next();
        break;
    }
    case SERVICE_DONE:
        s.service = 0;
        s.held = s.loaded = s.logging = s.previewed = 0;
        next();
        break;
    case RESTORE:
        s.held = s.loaded = s.previewed = 0;
        next();
        break;
    case FIT:
        break;
    default:
        return 0;
    }
    return 1;
}

/* STOP may clear the last reply before entry. Do not wait for it. Close one binding for each call, the colours first. */
static FxResult stop(const FxServiceModule *api) {
    uint64_t *const open[] = {&s.service, &s.imenu, &s.files, &s.card, &s.menu};
    s.stopping = 1u;
    s.rowing = NOT_ROWING;
    s.client.pending = 0;
    for (uint32_t i = 0; i < sizeof(open) / sizeof(*open); ++i) {
        const uint64_t handle = *open[i];
        *open[i] = 0;
        if (handle) return close(api, handle);
    }
    return fx_sdk_submit(&s.client, api, FX_S_EVENT, 0, 0, 0);
}

int fenestra_module_entry(const FxModuleServices *base) {
    if (!base || base->bytes != sizeof(FxServiceModule) || base->abi != FX_ABI) return 1;
    const FxServiceModule *api = (const FxServiceModule *)base;
    if (!api->exchange || api->service_abi != FX_SERVICE_ABI || !api->owner || !api->generation) return 2;
    if (!s.owner) {
        s.owner = api->owner;
        s.generation = api->generation;
        s.want = NONE;
        s.started = api->time_ms;
        s.fast = 1u;
        s.floats = api->capabilities & FX_SDK_SIMD ? 1u : 0u;
        live_as_usual();
    }
    if (api->owner != s.owner || api->generation != s.generation) return 3;
    if (api->event == FX_EVENT_STOP || s.stopping) return stop(api) == FX_OK ? 0 : 4;
    s.now = api->time_ms;
    if (s.client.pending) {
        /* the exchange is written again by submit() */
        static FxServiceReply reply;
        const FxResult rc = fx_sdk_take(&s.client, api, &reply);
        if (rc == FX_BUSY) return 0;
        if (rc != FX_OK || !consume(&reply)) return 5;
    }
    prepare_next();
    if (s.phase == FIT) {       /* little for each call: one that takes 100 ms is the end of the module */
        if (!s.fitting) { grade_fit_begin(&s.fit, &s.bake); s.fitting = 1u; }
        else if (grade_fit_step(&s.fit)) {
            copy(&s.grade[recipe_at()], &s.fit.best, sizeof(s.fit.best));
            s.ready[recipe_at()] = IS_READY;
            if (s.job != MAKING) { next(); prepare_next(); }        /* now it needs no cube */
            else { s.made = s.now; s.job = IDLE; s.phase = POLL; }
        }
    }
    if ((s.job == RECIPE || s.job == SHOWING) && (s.phase == READ || s.phase == FIT || s.phase == CHUNK) && s.now - s.looked >= (s.recalled ? RECALL_LOOK_MS : LOOK_MS)) s.looking = 1u;
    /* An answer without news costs a pause, so the menu is asked now and then. The row always has one, and lets the next
     * call come at once: that is also what the computation needs while the camera's service is not open. */
    const int alone = s.phase == FIT && !s.service;
    if ((s.job == MAKING && (s.phase == READ || s.phase == FIT)) || alone) {
        const int row = s.imenu && s.row_shown && !s.no_row;
        /* the five questions to the menu take longer than some steps of the computation: seldom, the row is enough */
        const uint32_t pause = s.phase == FIT && !alone ? READY_FIT_LOOK_MS : READY_LOOK_MS;
        if (s.now - s.looked >= pause || (alone && !row) || (s.job == MAKING && keep_due())) s.looking = 1u;
        else if (row && (alone || s.now - s.rowed >= ROW_MS)) s.rowing = ROW_ASK;
    }
    return submit(api) == FX_OK ? 0 : 6;
}
