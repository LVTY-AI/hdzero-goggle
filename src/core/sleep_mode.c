#include "sleep_mode.h"

#include "core/app_state.h"
#include "core/common.hh"
#include "core/dvr.h"
#include "core/settings.h"
#include "driver/beep.h"
#include "driver/dm5680.h"
#include "driver/fans.h"
#include "driver/hardware.h"
#include "driver/rtc6715.h"
#include "driver/screen.h"
#include "log/log.h"
#include "ui/page_fans.h"
#include "util/time.h"

static app_state_t previousState;
static int fans_auto_mode_save;
static fan_speed_t fan_speed_save;

static uint32_t beep_at; // when the last reminder beeped, or sleep began

bool isSleeping = false;

static void sleep_after_dvr(uintptr_t unused) {
    (void)unused;
    go_sleep();
}

void go_sleep() {
    if (dvr_defer_transition(sleep_after_dvr, 0)) return;
    LOGI("Entering sleep mode");
    previousState = g_app_state;
    app_state_push(APP_STATE_SLEEP);

    // Stop DVR
#if defined(HDZGOGGLE) || defined(HDZGOGGLE2)
    dvr_update_vi_conf(VR_1080P30);
#elif defined(HDZBOXPRO)
    dvr_update_vi_conf(VR_720P60);
#endif

    screen_set_inhibited(SCREEN_INHIBIT_SLEEP, true);

    // Turn off HDZero Receiver
    HDZero_Close();

    // Turn off Analog Receiver
#if defined(HDZGOGGLE2)
    Analog_Module_Power(false);
#else
    if (getHwRevision() == HW_REV_2) {
        DM5680_ExternalAnalog_Power(1);
    }
#endif
    rtc6715.init(0, 0);

    // Minimum fan
    fans_auto_mode_save = g_setting.fans.auto_mode;
    fan_speed_save.top = fan_speed.top;
    fan_speed_save.left = fan_speed.left;
    fan_speed_save.right = fan_speed.right;
    g_setting.fans.top_speed = MIN_FAN_TOP;
    g_setting.fans.left_speed = MIN_FAN_SIDE;
    g_setting.fans.right_speed = MIN_FAN_SIDE;
    g_setting.fans.auto_mode = 0;
    fans_top_setspeed(MIN_FAN_TOP);
    fans_left_setspeed(MIN_FAN_SIDE);
    fans_right_setspeed(MIN_FAN_SIDE);
    isSleeping = true;
    beep_at = time_ms();
}

static void wake_after_dvr(uintptr_t unused) { (void)unused; wake_up(); }

void wake_up() {
    if (dvr_defer_transition(wake_after_dvr, 0)) return;
    LOGI("Exiting sleep mode");
    isSleeping = false;
    screen_set_inhibited(SCREEN_INHIBIT_SLEEP, false);

#if !defined(HDZGOGGLE2)
    Analog_Module_Power(1);
#endif
    g_setting.fans.right_speed = fan_speed_save.right;
    g_setting.fans.left_speed = fan_speed_save.left;
    fans_right_setspeed(fan_speed_save.right);
    fans_left_setspeed(fan_speed_save.left);

    g_setting.fans.top_speed = fan_speed_save.top;
    g_setting.fans.auto_mode = fans_auto_mode_save;
    fans_top_setspeed(fan_speed_save.top);

    app_state_push(previousState);
#if defined(HDZGOGGLE2)
    // Video resumes through the menu below. Leave the bay off until the
    // destination input is restored, so Auto doesn't briefly power-cycle.
    if (previousState != APP_STATE_VIDEO)
        Analog_Module_Power(false);
#endif
    if (previousState == APP_STATE_SUBMENU) {
        submenu_exit();
    } else if (previousState == APP_STATE_VIDEO) {
        app_switch_to_menu();          // Necessary to display the progress bar
        app_state_push(previousState); // Because app_switch_to_menu() pushes main menu state
        app_exit_menu();
    }
}

void sleep_reminder() {
    if (isSleeping == false) {
        return;
    }

    // Timed by the clock: the main loop runs at whatever pace its work allows.
    const uint32_t now = time_ms();
    if (now - beep_at >= SLEEP_BEEP_INTERVAL_MS) {
        beep_dur(BEEP_VERY_SHORT);
        beep_at = now;
    }
}
