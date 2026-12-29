/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef UI_DEFAULT_H
#define UI_DEFAULT_H

#include <stdbool.h>
#include "core/state.h"
#include "core/graphics.h"
#include "interfaces/keyboard.h"
#include <stdint.h>
#include "core/event.h"
#include "hwconfig.h"
#include "core/ui.h"
#ifdef CONFIG_SELFTEST
#include "interfaces/selftest.h"

/* Self test results kept for the parts page */
#define SELFTEST_ITEMS 16
#endif

// Maximum menu entry length
#define MAX_ENTRY_LEN 21
// Frequency digits
#define FREQ_DIGITS 7
// Time & Date digits
#define TIMEDATE_DIGITS 10
// Max number of UI events
#define MAX_NUM_EVENTS 16

enum uiScreen
{
    MAIN_VFO = 0,
    MAIN_VFO_INPUT,
    MAIN_MEM,
    MODE_VFO,
    MODE_MEM,
    MENU_TOP,
    MENU_BANK,
    MENU_CHANNEL,
    MENU_GPS,
    MENU_SETTINGS,
    MENU_BACKUP_RESTORE,
    MENU_BACKUP,
    MENU_RESTORE,
    MENU_INFO,
    MENU_ABOUT,
    SETTINGS_TIMEDATE,
    SETTINGS_TIMEDATE_SET,
    SETTINGS_DISPLAY,
    SETTINGS_GPS,
    SETTINGS_RADIO,
    SETTINGS_M17,
    SETTINGS_FM,
    SETTINGS_ACCESSIBILITY,
    SETTINGS_RESET2DEFAULTS,
    LOW_BAT,
    TETRA_RECENT,
    TETRA_RECENT_DETAIL,
    SETTINGS_TETRA,
    FAST_COPY,
    SPECTRUM,
    TONE_PICK,
    BCAST_FM,
    SELF_TEST,
    SETTINGS_DMR,
    CALL_HISTORY,
    CALL_HISTORY_DETAIL,
    SETTINGS_NXDN,
    SETTINGS_REPEATER,
    SPECTRUM_MENU,
    APRS_MENU,
    APRS_LIST,
    APRS_DETAIL,
    APRS_MSGS,
    SETTINGS_P25,
    P25_RECENT,
    SETTINGS_YSF,
    YSF_RECENT,
    SETTINGS_DSTAR,
    DSTAR_RECENT,
    DSTAR_REF_PICK,
    DW_MENU,
    RANGE_SCAN_MENU,
    RANGE_SCAN,
    CHEDIT_LIST,
    CHEDIT_ACTION,
    CHEDIT_FORM,
    MODE_PICK,
    PAGER_MENU,
    PAGER_LOG,
    CHEDIT_ZONES,
    CHEDIT_ZONE_ACT,
    SETTINGS_SCAN,
    UI_SCREEN_COUNT
};

/* The call history (0 on the main screens): the calls saved on the radio,
 * a page a mode (protocols/TETRA/TetraCallStore.h) */
#if defined(CONFIG_REPLAY) && defined(CONFIG_DMR_RX) \
    && defined(CONFIG_TETRA_CALLREC)
#define UI_CALL_HISTORY
#endif

/*
 * Scan: what it does after stopping on a signal, bits 0..3 of
 * settings.scanResume (Settings > Scan > Resume, PC link "scanr")
 */
enum scanResume
{
    SCAN_RESUME_CARRIER = 0, // Goes on once the signal has gone a while
    SCAN_RESUME_TIME,        // Goes on after 5 s, signal or not
    SCAN_RESUME_STOP,        // Ends the scan there
    SCAN_RESUME_TIME_2S,     // As SCAN_RESUME_TIME, after 2 s
    SCAN_RESUME_TIME_10S,
    SCAN_RESUME_TIME_15S,
    SCAN_RESUME_TIME_30S,
    SCAN_RESUME_NUM
};
#define SCAN_RESUME_MASK 0x0Fu

/* How long each channel is listened to, bits 4..5 of settings.scanResume
 * (Settings > Scan > Speed, PC link "scansp"): fast, normal, slow */
#define SCAN_SPEED_SHIFT 4
#define SCAN_SPEED_MASK 0x30u
#define SCAN_SPEED_NUM 3

enum SetRxTx
{
    SET_RX = 0,
    SET_TX
};

// This enum is needed to have item numbers that match
// menu elements even if some elements may be missing (GPS)
enum menuItems
{
    M_CHANNEL = 0,
#ifdef CONFIG_MEMCH
    M_ZONE,
#endif
#ifndef CONFIG_CHLIST
    M_BANK,   /* The channel list has no banks */
#endif
#ifdef CONFIG_MEMCH
    M_CHEDIT,
#endif
    M_DUALWATCH,
#ifdef CONFIG_SPECTRUM
    M_SPECTRUM,
#endif
#ifdef CONFIG_SCAN
    M_RANGE_SCAN,
#endif
#ifdef CONFIG_APRS
    M_APRS,
#endif
#ifdef CONFIG_PAGER
    M_PAGER,
#endif
    M_SETTINGS,
#ifdef CONFIG_BCAST_FM
    M_BCAST,
#endif
#ifdef CONFIG_GPS
    M_GPS,
#endif
#ifdef CONFIG_SELFTEST
    M_SELF_TEST,
#endif
    M_INFO,
    M_ABOUT
};

enum settingsItems
{
    S_DISPLAY = 0,
#ifdef CONFIG_RTC
    S_TIMEDATE,
#endif
#ifdef CONFIG_GPS
    S_GPS,
#endif
    S_RADIO,
    S_REPEATER,
#ifdef CONFIG_SCAN
    S_SCAN,
#endif
#ifdef CONFIG_M17
    S_M17,
#endif
    S_FM,
#ifdef CONFIG_TETRA
    S_TETRA,
#endif
#ifdef CONFIG_DMR_RX
    S_DMR,
#endif
#ifdef CONFIG_NXDN_RX
    S_NXDN,
#endif
#ifdef CONFIG_P25
    S_P25,
#endif
#ifdef CONFIG_YSF_TX
    S_YSF,
#endif
#ifdef CONFIG_DSTAR
    S_DSTAR,
#endif
    S_ACCESSIBILITY,
    S_RESET2DEFAULTS,
};

