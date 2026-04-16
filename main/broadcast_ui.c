/**
 * @file broadcast_ui.c
 * @brief Broadcast playback fullscreen UI — minimal / stable variant
 *
 * Design principles (after many crash/race attempts):
 *   1. A SINGLE persistent screen is created on first use and reused forever.
 *      No lv_obj_del / lv_obj_delete_async on screens → no async race.
 *   2. No pulse animation on the text label. Animations caused repeated
 *      "Load access fault" crashes via anim_opa_cb under teardown races.
 *   3. All close paths are SYNCHRONOUS. lv_screen_load switches the active
 *      screen safely from within event callbacks (we're not deleting the
 *      object we're in, just unparenting).
 *   4. lv_indev_reset before switching screens clears any stale pressed-
 *      object pointer in LVGL's input device subsystem.
 */
#include <string.h>
#include <stdio.h>
#include "broadcast_ui.h"
#include "wav_player.h"
#include "korean_font.h"
#include "menu.h"
#include "esp_log.h"

static const char *TAG = "broadcast_ui";

/* Persistent screen, created once and reused forever */
static lv_obj_t *s_screen = NULL;
static lv_obj_t *s_prev_screen = NULL;
static lv_obj_t *s_header = NULL;
static lv_obj_t *s_header_label = NULL;
static lv_obj_t *s_text_label = NULL;
static lv_obj_t *s_audio_label = NULL;

static lv_timer_t *s_watch_timer = NULL;
static bool s_active = false;
static bool s_is_emergency = false;
static int  s_text_only_countdown = 0;
static int  s_audio_wait_countdown = 0;
static bool s_audio_ever_played = false;

#define TEXT_ONLY_TIMEOUT_MS   15000
#define AUDIO_WAIT_TIMEOUT_MS  90000

/* Defined in main.c */
extern void app_broadcast_cancel_local(void);
extern void app_enter_idle(void);

/* Forward declaration */
static void close_ui(void);

/* ---- Screen tap handler (LVGL event context) ---- */
static void screen_tap_cb(lv_event_t *e)
{
    (void)e;
    ESP_LOGI(TAG, "screen tapped — cancel + close");
    app_broadcast_cancel_local();
    close_ui();
}

/* ---- Watch timer — LVGL task context ---- */
static void watch_timer_cb(lv_timer_t *t)
{
    (void)t;
    if (!s_active) return;
    if (s_is_emergency) return;

    if (wav_player_is_playing()) {
        s_audio_ever_played = true;
        return;
    }

    if (s_audio_ever_played) {
        ESP_LOGI(TAG, "playback finished — auto close");
        close_ui();
        return;
    }

    if (s_audio_wait_countdown > 0) {
        s_audio_wait_countdown--;
        return;
    }
    if (s_text_only_countdown > 0) {
        s_text_only_countdown--;
        return;
    }

    ESP_LOGI(TAG, "timeout — auto close");
    close_ui();
}

