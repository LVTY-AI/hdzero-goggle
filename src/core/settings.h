#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

#include "core/portal_pin.h"

typedef struct {
    uint8_t top_speed;
    bool auto_mode;
    uint8_t left_speed;
    uint8_t right_speed;
} setting_fan_t;

typedef struct {
    int channel;
    int analog_channel;
} setting_scan_t;

typedef enum {
    SETTING_AUTOSCAN_STATUS_ON = 0,
    SETTING_AUTOSCAN_STATUS_LAST = 1,
    SETTING_AUTOSCAN_STATUS_OFF = 2
} setting_autoscan_status_t;

typedef enum {
    SETTING_AUTOSCAN_SOURCE_LAST = 0,
    SETTING_AUTOSCAN_SOURCE_HDZERO = 1,
    SETTING_AUTOSCAN_SOURCE_AV_MODULE = 2,
    SETTING_AUTOSCAN_SOURCE_AV_IN = 3,
    SETTING_AUTOSCAN_SOURCE_HDMI_IN = 4,
    // BoxPro/G2 only (built-in analog + Auto Detect); settings_load clamps it
    // to HDZERO on the G1 in case a setting.ini moved between targets.
    SETTING_AUTOSCAN_SOURCE_AUTO_DETECT = 5
} setting_autoscan_source_t;

typedef struct {
    setting_autoscan_status_t status;
    setting_autoscan_source_t last_source;
    setting_autoscan_source_t source;
    // With Auto Scan=On: false = run a Scan Now sweep for the default
    // source's protocol at boot (HDZero's historical behavior), true = enter
    // the source directly. AV In and HDMI In always enter directly (nothing
    // to scan); same for Analog on the G1 (external module, not scannable).
    bool load_from_boot;
} setting_autoscan_t;

typedef enum {
    SETTING_POWER_CELL_COUNT_MODE_AUTO = 0,
    SETTING_POWER_CELL_COUNT_MODE_MANUAL = 1
} setting_power_cell_count_mode_t;

typedef enum {
    SETTING_POWER_OSD_DISPLAY_MODE_TOTAL = 0,
    SETTING_POWER_OSD_DISPLAY_MODE_CELL = 1
} setting_power_osd_display_mode_t;

typedef enum {
    SETTING_POWER_WARNING_TYPE_BEEP = 0,
    SETTING_POWER_WARNING_TYPE_VISUAL = 1,
    SETTING_POWER_WARNING_TYPE_BOTH = 2,
    SETTING_POWER_WARNING_TYPE_GRADUAL = 3
} setting_power_warning_type_t;

typedef enum {
    SETTING_HT_ALARM_STATE_OFF = 0,
    SETTING_HT_ALARM_STATE_VIDEO = 1,
    SETTING_HT_ALARM_STATE_ARM = 2,
} setting_ht_alarm_state_t;

typedef enum {
    SETTING_HT_ALARM_PATTERN_1SHORT = 0,
    SETTING_HT_ALARM_PATTERN_2SHORT = 1,
    SETTING_HT_ALARM_PATTERN_1LONG = 2
} setting_ht_alarm_pattern_t;

typedef struct {
    int voltage;
    int warning_voltage_gradual; // top of gradual range, mV/cell
    bool display_voltage;
    setting_power_warning_type_t warning_type;
    setting_power_cell_count_mode_t cell_count_mode;
    int cell_count;
    setting_power_osd_display_mode_t osd_display_mode;
    bool power_ana;
    int calibration_offset;
} setting_power_t;

typedef enum {
    SETTING_RECORD_AUDIO_SOURCE_MIC = 0,
    SETTING_RECORD_AUDIO_SOURCE_LINE_IN = 1,
    SETTING_RECORD_AUDIO_SOURCE_AV_IN = 2
} setting_record_audio_source_t;

typedef enum {
    SETTING_RECORD_BITRATE_SCALE_NORMAL = 0,
    SETTING_RECORD_BITRATE_SCALE_HALF = 1,
    SETTING_RECORD_BITRATE_SCALE_QUARTER = 2,
    // Keep the existing values stable so saved settings retain their meaning.
    SETTING_RECORD_BITRATE_SCALE_HIGH = 3,
    SETTING_RECORD_BITRATE_SCALE_MAX = 4,
} setting_record_bitrate_scale_t;