enum backupRestoreItems
{
    BR_BACKUP = 0,
    BR_RESTORE
};

enum displayItems
{
#ifdef CONFIG_SCREEN_BRIGHTNESS
    D_BRIGHTNESS = 0,
#endif
#ifdef CONFIG_SCREEN_CONTRAST
    D_CONTRAST,
#endif
    D_TIMER,
    D_DIM_TIMER,
    D_DIM_LEVEL,
    D_BATTERY
};

#ifdef CONFIG_GPS
enum settingsGPSItems
{
    G_ENABLED = 0,
#ifdef CONFIG_RTC
    G_SET_TIME,
    G_TIMEZONE
#endif
};
#endif

enum settingsAccessibilityItems
{
    A_MACRO_LATCH = 0,
    A_LEVEL,
    A_PHONETIC,
};

#ifdef CONFIG_TETRA
enum settingsTetraItems
{
    T_FOLLOW = 0,
    T_JOIN,
    T_ROAM,
    T_ALARM_BEEP,
    T_KEEP_FILTER,
    T_LAST_CALL,
#ifdef CONFIG_TETRA_CALLREC
    T_SAVE_CALLS,
#endif
#ifdef CONFIG_TETRA_AFC
    T_AFC,
#endif
    T_CLEAR_IGNORED,
};
#endif

enum progKeyAction
{
    PKEY_DEFAULT = 0,
    PKEY_TORCH,
    PKEY_MONITOR,
    PKEY_REPLAY,
    PKEY_SCAN,
    PKEY_POWER,
    PKEY_MODE_PICK,
    PKEY_BAND_SCOPE,
    PKEY_LOCK,
    PKEY_DUAL_WATCH,
    PKEY_NONE,
    PKEY_ZONES,                   // saved values: only add before COUNT
    PKEY_COUNT
};

enum settingsRadioItems
{
    R_OFFSET,
    R_DIRECTION,
    R_POWER,
    R_STEP,
    R_TX_TIMEOUT,
    R_FM_BCL,
#ifdef CONFIG_ROGER_BEEP
    R_TALK_PERMIT,
    R_ROGER_BEEP,
#endif
#ifdef CONFIG_VOX
    R_VOX,
    R_VOX_DELAY,
#endif
#ifdef CONFIG_SCAN
    R_SCAN_RESUME,
    R_SCAN_MODES,
    R_SCAN_SPEED,
#endif
    R_DIG_RX_BOOST,
    R_DIG_MIC_GAIN,
    R_STARTUP_SND,
    R_KEY_BEEP,
    R_P1_SHORT,
    R_P1_LONG,
    R_P2_SHORT,
    R_P2_LONG,
};

enum settingsM17Items
{
    M17_CALLSIGN = 0,
    M17_METATEXT,
    M17_CAN,
    M17_CAN_RX,
#ifdef CONFIG_TETRA_CALLREC
    M17_SAVE_CALLS,
#endif
};

/* Full scale of the transmit power meters, hundreds of mW */
#ifdef PLATFORM_C62
#define UI_POWER_MAX 100
#else
#define UI_POWER_MAX 50
#endif

enum settingsFMItems
{
    FM_SQUELCH = 0,
#ifdef CONFIG_RX_NR
    FM_NR_FM,
#endif
    FM_WIDTH,
    FM_TX_TONE,
    FM_RX_TONE,
    FM_TSQ,
#ifdef CONFIG_DTMF
    FM_TX_HASH,
#endif
#ifdef CONFIG_TETRA_CALLREC
    FM_SAVE_CALLS,
#endif
#ifdef CONFIG_RX_NR
    FM_NR_AM,
#endif
};

#ifdef CONFIG_NXDN_RX
enum settingsNxdnItems
{
    NXDN_FOLLOW = 0,
    NXDN_ENCRYPTED,
#ifdef CONFIG_NXDN_TX
    NXDN_TX_ID,
    NXDN_ADMIT,
#endif
#ifdef CONFIG_TETRA_CALLREC
    NXDN_SAVE_CALLS,
#endif
};
#endif

#ifdef CONFIG_DMR_RX
enum settingsDmrItems
{
    DMR_TG_FILTER = 0,
    DMR_HIDE_ENC,
#ifdef CONFIG_DMR_TX
    DMR_TX_CC_FOLLOW,
    DMR_TX_ID,
    DMR_ADMIT,
#endif
#ifdef CONFIG_TETRA_CALLREC
    DMR_SAVE_CALLS,
#endif
};
#endif

#ifdef CONFIG_P25
enum settingsP25Items
{
    P25_S_FOLLOW = 0,
    P25_S_ENC,
    P25_S_TG_LIST,
    P25_S_CLEAR_LO,
    P25_S_HANG,
    P25_S_EMERG,
    P25_S_PRIV,
#ifdef CONFIG_P25_TX
    P25_S_TX_ID,
#endif
};
#endif

#ifdef CONFIG_YSF_TX
enum settingsYsfItems
{
    S_YSF_CALLSIGN = 0,
    S_YSF_RADIO_ID,
};
#endif

#ifdef CONFIG_DSTAR
enum settingsDstarItems
{
#ifdef CONFIG_DSTAR_TX
    S_DSTAR_CALLSIGN = 0,
    S_DSTAR_HOTSPOT,
    S_DSTAR_UR,
    S_DSTAR_RPT1,
    S_DSTAR_RPT2,
    S_DSTAR_TEXT,
#else
    S_DSTAR_MODE = 0,
#endif
};
#endif

#ifdef CONFIG_APRS
enum aprsMenuItems
{
    APRS_M_START = 0,
    APRS_M_PRESET,
    APRS_M_CUSTOM,
    APRS_M_CALL,
    APRS_M_SSID,
    APRS_M_POS,
    APRS_M_SYM,
    APRS_M_PATH,
    APRS_M_MSG,
    APRS_M_AUTO_BCN,
    APRS_M_NUM
};
#endif