/* ---- Lazy create the persistent screen once ---- */
static void ensure_screen_exists(void)
{
    if (s_screen) return;

    ESP_LOGI(TAG, "creating persistent broadcast screen");

    const lv_font_t *font_big = korean_font_get_28();
    if (!font_big) font_big = &lv_font_montserrat_28;
    const lv_font_t *font_small = korean_font_get_18();
    if (!font_small) font_small = &lv_font_montserrat_20;

    s_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_screen, lv_color_hex(0x0a0a0a), 0);
    lv_obj_set_style_bg_grad_color(s_screen, lv_color_hex(0x1c1c1c), 0);
    lv_obj_set_style_bg_grad_dir(s_screen, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_pad_all(s_screen, 0, 0);
    lv_obj_set_style_border_width(s_screen, 0, 0);

    lv_obj_add_flag(s_screen, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_screen, screen_tap_cb, LV_EVENT_CLICKED, NULL);

    /* Header bar */
    s_header = lv_obj_create(s_screen);
    lv_obj_set_size(s_header, lv_pct(100), 80);
    lv_obj_align(s_header, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_border_width(s_header, 0, 0);
    lv_obj_set_style_radius(s_header, 0, 0);
    lv_obj_set_style_pad_all(s_header, 0, 0);
    lv_obj_remove_flag(s_header, LV_OBJ_FLAG_CLICKABLE);

    s_header_label = lv_label_create(s_header);
    lv_obj_set_style_text_font(s_header_label, font_big, 0);
    lv_obj_set_style_text_color(s_header_label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(s_header_label);

    /* Main text label */
    s_text_label = lv_label_create(s_screen);
    lv_obj_set_width(s_text_label, lv_pct(36));
    lv_obj_align(s_text_label, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_text_font(s_text_label, font_big, 0);
    lv_obj_set_style_text_align(s_text_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_transform_pivot_x(s_text_label, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(s_text_label, lv_pct(50), 0);
    lv_obj_set_style_transform_scale(s_text_label, 640, 0);
    lv_label_set_long_mode(s_text_label, LV_LABEL_LONG_WRAP);
    /* Make the label not interfere with screen-level tap */
    lv_obj_remove_flag(s_text_label, LV_OBJ_FLAG_CLICKABLE);

    /* Audio filename footer */
    s_audio_label = lv_label_create(s_screen);
    lv_obj_align(s_audio_label, LV_ALIGN_BOTTOM_MID, 0, -30);
    lv_obj_set_style_text_font(s_audio_label, font_small, 0);
    lv_obj_set_style_text_color(s_audio_label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_remove_flag(s_audio_label, LV_OBJ_FLAG_CLICKABLE);
}

/* ---- Close: switch to previous screen, keep s_screen alive ---- */
static void close_ui(void)
{
    ESP_LOGI(TAG, "close_ui: active=%d prev=%p", s_active, s_prev_screen);

    if (!s_active) {
        /* Already closed — but still reset app state defensively */
        app_enter_idle();
        return;
    }

    /* Stop watch timer */
    if (s_watch_timer) {
        lv_timer_del(s_watch_timer);
        s_watch_timer = NULL;
    }

    /* Reset input device state — clear any pressed-obj reference */
    lv_indev_reset(NULL, s_screen);

    s_active = false;
    s_is_emergency = false;
    s_text_only_countdown = 0;
    s_audio_wait_countdown = 0;
    s_audio_ever_played = false;

    /* Switch back to the previous screen. lv_screen_load is synchronous
     * and safe from event callbacks — we're not deleting anything. */
    if (s_prev_screen && s_prev_screen != s_screen) {
        lv_screen_load(s_prev_screen);
    } else {
        ESP_LOGW(TAG, "close_ui: no valid prev screen");
    }

    /* Hard reset app state so the device is ready for the next broadcast */
    app_enter_idle();
}

/* ---- Public API ---- */

void broadcast_ui_show(const char *priority,
                       const char *text,
                       const char *audio_file,
                       bool has_audio)
{
    ESP_LOGI(TAG, "show enter: priority=%s audio=%s has_audio=%d s_active=%d s_screen=%p",
             priority ? priority : "(null)", audio_file ? audio_file : "(none)",
             has_audio, s_active, s_screen);

    if (!priority || !priority[0]) {
        priority = "NOTICE";
    }

    ensure_screen_exists();

    /* Drop any leftover watch timer from a previous broadcast — we always
     * re-create it below if needed. */
    if (s_watch_timer) {
        lv_timer_del(s_watch_timer);
        s_watch_timer = NULL;
    }

    /* Capture the previous screen, but never point to ourselves */
    lv_obj_t *active = lv_screen_active();
    if (active != NULL && active != s_screen) {
        s_prev_screen = active;
    }

    s_is_emergency = (strcmp(priority, "EMERGENCY") == 0);
    bool is_notice = (strcmp(priority, "NOTICE") == 0);
    bool has_text = (text && text[0]);

    /* Header color + text by priority */
    lv_color_t header_col;
    const char *header_text;
    if (s_is_emergency) {
        header_col = lv_color_hex(0xd32f2f);
        header_text = LV_SYMBOL_WARNING " \uae34\uae09\ubc29\uc1a1";
    } else if (is_notice) {
        header_col = lv_color_hex(0x1976d2);
        header_text = LV_SYMBOL_BELL " \uacf5\uc9c0\ubc29\uc1a1";
    } else {
        header_col = lv_color_hex(0x616161);
        header_text = LV_SYMBOL_AUDIO " \uc77c\ubc18\ubc29\uc1a1";
    }
    lv_obj_set_style_bg_color(s_header, header_col, 0);
    lv_label_set_text(s_header_label, header_text);

    /* Text color by priority */
    lv_color_t text_col;
    if (s_is_emergency)   text_col = lv_color_hex(0xFF1744);
    else if (is_notice)   text_col = lv_color_hex(0x2196F3);
    else                  text_col = lv_color_hex(0xFFFFFF);
    lv_obj_set_style_text_color(s_text_label, text_col, 0);

    if (has_text) {
        lv_label_set_text(s_text_label, text);
    } else if (audio_file && audio_file[0]) {
        lv_label_set_text(s_text_label, "\uc624\ub514\uc624 \ubc29\uc1a1 \uc7ac\uc0dd \uc911");
    } else {
        lv_label_set_text(s_text_label, "\ubc29\uc1a1 \uc218\uc2e0");
    }

    /* Audio filename footer */
    if (has_audio && audio_file && audio_file[0]) {
        char buf[64];
        if (s_is_emergency) {
            snprintf(buf, sizeof(buf), LV_SYMBOL_PLAY " %s (\ubc18\ubcf5)", audio_file);
        } else {
            snprintf(buf, sizeof(buf), LV_SYMBOL_PLAY " %s", audio_file);
        }
        lv_label_set_text(s_audio_label, buf);
    } else {
        lv_label_set_text(s_audio_label, "");
    }

    /* Switch to broadcast screen if we aren't already on it */
    if (lv_screen_active() != s_screen) {
        lv_screen_load(s_screen);
    }

    /* Reset playback tracking */
    s_audio_ever_played = wav_player_is_playing();
    s_text_only_countdown = 0;
    s_audio_wait_countdown = 0;
    s_active = true;

    /* Watch timer (emergency stays until explicit cancel) */
    if (!s_is_emergency) {
        if (has_audio) {
            s_audio_wait_countdown = AUDIO_WAIT_TIMEOUT_MS / 500;
        } else {
            s_text_only_countdown = TEXT_ONLY_TIMEOUT_MS / 500;
        }
        s_watch_timer = lv_timer_create(watch_timer_cb, 500, NULL);
    }

    ESP_LOGI(TAG, "Broadcast UI shown: %s, has_text=%d has_audio=%d text=\"%.40s\"",
             priority, has_text, has_audio, has_text ? text : "");
}

void broadcast_ui_close(void)
{
    ESP_LOGI(TAG, "broadcast_ui_close (public) active=%d", s_active);
    close_ui();
}

bool broadcast_ui_is_active(void)
{
    return s_active;
}