typedef enum {
    SETTING_RECORD_RC_CBR = 0,
    SETTING_RECORD_RC_VBR = 1,
} setting_record_rc_t;

#define VBR_QUALITY_MIN 0
#define VBR_QUALITY_MAX 13
#define VBR_MAX_QP_RECOMMENDED 40
#define VBR_MAX_QP_MAX 52

typedef enum {
    SETTING_NAMING_CONTIGUOUS,
    SETTING_NAMING_DATE,
    SETTING_NAMING_ELRS
} setting_record_naming_t;

typedef struct {
    bool mode_manual;
    bool format_ts;
    setting_record_bitrate_scale_t bitrate_scale;
    bool osd;
    bool audio;
    setting_record_audio_source_t audio_source;
    int dvr_audio_volume;
    int live_audio_volume;
    int mic_gain;
    int linein_gain;
    setting_record_naming_t naming;
    setting_record_rc_t rc_mode;
    uint8_t vbr_quality;
    uint8_t vbr_max_qp;
    uint8_t stop_delay_seconds; // auto record: grace period after signal loss before stopping (0 = off)
    bool rolling;               // reclaim space by deleting the oldest clips instead of stopping when full
} setting_record_t;

typedef enum {
    SETTING_IMAGE_SOURCE_ANALOG = 0,
    SETTING_IMAGE_SOURCE_HDZERO,
} setting_image_source_t;

typedef struct {
    uint8_t brightness;
    uint8_t saturation;
    uint8_t contrast;
} setting_image_video_t;

typedef struct {
    uint8_t oled;
    uint8_t auto_off; // 0=1min,1=3min,2=4min,3=5min,4=never,
    setting_image_video_t analog;
    setting_image_video_t hdzero;
} setting_image_t;

typedef struct {
    bool enable;
    int max_angle;
    int32_t acc_x;
    int32_t acc_y;
    int32_t acc_z;
    int32_t gyr_x;
    int32_t gyr_y;
    int32_t gyr_z;
    setting_ht_alarm_state_t alarm_state;
    int alarm_angle;
    uint16_t alarm_delay;
    setting_ht_alarm_pattern_t alarm_pattern;
    bool alarm_on_arm;
    bool alarm_on_video;
} setting_head_tracker_t;

typedef struct {
    bool enable;
    bool vtx_send_enable; // master switch: may VTX channel commands be sent at all
    bool auto_send_vtx;   // dial click also sends the channel, not just a long press
    // When to show the green "VTX SENT" confirmation. Deliberate = a dial long
    // press, the Send VTX button action, or Send VTX on the ELRS page; with
    // Auto Send VTX on, a plain dial click is not deliberate.
    uint8_t vtx_sent_osd;
    // How the banner looks. Independent of vtx_sent_osd: "only on a long
    // press" and "keep it subtle" are separate wishes.
    uint8_t vtx_sent_style;
} setting_elrs_t;

typedef enum {
    SETTING_VTX_SENT_OSD_ALWAYS = 0,
    SETTING_VTX_SENT_OSD_DELIBERATE = 1,
    SETTING_VTX_SENT_OSD_OFF = 2,
} setting_vtx_sent_osd_t;

typedef enum {
    SETTING_VTX_SENT_STYLE_NORMAL = 0,
    SETTING_VTX_SENT_STYLE_SUBTLE = 1,
} setting_vtx_sent_style_t;

typedef enum {
    EMBEDDED_4x3,
    EMBEDDED_16x9
} setting_osd_embedded_mode_t;

typedef enum {
    SETTING_OSD_SHOW_AT_STARTUP_SHOW,
    SETTING_OSD_SHOW_AT_STARTUP_HIDE,
    SETTING_OSD_SHOW_AT_STARTUP_LAST
} setting_osd_show_at_startup_t;