#ifdef CONFIG_PAGER
enum pagerMenuItems
{
    PAGER_M_START = 0,
    PAGER_M_PROTO,
    PAGER_M_SPEED,
    PAGER_M_FREQ,
    PAGER_M_NUM
};
#endif

#ifdef CONFIG_MEMCH
/* On-radio Channel Editor actions (Menu > Channel edit) */
enum cheditActions
{
    CHEDIT_ACT_EDIT = 0,
    CHEDIT_ACT_SAVE_VFO,
    CHEDIT_ACT_GOTO,
    CHEDIT_ACT_DELETE,
    CHEDIT_ACT_EDIT_VFO,          // The VFO's own block, on MAIN_VFO only
    CHEDIT_ACT_NUM
};

/* Channel edit, on a zone */
enum zoneActions
{
    ZONE_ACT_OPEN = 0,            // Its 100 slots
    ZONE_ACT_RENAME,
    ZONE_ACT_USE,                 // Make it the current zone
    ZONE_ACT_NUM
};

/* Logical field IDs in CHEDIT_FORM (dynamic rows by channel mode) */
enum cheditField
{
    CHEDIT_F_NAME = 0,
    CHEDIT_F_MODE,
    CHEDIT_F_RX_FREQ,
    CHEDIT_F_TX_FREQ,
    CHEDIT_F_WIDTH,
    CHEDIT_F_POWER,
    CHEDIT_F_RX_ONLY,
    CHEDIT_F_FM_RX_TONE,
    CHEDIT_F_FM_TX_TONE,
    CHEDIT_F_DMR_CC,
    CHEDIT_F_DMR_SLOT,
    CHEDIT_F_DMR_TX_TG,
    CHEDIT_F_DMR_CALL,
    CHEDIT_F_NXDN_RAN,
    CHEDIT_F_NXDN_TX_TG,
    CHEDIT_F_P25_NAC,
    CHEDIT_F_P25_TX_TG,
    CHEDIT_F_YSF_DGID,
    CHEDIT_F_YSF_TX_DGID,
    CHEDIT_F_M17_CAN,
    CHEDIT_F_SAVE
};
#endif

/**
 * Struct containing a set of positions and sizes that get
 * calculated for the selected display size.
 * Using these parameters make the UI automatically adapt
 * To displays of different sizes
 */
typedef struct layout_t
{
    uint16_t hline_h;
    uint16_t top_h;
    uint16_t line1_h;
    uint16_t line2_h;
    uint16_t line3_h;
    uint16_t line3_large_h;
    uint16_t line4_h;
    uint16_t menu_h;
    uint16_t bottom_h;
    uint16_t bottom_pad;
    uint16_t status_v_pad;
    uint16_t horizontal_pad;
    uint16_t text_v_offset;
    point_t top_pos;
    point_t line1_pos;
    point_t line2_pos;
    point_t line3_pos;
    point_t line3_large_pos;
    point_t line4_pos;
    point_t bottom_pos;
    fontSize_t top_font;
    symbolSize_t top_symbol_size;
    fontSize_t line1_font;
    symbolSize_t line1_symbol_size;
    fontSize_t line2_font;
    symbolSize_t line2_symbol_size;
    fontSize_t line3_font;
    symbolSize_t line3_symbol_size;
    fontSize_t line3_large_font;
    fontSize_t line4_font;
    symbolSize_t line4_symbol_size;
    fontSize_t bottom_font;
    fontSize_t input_font;
    fontSize_t menu_font;
    fontSize_t message_font;
} layout_t;

/**
 * This structs contains state variables internal to the
 * UI that need to be kept between executions of the UI
 * This state does not need to be saved on device poweroff
 */
typedef struct ui_state_t
{
    // Index of the currently selected menu entry
    uint8_t menu_selected;
    // If true we can change a menu entry value with UP/DOWN
    bool edit_mode;
    bool input_locked;
    // Variables used for VFO input
    uint8_t input_number;
    uint8_t input_position;
    uint8_t input_set;
    long long last_keypress;
    freq_t new_rx_frequency;
    freq_t new_tx_frequency;
    char new_rx_freq_buf[14];
    char new_tx_freq_buf[14];
    size_t m17_meta_text_scroll_position;
    long long m17_meta_text_last_scroll_tick;
    char new_meta_text[53];
    bool edit_meta_text;
#ifdef CONFIG_RTC
    // Variables used for Time & Date input
    datetime_t new_timedate;
    char new_date_buf[9];
    char new_time_buf[9];
#endif
    char new_callsign[10];
    freq_t new_offset;
    // Memory channel number being typed, 0 digits when none
    uint16_t ch_entry;
    uint8_t ch_entry_digits;
    long long ch_entry_tick;
    // Which state to return to when we exit menu
    uint8_t last_main_state;
    // Menu > Channels: 0 while the modes are listed, else the mode listed
    // plus 1 (its channels)
    uint8_t channel_mode;
    uint16_t channel_selected;
    // Call history: the saved call shown, the mode listed, and the screen
    // to go back to
    uint32_t history_seq;
    uint8_t history_mode;
    uint8_t history_back;
#ifdef CONFIG_MEMCH
    // Menu > Channel edit: full on-radio channel editor state
    char new_name[16];
    uint16_t chedit_slot;         // 0..1999: its zone is the one listed
    bool chedit_pick;             // Menu > Zone: CHEDIT_ZONES picks one
    bool chedit_from_key;         // opened by P1 / P2: back to main
    uint8_t chedit_action;
    uint8_t chedit_row;
    bool chedit_delete_armed;
    bool chedit_overwrite_armed;
    bool chedit_naming;
    bool chedit_hex_edit;
    bool chedit_vfo;              // CHEDIT_FORM edits the VFO, not a slot
    uint16_t chedit_jump;
    uint8_t chedit_jump_digits;
    long long chedit_jump_tick;
#endif
    // Tone picker: TX, RX, or both (TSQ), the kind selected (TP_KIND_...),
    // whether its list is open, the choice selected in it (_ui_tonePick...()),
    // digits typed to jump and when the last one was
    bool tone_pick_tx;
    bool tone_pick_both;
    uint8_t tone_pick_kind;
    bool tone_pick_list;
    uint16_t tone_pick_pos;
    char tone_pick_digits[5]; // 2541 for 254.1 Hz
    long long tone_pick_tick;
    // Mode picker selection
    uint8_t mode_pick_sel;
    // Torch LED state (for top-bar indicator)
    bool torch_on;
#ifdef CONFIG_P25
    // P25 recent calls detail overlay toggle
    bool p25_recent_detail;
#endif
#ifdef CONFIG_DSTAR
    // Compact D-STAR reflector picker state
    uint8_t dstar_ref_field;
    uint8_t dstar_ref_prefix;
    uint16_t dstar_ref_num;
    uint8_t dstar_ref_mod;
#endif
#ifdef CONFIG_SELFTEST
    // Self test: the page (SELFTEST_PAGE_...), the first line shown, the
    // results of the checks, and on the keys page the keys seen so far,
    // the last ones pressed and whether long
    uint8_t selftest_page;
    uint16_t selftest_scroll;
    uint8_t selftest_count;
    struct selftestItem selftest_items[SELFTEST_ITEMS];
    uint32_t selftest_keys_seen;
    uint32_t selftest_keys_last;
    bool selftest_keys_long;
#endif
#ifdef CONFIG_TETRA_CALLREC
    // A saved call's delete waiting for a second long press
    bool saved_delete_armed;
#endif
#ifdef CONFIG_SCAN
    // FM scan: running, its direction (+1 or -1), listening or stopped on a
    // signal, when it last hopped or stopped, when the squelch was last
    // open, checks in a row with the squelch open, and memory channels
    bool scan_on;
    int8_t scan_dir;
    bool scan_stopped;
    long long scan_tick;
    long long scan_heard;
    uint8_t scan_opens;
    uint16_t scan_count;
    uint8_t scan_mode;     // Mode it started in: its channels are scanned
    bool scan_switched;    // The last hop changed the mode: longer settle
    int16_t scan_from_index; // Where it started: memory channel, or ...
    channel_t scan_from;     // ... the VFO channel
    // Custom Range Scanner (Menu > Range scan)
    bool rscan_busy;
    int8_t rscan_dir;
    long long rscan_tick;
    long long rscan_stop_tick;
    channel_t rscan_saved;
    uint8_t rscan_saved_scr;
    uint16_t rscan_tone;
    uint16_t rscan_cand_tone;
    uint8_t rscan_cand_hits;
#endif
#ifdef CONFIG_BCAST_FM
    // Broadcast FM screen: digits of a frequency being typed, a number or
    // arrow key waiting for its release (its long press does more), and a
    // short message ("saved P3") with when it was shown
    char bcast_digits[5];
    uint32_t bcast_pending;
    const char *bcast_note;
    long long bcast_note_tick;
#endif
#ifdef CONFIG_SPECTRUM
    // Spectrum view: the frequency in the middle and the zoom; Band scope:
    // the pan step (0 = Auto, 1..n = freq_steps[idx-1]) and whether it opened
    // the view; the frequency listened to, and the one to give back on leaving
    uint32_t spec_center;
    uint32_t spec_cursor;
    freq_t spec_rx;
    freq_t spec_tx;
    uint8_t spec_zoom;
    uint8_t spec_step_index;
    bool spec_from_menu;
    bool spec_peak_hold;
#endif
#ifdef CONFIG_APRS
    // APRS detail: the station shown, and how many lines it is scrolled
    char aprs_call[10];
    uint8_t aprs_scroll;
    // APRS heard list cursor tracked by callsign
    char aprs_cursor_call[10];
    // APRS messaging inbox & canned reply picker
    uint8_t aprs_msg_sel;
    bool aprs_reply_open;
    uint8_t aprs_reply_sel;
    // APRS lat/lon keypad editor (0=lat, 1=lon)
    uint8_t aprs_pos_field;
    char aprs_pos_buf[12];
    // APRS auto-beacon next tick
    long long aprs_bcn_next_tick;
#endif
#ifdef CONFIG_PAGER
    // Pager log: how many text lines it is scrolled down
    uint16_t pager_scroll;
#endif
    // Dual-Watch / Priority Channel (Menu > Dual watch)
    bool dw_active;
    bool dw_holding;
    freq_t dw_saved_rx;
    freq_t dw_saved_tx;
    long long dw_tick;
#if defined(CONFIG_UI_NO_KEYBOARD)
    uint8_t macro_menu_selected;
#endif // UI_NO_KEYBOARD
}
ui_state_t;

#ifdef CONFIG_SPECTRUM
/* Spectrum view zooms (ui_modes.c): the first is the narrowest */
#define SPECTRUM_ZOOMS 8
#define SPECTRUM_ZOOM_START 3

struct spectrumSweep;

/** @return the distance between the points at a zoom, Hz. */
uint32_t _ui_spectrumStep(uint8_t zoom);

/** @return the strongest point of a sweep, or -1 before the first. */
int _ui_spectrumPeak(const struct spectrumSweep *s);

/** Clear the peak-hold trace (on view/zoom change or toggle). */
void _ui_spectrumPeakClear(void);
#endif

#ifdef CONFIG_APRS
/** @return the aprs_presets[] index of the APRS frequency, -1 for none. */
int _ui_aprsPreset(void);
#endif

#ifdef CONFIG_SELFTEST
/* Self test pages */
enum {
    SELFTEST_PAGE_PARTS = 0, /**< Each part answers or not */
    SELFTEST_PAGE_LIVE,      /**< Signal, battery, audio levels, now */
    SELFTEST_PAGE_KEYS,      /**< Each key, lit once pressed */
    SELFTEST_PAGE_REGS,      /**< Radio chip registers */
    SELFTEST_PAGES
};

/** Draw the self test (ui_menu.c). */
void _ui_drawSelfTest(ui_state_t *ui_state);
#endif