typedef struct {
    int x;
    int y;
} setting_osd_goggle_element_position_t;

typedef struct {
    setting_osd_goggle_element_position_t mode_4_3;
    setting_osd_goggle_element_position_t mode_16_9;
} setting_osd_goggle_element_positions_t;

typedef struct {
    bool show;
    setting_osd_goggle_element_positions_t position;
} setting_osd_goggle_element_t;

typedef enum {
    OSD_GOGGLE_TOPFAN_SPEED = 0,
    OSD_GOGGLE_LATENCY_LOCK,
    OSD_GOGGLE_VTX_TEMP,
    OSD_GOGGLE_VRX_TEMP,
    OSD_GOGGLE_BATTERY_LOW,
    OSD_GOGGLE_BATTERY_VOLTAGE,
    OSD_GOGGLE_CLOCK_DATE,
    OSD_GOGGLE_CLOCK_TIME,
    OSD_GOGGLE_CHANNEL,
    OSD_GOGGLE_SD_REC,
    OSD_GOGGLE_VLQ,
    OSD_GOGGLE_ANT0,
    OSD_GOGGLE_ANT1,
    OSD_GOGGLE_ANT2,
    OSD_GOGGLE_ANT3,
    OSD_GOGGLE_ANALOG_RSSI,
    OSD_GOGGLE_TEMP_TOP,
    OSD_GOGGLE_TEMP_LEFT,
    OSD_GOGGLE_TEMP_RIGHT,

    OSD_GOGGLE_NUM,
} osd_goggle_element_e;

typedef struct {
    int orbit;
    setting_osd_embedded_mode_t embedded_mode;
    setting_osd_show_at_startup_t startup_visibility;
    bool is_visible;
    setting_osd_goggle_element_t element[OSD_GOGGLE_NUM];
} setting_osd_t;

typedef struct {
    int year;
    int month;
    int day;
    int hour;
    int min;
    int sec;
    int format;
} setting_clock_t;

#define WIFI_RF_CHANNELS  14 // World Channels
#define WIFI_NETWORK_MAX  16 // Includes NULL-Terminator
#define WIFI_SSID_MAX     33 // Includes NULL-Terminator
#define WIFI_PASSWD_MAX   64 // Includes NULL-Terminator
#define WIFI_PASSWD_MIN   8  // Minimum characters allowed
#define WIFI_CLIENTID_MAX 15 // Includes NULL-Terminator

enum {
    WIFI_MODE_AP = 0,
    WIFI_MODE_STA,
    WIFI_MODE_COUNT
};

typedef struct {
    bool enable;
    uint8_t mode; // 0 == WIFI_MODE_AP, 1 == WIFI_MODE_STA
    char clientid[WIFI_CLIENTID_MAX];
    char ssid[WIFI_MODE_COUNT][WIFI_SSID_MAX];
    char passwd[WIFI_MODE_COUNT][WIFI_PASSWD_MAX];
    bool dhcp;
    char ip_addr[WIFI_NETWORK_MAX];
    char netmask[WIFI_NETWORK_MAX];
    char gateway[WIFI_NETWORK_MAX];
    char dns[WIFI_NETWORK_MAX];
    uint8_t rf_channel;
    char root_pw[WIFI_PASSWD_MAX];
    bool ssh;
} wifi_t;

typedef struct {
    uint8_t no_dial; // 1=disable turning channels under video mode
} ease_use_t;

typedef struct {
    char pin[PORTAL_PIN_MAX + 1]; /* "" = none (load failed): portal refuses logins */
} setting_portal_t;

typedef enum {
    SETTING_SOURCES_ANALOG_MODULE_INTERNAL = 0,
    SETTING_SOURCES_ANALOG_MODULE_EXTERNAL = 1
} setting_sources_analog_module_t;

typedef enum {
    SETTING_SOURCES_ANALOG_FORMAT_NTSC = 0,
    SETTING_SOURCES_ANALOG_FORMAT_PAL = 1
} setting_sources_analog_format_t;