#ifdef CONFIG_TETRA
/* Calls heard and saved, as one list (_ui_callList()) */
#define UI_CALLS_MAX 48

struct uiCall {
    uint8_t mode;      /**< enum opmode */
    uint32_t dst;      /**< Called talkgroup or radio, 0 if unknown; FM:
                            the frequency; M17: the callsign's low 32 bits */
    uint32_t src;      /**< Who talked, 0 if unknown */
    uint16_t dstHi;    /**< M17: the callsigns' high 16 bits */
    uint16_t srcHi;
    bool group;        /**< Group call */
    bool encrypted;    /**< Encryption was signalled */
    bool voice;        /**< Clear speech was heard */
    int8_t recent;     /**< Index in the recent calls, -1 if not there */
    long long tick;    /**< Last heard since power on, 0 if before */
    long long first;   /**< First heard since power on, 0 if not known */
    uint16_t heard;    /**< Transmissions heard, 0 if not known */
    bool saved;        /**< A recording is kept */
    uint32_t seq;      /**< Its number in the store */
    uint32_t frames;   /**< Its frame slots (callStore_slotUs()) */
    uint16_t year;     /**< Its start, network time; 0 if not known */
    uint16_t day;      /**< Day of the year, 0 for 1 January */
    uint32_t sec;      /**< Seconds since midnight */
};

/**
 * The calls of the mode listed (_ui_callListMode()), newest first. TETRA:
 * the calls heard since power on and the calls saved on the radio, as one
 * list, a saved call heard since power on the same row as its call, older
 * saved calls after. The other modes: their saved calls.
 *
 * @param out: the list.
 * @param max: room in it.
 * @return the number of calls.
 */
uint16_t _ui_callList(struct uiCall *out, uint16_t max);

/**
 * One call of _ui_callList().
 *
 * @return false if there are not that many.
 */
bool _ui_callAt(uint16_t n, struct uiCall *out);

/** @return the number of calls in _ui_callList(). */
uint16_t _ui_callCount(void);

/** The mode whose calls are listed (enum opmode); TETRA at first. */
void _ui_callListMode(uint8_t mode);

/** @return the mode whose calls are listed. */
uint8_t _ui_callListModeGet(void);
#endif

/**
 * First row of a list on screen: the list scrolls only when the selection
 * would leave the screen, so moving back up moves the selection bar, not
 * the list.
 *
 * @param sel: selected row.
 * @param rows: rows on the screen.
 * @param count: rows in the list, 0 if not known.
 * @return the first row to draw.
 */
uint16_t _ui_listFirst(uint16_t sel, uint16_t rows, uint16_t count);

extern layout_t layout;
extern state_t last_state;
extern bool    macro_latched;
extern const char *menu_items[];
extern const char *settings_items[];
extern const char *display_items[];
extern const char *settings_gps_items[];
extern const char *settings_radio_items[];
extern const char *settings_m17_items[];
extern const char *settings_fm_items[];
extern const char * settings_accessibility_items[];
#ifdef CONFIG_TETRA
extern const char *settings_tetra_items[];
extern const uint8_t settings_tetra_num;
#endif
/**
 * The Settings menu item on a row: the modes first, the one in use at the
 * top, then the rest.
 *
 * @param row: the row shown.
 * @param mode: the mode in use.
 * @return enum settingsItems.
 */
uint8_t _ui_settingsItemAt(uint8_t row, uint8_t mode);
#ifdef CONFIG_DMR_RX
extern const char *settings_dmr_items[];
extern const uint8_t settings_dmr_num;
#endif
#ifdef CONFIG_NXDN_RX
extern const uint8_t settings_nxdn_num;
#endif
#ifdef CONFIG_P25
extern const char *settings_p25_items[];
extern const uint8_t settings_p25_num;
#endif
#ifdef CONFIG_YSF_TX
extern const char *settings_ysf_items[];
extern const uint8_t settings_ysf_num;
#endif
#ifdef CONFIG_DSTAR
extern const char *settings_dstar_items[];
extern const uint8_t settings_dstar_num;
#endif
#ifdef CONFIG_MEMCH
extern channel_t ui_chedit_ch;
/** Memory mode index of the current zone's first channel */
int32_t _ui_zoneBase(void);
/** A saved channel's name on the screen: "Z2-15", zone then slot */
void _ui_slotLabel(char *buf, size_t len, uint16_t slot);
uint8_t _ui_cheditFormCount(void);
uint8_t _ui_cheditFormField(uint8_t row);
uint8_t _ui_cheditActionCount(void);
uint8_t _ui_cheditActionAt(uint8_t row);
#endif
void _ui_freqTyped(char *buf, const ui_state_t *ui);
void _ui_channelCacheInvalidate(void);
void _ui_drawModePick(ui_state_t *ui_state);
const char *_ui_progKeyName(uint8_t action);
#ifdef CONFIG_APRS
void _ui_drawAprsMsgs(ui_state_t *ui_state);
#endif
#ifdef CONFIG_PAGER
void _ui_drawPagerMenu(ui_state_t *ui_state);
void _ui_drawPagerLog(ui_state_t *ui_state);
#endif
#ifdef CONFIG_DSTAR
void _ui_drawDstarRefPick(ui_state_t *ui_state);
#endif
extern const char *backup_restore_items[];

/**
 * A channel's FM tone as text: a CTCSS tone, e.g. 88.5, or a DCS code,
 * e.g. D023N (CONFIG_DCS).
 */
void _ui_toneName(char *buf, size_t len, uint8_t index, bool dcs, bool inv);

/**
 * Step an FM tone through the CTCSS tones, then (CONFIG_DCS) the DCS codes,
 * normal then inverted.
 */
void _ui_stepTone(uint8_t *index, bool *dcs, bool *inv, int step);

/*
 * Tone picker: the kind first, then its tones or codes. Every choice has a
 * position: Off, the CTCSS tones, then the DCS codes normal and inverted.
 */

enum {
    TP_KIND_OFF = 0,
    TP_KIND_CTCSS,
    TP_KIND_DCS,     //< CONFIG_DCS
    TP_KIND_DCS_INV, //< CONFIG_DCS
};

/** @return the number of choices. */
uint16_t _ui_tonePickCount(void);

/** @return the number of kinds: Off, CTCSS, with CONFIG_DCS DCS normal and
 * inverted. */
uint8_t _ui_tonePickKinds(void);

/** @return the first position of a kind. */
uint16_t _ui_tonePickStart(uint8_t kind);

/** @return the position after the last of a kind. */
uint16_t _ui_tonePickEnd(uint8_t kind);

/** @return the kind of a position. */
uint8_t _ui_tonePickKind(uint16_t pos);

/** @return the position of a channel's tone setting. */
uint16_t _ui_tonePickPos(bool enabled, uint8_t index, bool dcs, bool inv);

/** The tone setting at a position. */
void _ui_tonePickGet(uint16_t pos, bool *enabled, uint8_t *index, bool *dcs,
                     bool *inv);

/**
 * @param kind: the kind searched.
 * @param digits: digits typed: the whole Hz of a CTCSS tone, or the octal
 * digits of a DCS code.
 * @return the first position of the kind starting with them, or -1.
 */
int _ui_tonePickFind(uint8_t kind, const char *digits);

/** Draw the picker. */
void _ui_drawTonePick(ui_state_t *ui_state);
extern const char *info_items[];
extern const char *authors[];
extern const uint8_t menu_num;
extern const uint8_t settings_num;
extern const uint8_t display_num;
extern const uint8_t settings_gps_num;
extern const uint8_t settings_radio_num;

/**
 * Settings > Radio, Repeater and Scan show the items of
 * enum settingsRadioItems: Repeater the offset and its direction, Scan the
 * scan's, Radio the others.
 *
 * @param screen: SETTINGS_RADIO, SETTINGS_REPEATER or SETTINGS_SCAN.
 * @param row: the row shown.
 * @return the item, enum settingsRadioItems.
 */
uint8_t _ui_radioItemAt(uint8_t screen, uint8_t row);

/** @return the rows of Settings > Radio, Repeater or Scan */
uint8_t _ui_radioRows(uint8_t screen);
extern const uint8_t settings_m17_num;
extern const uint8_t settings_fm_num;
extern const uint8_t settings_accessibility_num;
extern const uint8_t backup_restore_num;
extern const uint8_t info_num;
extern const uint8_t author_num;
extern const color_t color_black;
extern const color_t color_grey;
extern const color_t color_white;
extern const color_t yellow_fab413;

/*
 * ===================== Ultra 62 design system ==============================
 *
 * One dark theme for every screen. Colour tokens come in two forms:
 * UI_INIT_<NAME> is an initialiser (for static const tables),
 * UI_COLOR_<NAME> is a color_t value (for calls). On displays that are not
 * RGB565 every surface is blank and every ink is white, so the same code
 * stays readable in black and white.
 *
 * Rules:
 *  - Background is GFX_COLOR_BG (gfx_clearScreen() paints it). Erase with
 *    UI_COLOR_BG, never with black.
 *  - Ink: TEXT for content, TEXT_2 for labels and values, TEXT_3 for hints,
 *    units and disabled items. Pure white is not used for body text.
 *  - One accent (cyan) for focus and selection. Semantic colours only where
 *    they mean something: RX green, TX red, WARN amber, BRAND gold.
 *  - Coloured fills are tinted (_ui_tint()), never saturated blocks: a
 *    badge is a dark tint of its colour with the colour as ink.
 *  - Lines are 1 px HAIRLINEs; cards and highlights have rounded corners
 *    (UI_RADIUS).
 */
#ifdef CONFIG_PIX_FMT_RGB565
#define UI_INIT_BG        GFX_BG_INIT             /* Screen background     */
#define UI_INIT_SURFACE   {  20,  26,  36, 255 }  /* Bars, cards           */
#define UI_INIT_SURFACE_2 {  32,  40,  54, 255 }  /* Raised, pressed       */
#define UI_INIT_HAIRLINE  {  46,  56,  72, 255 }  /* Dividers, borders     */
#define UI_INIT_TRACK     {  28,  35,  47, 255 }  /* Empty meter/scroll    */
#define UI_INIT_TEXT      { 236, 240, 245, 255 }  /* Primary ink           */
#define UI_INIT_TEXT_2    { 152, 163, 178, 255 }  /* Secondary ink         */
#define UI_INIT_TEXT_3    {  96, 108, 124, 255 }  /* Tertiary ink, hints   */
#define UI_INIT_ACCENT    {  56, 200, 236, 255 }  /* Focus, selection      */
#define UI_INIT_SEL       {  18,  50,  64, 255 }  /* Selected row fill     */
#define UI_INIT_RX        {  64, 214, 150, 255 }  /* Receive, on, good     */
#define UI_INIT_TX        { 246,  84,  76, 255 }  /* Transmit, error       */
#define UI_INIT_WARN      { 250, 190,  50, 255 }  /* Warning, editing      */
#define UI_INIT_BRAND     { 255, 178,  36, 255 }  /* Ultra 62 gold         */
#else
#define UI_INIT_BG        GFX_BG_INIT
#define UI_INIT_SURFACE   {   0,   0,   0, 255 }
#define UI_INIT_SURFACE_2 {   0,   0,   0, 255 }
#define UI_INIT_HAIRLINE  { 255, 255, 255, 255 }
#define UI_INIT_TRACK     {   0,   0,   0, 255 }
#define UI_INIT_TEXT      { 255, 255, 255, 255 }
#define UI_INIT_TEXT_2    { 255, 255, 255, 255 }
#define UI_INIT_TEXT_3    { 255, 255, 255, 255 }
#define UI_INIT_ACCENT    { 255, 255, 255, 255 }
#define UI_INIT_SEL       {   0,   0,   0, 255 }
#define UI_INIT_RX        { 255, 255, 255, 255 }
#define UI_INIT_TX        { 255, 255, 255, 255 }
#define UI_INIT_WARN      { 255, 255, 255, 255 }
#define UI_INIT_BRAND     { 255, 255, 255, 255 }
#endif