typedef enum {
    SETTING_SOURCES_ANALOG_RATIO_4_3 = 0,
    SETTING_SOURCES_ANALOG_RATIO_16_9 = 1
} setting_sources_analog_ratio_t;
typedef enum {
    SETTING_SOURCES_HDZERO_BAND_RACEBAND = 0,
    SETTING_SOURCES_HDZERO_BAND_LOWBAND = 1
} setting_sources_hdzero_band_t;
typedef enum {
    SETTING_SOURCES_HDZERO_BW_WIDE = 0,
    SETTING_SOURCES_HDZERO_BW_NARROW = 1,
    SETTING_SOURCES_HDZERO_BW_BOTH = 2 // BoxPro: scan/auto-detect sweep both
} setting_sources_hdzero_bw_t;

typedef struct {
    setting_sources_analog_module_t analog_module;
    setting_sources_analog_format_t analog_format; // 0=NTSC, 1= PAL
    bool analog_auto;                               // G1: auto-detect NTSC/PAL (gates AV_in_detect)
    setting_sources_analog_ratio_t analog_ratio;    // 0=4:3, 1=16:9
    setting_sources_hdzero_band_t hdzero_band;
    setting_sources_hdzero_bw_t hdzero_bw;
    uint8_t analog_channel;
    bool    auto_protocol_detect; // BoxPro: probe both HDZ + analog on dial events
    uint8_t analog_scan_band;     // BoxPro: last band picked on analog scan (0..5 = A,B,E,F,R,L)
    uint8_t scan_mode_initial;    // BoxPro: last Mode selected on Scan Now page (0=HDZ, 1=Analog, 2=Auto)
} setting_sources_t;

typedef struct {
    uint16_t roller;
    uint16_t left_click;
    uint16_t left_press;
    uint16_t right_click;
    uint16_t right_press;
    uint16_t right_double_click;
} setting_inputs_t;

typedef struct {
    bool logging;
    bool selftest;
} setting_storage_t;

typedef struct {
    uint16_t lang;
} language_t;

typedef struct {
    uint16_t calib_min;
    uint16_t calib_max;
} setting_analog_rssi_t;

typedef struct {
    setting_scan_t scan;
    setting_fan_t fans;
    setting_autoscan_t autoscan;
    setting_power_t power;
    setting_sources_t source;
    setting_record_t record;
    setting_image_t image;
    setting_head_tracker_t ht;
    setting_elrs_t elrs;
    wifi_t wifi;
    setting_portal_t portal;
    setting_osd_t osd;
    setting_clock_t clock;
    setting_inputs_t inputs;
    ease_use_t ease;
    setting_storage_t storage;
    language_t language;
    setting_analog_rssi_t analog_rssi;
    bool has_all_features;
} setting_t;

extern setting_t g_setting;
extern const setting_t g_setting_defaults;

setting_image_video_t *settings_image_video(setting_image_source_t source);
const setting_image_video_t *settings_image_video_defaults(setting_image_source_t source);

// Runtime (non-persisted) record of the HDZ bandwidth that last locked a
// signal. Only consulted when source.hdzero_bw == BOTH, to choose a concrete
// bandwidth for live video. Defaults to Wide.
extern uint8_t g_hdz_detected_bw;

// Resolve source.hdzero_bw to a concrete bandwidth (0=Wide, 1=Narrow) for
// opening the live HDZ pipeline. "Both" is a scan/detect-only setting and must
// never reach the hardware, so it resolves to g_hdz_detected_bw.
uint8_t hdzero_effective_bw(void);

void settings_reset(void);
void settings_init(void);
void settings_load(void);
bool settings_open_app_log(void);
bool settings_get_bool(char *section, char *key, bool default_val);
int settings_put_bool(char *section, char *key, bool value);

int settings_put_osd_element(const setting_osd_goggle_element_t *element, char *config_name);
int settings_put_osd_element_pos_y(const setting_osd_goggle_element_positions_t *pos, char *config_name);
int settings_put_osd_element_pos_x(const setting_osd_goggle_element_positions_t *pos, char *config_name);
int settings_put_osd_element_shown(bool show, char *config_name);

#ifdef __cplusplus
}
#endif