#define UI_COLOR_BG        ((color_t)UI_INIT_BG)
#define UI_COLOR_SURFACE   ((color_t)UI_INIT_SURFACE)
#define UI_COLOR_SURFACE_2 ((color_t)UI_INIT_SURFACE_2)
#define UI_COLOR_HAIRLINE  ((color_t)UI_INIT_HAIRLINE)
#define UI_COLOR_TRACK     ((color_t)UI_INIT_TRACK)
#define UI_COLOR_TEXT      ((color_t)UI_INIT_TEXT)
#define UI_COLOR_TEXT_2    ((color_t)UI_INIT_TEXT_2)
#define UI_COLOR_TEXT_3    ((color_t)UI_INIT_TEXT_3)
#define UI_COLOR_ACCENT    ((color_t)UI_INIT_ACCENT)
#define UI_COLOR_SEL       ((color_t)UI_INIT_SEL)
#define UI_COLOR_RX        ((color_t)UI_INIT_RX)
#define UI_COLOR_TX        ((color_t)UI_INIT_TX)
#define UI_COLOR_WARN      ((color_t)UI_INIT_WARN)
#define UI_COLOR_BRAND     ((color_t)UI_INIT_BRAND)

/*
 * Layout grid. 160x128 (and taller) screens:
 *
 *   y 0..15    top bar (UI_TOPBAR_H), SURFACE, title/status on baseline 12
 *   y 16       hairline
 *   y 17..     content (UI_CONTENT_Y); lists start at UI_LIST_Y
 *   rows       UI_ROW_H tall, text baseline at row top + UI_ROW_BASELINE
 *   y 116..127 optional hint bar (UI_HINTBAR_H), hairline on its top row
 *   x          text at UI_MARGIN from each side; scrollbar in the last
 *              UI_SCROLLBAR_W columns
 */
#if CONFIG_SCREEN_HEIGHT > 127
#define UI_TOPBAR_H      16   /* Top bar rows 0..15, hairline on row 16   */
#define UI_TOPBAR_BASE   12   /* Baseline of 8 pt text in the top bar     */
#define UI_TOPBAR_BASE_S 11   /* Baseline of 6 pt text in the top bar     */
#define UI_ROW_H         18   /* List row height                          */
#define UI_ROW_BASELINE  12   /* 8 pt baseline inside a row               */
#define UI_HINTBAR_H     12   /* Bottom hint bar                          */
#define UI_MARGIN        6    /* Text margin left and right               */
#define UI_GAP           4    /* Space between neighbouring items         */
#define UI_RADIUS        3    /* Corners of cards and highlights          */
#define UI_PILL_H        12   /* Badge height with 6 pt text              */
#else
#define UI_TOPBAR_H      11
#define UI_TOPBAR_BASE   9
#define UI_TOPBAR_BASE_S 9
#define UI_ROW_H         10
#define UI_ROW_BASELINE  8
#define UI_HINTBAR_H     9
#define UI_MARGIN        2
#define UI_GAP           2
#define UI_RADIUS        1
#define UI_PILL_H        9
#endif
#define UI_SCREEN_W      CONFIG_SCREEN_WIDTH
#define UI_SCREEN_H      CONFIG_SCREEN_HEIGHT
#define UI_CONTENT_Y     (UI_TOPBAR_H + 1)        /* First row under bar   */
#define UI_LIST_Y        (UI_TOPBAR_H + 2)        /* First list row top    */
#define UI_HINTBAR_Y     (UI_SCREEN_H - UI_HINTBAR_H)
#define UI_SCROLLBAR_W   4    /* Columns kept free for the scrollbar      */
#define UI_RAIL_W        2    /* Accent rail of a selected row            */

/** @return rows of UI_ROW_H that fit from UI_LIST_Y to bottom (y excl.) */
#define UI_LIST_ROWS(bottom) (((bottom) - UI_LIST_Y) / UI_ROW_H)

/* Badge kinds, _ui_drawBadge() */
enum uiBadge
{
    UI_BADGE_NEUTRAL = 0, /**< Grey: plain information            */
    UI_BADGE_ACCENT,      /**< Cyan: the active/selected thing    */
    UI_BADGE_RX,          /**< Green: receiving, on, good         */
    UI_BADGE_TX,          /**< Red: transmitting, error           */
    UI_BADGE_WARN,        /**< Amber: attention, editing          */
    UI_BADGE_BRAND,       /**< Gold                               */
    UI_BADGE_SOLID,       /**< Accent fill with dark ink: strong  */
};

/**
 * A colour laid over the background: amount 0 is the background, 255 the
 * colour. Use for tinted fills, e.g. _ui_tint(UI_COLOR_RX, 56).
 */
color_t _ui_tint(color_t c, uint8_t amount);

/**
 * Traffic light: RX green from good up, WARN amber from fair up, else TX
 * red. (Pass good < fair for "lower is better" values.)
 */
color_t _ui_levelColor(uint16_t value, uint16_t good, uint16_t fair);

/** Battery fill colour: green, amber under 50 %, red under 20 %, accent
 * while charging. */
color_t _ui_batteryColor(uint8_t charge, bool charging);

/**
 * The top bar background: SURFACE rows 0..UI_TOPBAR_H-1 and the hairline
 * under it. Every screen with a top bar starts with this (main screens
 * then add their status items; menus use _ui_drawHeader()).
 */
void _ui_drawTopBar(void);

/**
 * A page header: clears the screen, draws the top bar with the title left
 * (8 pt, TEXT) under-lined in ACCENT, and "index/count" right in TEXT_3.
 *
 * @param title: page title.
 * @param index: selected item, 0 based (shown + 1).
 * @param count: items; 0 or 1 hides the counter.
 */
void _ui_drawHeader(const char *title, uint16_t index, uint16_t count);

/**
 * The background of a list row and the ink to write it in. Selected: a
 * SEL tinted rounded bar with an ACCENT rail on its left; editing: an
 * outlined bar in WARN. B/W screens: the classic inverted bar.
 *
 * @param top: top row of the list row (UI_LIST_Y + n * UI_ROW_H).
 * @param selected: the row has the focus.
 * @param editing: its value is being changed.
 * @param scrollbar: a scrollbar is drawn (the bar stops short of it).
 * @return the ink for the row's label (TEXT, or black on a B/W bar).
 */
color_t _ui_drawListRow(int16_t top, bool selected, bool editing,
                        bool scrollbar);

/**
 * As _ui_drawListRow(), for a row of any height (two-line rows: e.g.
 * 2 * UI_ROW_H - 4). Rows over 12 px keep 1 px clear above and below.
 */
color_t _ui_drawListRowH(int16_t top, uint16_t height, bool selected,
                         bool editing, bool scrollbar);

/**
 * A list row with a label left and a value right, at UI_MARGIN. The value
 * goes a font size smaller, then the label is cut with "..", so they never
 * overlap. Draws the row background too (_ui_drawListRow()).
 *
 * @param top: top of the row.
 * @param label: label text (may be shortened in place: give a buffer).
 * @param value: value text, NULL or "" for none.
 * @param selected, editing, scrollbar: as _ui_drawListRow().
 */
void _ui_drawListItem(int16_t top, char *label, const char *value,
                      bool selected, bool editing, bool scrollbar);

/**
 * A thin rounded scrollbar in the last columns, from UI_LIST_Y to bottom.
 * Nothing when everything is visible.
 *
 * @param first: first item shown.
 * @param visible: items that fit.
 * @param total: items in the list.
 * @param bottom: last row + 1 the bar may use (UI_SCREEN_H, or
 *                UI_HINTBAR_Y with a hint bar).
 */
void _ui_drawScrollbar(uint16_t first, uint16_t visible, uint16_t total,
                       int16_t bottom);

/**
 * The bottom hint bar: SURFACE with a hairline on top, key hints in 6 pt
 * TEXT_2 left, centre and right. NULL or "" leaves a place empty.
 */
void _ui_drawHintBar(const char *left, const char *center, const char *right);

/**
 * A rounded pill with text in it.
 *
 * @param pos: top left corner.
 * @param font: text font (FONT_SIZE_5PT / 6PT / 8PT).
 * @param text: the text.
 * @param ink: text colour (and border when outline).
 * @param fill: fill colour (ignored when outline).
 * @param outline: a 1 px border in ink instead of a fill.
 * @return the width drawn, for chaining (add UI_GAP).
 */
uint16_t _ui_drawPill(point_t pos, fontSize_t font, const char *text,
                      color_t ink, color_t fill, bool outline);

/** @return the height of _ui_drawPill() with a font. */
uint16_t _ui_pillHeight(fontSize_t font);

/** @return the width _ui_drawPill() would draw. */
uint16_t _ui_pillWidth(fontSize_t font, const char *text);

/**
 * A 6 pt badge (UI_PILL_H tall) of a kind: tinted fill, coloured ink.
 *
 * @param pos: top left corner.
 * @param text: the text, short ("FM", "NAC 293", "LOCK").
 * @param kind: enum uiBadge.
 * @return the width drawn.
 */
uint16_t _ui_drawBadge(point_t pos, const char *text, uint8_t kind);

/** As _ui_drawBadge(), right edge at right (exclusive). @return its x. */
uint16_t _ui_drawBadgeRight(int16_t right, int16_t top, const char *text,
                            uint8_t kind);

/**
 * A meter: a rounded TRACK, filled to value/max in fill. segment > 0 cuts
 * the fill in blocks of that many pixels with 1 px gaps.
 */
void _ui_drawMeter(point_t pos, uint16_t width, uint16_t height,
                   uint16_t value, uint16_t max, color_t fill,
                   uint8_t segment);

/**
 * A marker on a meter drawn by _ui_drawMeter() with the same pos, width
 * and height (e.g. the squelch level): 1 px wide, 1 px taller than the
 * meter above and below.
 */
void _ui_drawMeterTick(point_t pos, uint16_t width, uint16_t height,
                       uint16_t value, uint16_t max, color_t color);

/**
 * A meter row: a 5 pt TEXT_3 label at UI_MARGIN, the meter (5 px tall,
 * segments of 3) from x 24 to the right margin, vertically centred in a
 * 10 px row starting at top.
 */
void _ui_drawLabeledMeter(int16_t top, const char *label, uint16_t value,
                          uint16_t max, color_t fill);

/**
 * A card: SURFACE rounded rectangle with a HAIRLINE border.
 */
void _ui_drawCard(point_t pos, uint16_t width, uint16_t height);

/** A HAIRLINE from x0 to x1 (inclusive) on row y. */
void _ui_drawDivider(int16_t y, int16_t x0, int16_t x1);

/**
 * Print a text word-wrapped to a width (breaking long words, honouring
 * '\n'), left aligned.
 *
 * @param pos: x and baseline of the first line.
 * @param font: text font.
 * @param ink: text colour.
 * @param text: the text.
 * @param maxW: line width in pixels.
 * @param lineH: baseline to baseline (6 pt: 12..14, 8 pt: 15..18).
 * @param maxLines: at most this many lines.
 * @param draw: false only counts the lines.
 * @return lines used.
 */
uint8_t _ui_printWrapped(point_t pos, fontSize_t font, color_t ink,
                         const char *text, uint16_t maxW, uint8_t lineH,
                         uint8_t maxLines, bool draw);

/**
 * A modal dialog over what is on screen: the screen dimmed, a centred card
 * with a coloured title (kind as enum uiBadge colours) and a message that
 * wraps on its lines ('\n' too).
 *
 * @param title: short title, NULL for none.
 * @param msg: the message, NULL for none.
 * @param kind: enum uiBadge, the title colour.
 */
void _ui_drawDialog(const char *title, const char *msg, uint8_t kind);

/** Dim everything on screen (for overlays): an alpha veil of UI_COLOR_BG. */
void _ui_dimScreen(void);

#endif /* UI_DEFAULT_H */
