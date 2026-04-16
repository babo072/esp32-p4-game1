// Main menu implementation
#include "menu.h"
#include "audio_ui.h"
#include "korean_font.h"
#include "lvgl.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <sys/time.h>

static lv_obj_t *menu_screen;
static lv_obj_t *s_clock_label = NULL;         /* "오후 2:35:42" */
static lv_obj_t *s_date_label = NULL;
static lv_obj_t *s_weather_label = NULL;       /* "부천 맑음 24°C" */
static lv_obj_t *s_weather_detail_label = NULL; /* "최저 18°  습도 50%  강수 0%" */
static lv_timer_t *s_clock_timer = NULL;

/* Shadow label companions — drop-shadow effect for elderly readability.
 * Each big label has a dark copy placed 4px offset behind it. LVGL bin fonts
 * don't support per-glyph outline, so we simulate with dual labels. */
static lv_obj_t *s_clock_shadow = NULL;
static lv_obj_t *s_date_shadow = NULL;
static lv_obj_t *s_weather_shadow = NULL;

/* Latest values supplied by village_client events, cached so the menu can
 * rebuild on demand (reopening the screen, etc.) */
static char s_last_weather[96] = "";
static char s_last_weather_detail[96] = "";
static bool s_time_set = false;

static void home_tap_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        audio_ui_start(menu_screen);
    }
}

/* Format the system clock into "오전/오후 H:MM:SS" + Korean date line. */
static void refresh_clock_label(void)
{
    if (!s_clock_label) return;
    time_t now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);

    /* 12-hour format with Korean AM/PM + seconds */
    const char *ampm = (tm_now.tm_hour < 12) ? "\uc624\uc804" : "\uc624\ud6c4"; /* 오전 / 오후 */
    int h12 = tm_now.tm_hour % 12;
    if (h12 == 0) h12 = 12;

    char hms[32];
    snprintf(hms, sizeof(hms), "%s %d:%02d:%02d", ampm, h12, tm_now.tm_min, tm_now.tm_sec);
    lv_label_set_text(s_clock_label, hms);
    if (s_clock_shadow) lv_label_set_text(s_clock_shadow, hms);

    if (s_date_label) {
        static const char *weekday_kr[] = { "\uc77c", "\uc6d4", "\ud654", "\uc218", "\ubaa9", "\uae08", "\ud1a0" };
        char ymd[48];
        snprintf(ymd, sizeof(ymd), "%d\uc6d4 %d\uc77c (%s)",
                 tm_now.tm_mon + 1, tm_now.tm_mday,
                 weekday_kr[tm_now.tm_wday % 7]);
        lv_label_set_text(s_date_label, ymd);
        if (s_date_shadow) lv_label_set_text(s_date_shadow, ymd);
    }
}

static void clock_timer_cb(lv_timer_t *t)
{
    (void)t;
    refresh_clock_label();
}

void menu_set_time(const char *datetime)
{
    /* Accept "yyyy/MM/dd,HH:mm:ss+9" or similar — parse loosely via sscanf */
    if (!datetime || !datetime[0]) return;
    int y, mo, d, h, mi, s;
    if (sscanf(datetime, "%d/%d/%d,%d:%d:%d", &y, &mo, &d, &h, &mi, &s) >= 5) {
        struct tm tm_in = {0};
        tm_in.tm_year = y - 1900;
        tm_in.tm_mon  = mo - 1;
        tm_in.tm_mday = d;
        tm_in.tm_hour = h;
        tm_in.tm_min  = mi;
        tm_in.tm_sec  = (s < 60 ? s : 0);
        time_t epoch = mktime(&tm_in);
        if (epoch > 0) {
            struct timeval tv = { .tv_sec = epoch, .tv_usec = 0 };
            settimeofday(&tv, NULL);
            s_time_set = true;
        }
    }
    if (s_clock_label) refresh_clock_label();
}

void menu_set_weather(const char *raw)
{
    if (!raw || !raw[0]) return;
    /* Server payload format (from time-weather.js syncWeather):
     *   City|HH:mm|code|status|high|low|humidity|rain
     * Example: "부천|14:35|1|맑음|24|18|50|0" */
    char fields[8][32] = {{0}};
    int fc = 0;
    const char *p = raw;
    while (fc < 8) {
        const char *sep = strchr(p, '|');
        size_t len = sep ? (size_t)(sep - p) : strlen(p);
        if (len >= sizeof(fields[fc])) len = sizeof(fields[fc]) - 1;
        memcpy(fields[fc], p, len);
        fields[fc][len] = '\0';
        fc++;
        if (!sep) break;
        p = sep + 1;
    }

    const char *city     = fields[0];
    const char *status   = (fc > 3) ? fields[3] : "";
    const char *high     = (fc > 4) ? fields[4] : "";
    const char *low      = (fc > 5) ? fields[5] : "";
    const char *humidity = (fc > 6) ? fields[6] : "";
    const char *rain     = (fc > 7) ? fields[7] : "";

    if (high[0]) {
        snprintf(s_last_weather, sizeof(s_last_weather),
                 "%s  %s  %s\u00b0C",
                 city, status, high);
    } else {
        snprintf(s_last_weather, sizeof(s_last_weather), "%s", raw);
    }

    /* Detail line: 최저 18°  습도 50%  강수 0% */
    if (low[0] || humidity[0] || rain[0]) {
        snprintf(s_last_weather_detail, sizeof(s_last_weather_detail),
                 "\ucd5c\uc800 %s\u00b0  \uc2b5\ub3c4 %s%%  \uac15\uc218 %s%%",
                 low[0] ? low : "--",
                 humidity[0] ? humidity : "--",
                 rain[0] ? rain : "--");
    } else {
        s_last_weather_detail[0] = '\0';
    }

    if (s_weather_label) {
        lv_label_set_text(s_weather_label, s_last_weather);
    }
    if (s_weather_shadow) {
        lv_label_set_text(s_weather_shadow, s_last_weather);
    }
    if (s_weather_detail_label) {
        lv_label_set_text(s_weather_detail_label, s_last_weather_detail);
    }
}

void menu_start(void)
{
    menu_screen = lv_obj_create(NULL);
    lv_screen_load(menu_screen);

    lv_obj_set_style_bg_color(menu_screen, lv_color_hex(0x0f0f1f), 0);
    lv_obj_set_style_bg_grad_color(menu_screen, lv_color_hex(0x16213e), 0);
    lv_obj_set_style_bg_grad_dir(menu_screen, LV_GRAD_DIR_VER, 0);

    const lv_font_t *font_big = korean_font_get_28();
    if (!font_big) font_big = &lv_font_montserrat_28;
    const lv_font_t *font_small = korean_font_get_18();
    if (!font_small) font_small = &lv_font_montserrat_20;

    const lv_color_t shadow_col = lv_color_hex(0x000000);
    const int shadow_ox = 4;  /* horizontal offset in unscaled pixels */
    const int shadow_oy = 4;

    /* ── Clock shadow ── */
    s_clock_shadow = lv_label_create(menu_screen);
    lv_label_set_text(s_clock_shadow, "--:--:--");
    lv_obj_set_style_text_font(s_clock_shadow, font_big, 0);
    lv_obj_set_style_text_color(s_clock_shadow, shadow_col, 0);
    lv_obj_set_style_transform_pivot_x(s_clock_shadow, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(s_clock_shadow, lv_pct(50), 0);
    lv_obj_set_style_transform_scale(s_clock_shadow, 1024, 0);
    lv_obj_align(s_clock_shadow, LV_ALIGN_TOP_MID, shadow_ox, 120 + shadow_oy);

    /* ── Clock (오후 2:35:42) — biggest, 4x ── */
    s_clock_label = lv_label_create(menu_screen);
    lv_label_set_text(s_clock_label, "--:--:--");
    lv_obj_set_style_text_font(s_clock_label, font_big, 0);
    lv_obj_set_style_text_color(s_clock_label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_transform_pivot_x(s_clock_label, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(s_clock_label, lv_pct(50), 0);
    lv_obj_set_style_transform_scale(s_clock_label, 1024, 0);  /* 4x */
    lv_obj_align(s_clock_label, LV_ALIGN_TOP_MID, 0, 120);

    /* ── Date shadow ── */
    s_date_shadow = lv_label_create(menu_screen);
    lv_label_set_text(s_date_shadow, "----");
    lv_obj_set_style_text_font(s_date_shadow, font_big, 0);
    lv_obj_set_style_text_color(s_date_shadow, shadow_col, 0);
    lv_obj_set_style_transform_pivot_x(s_date_shadow, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(s_date_shadow, lv_pct(50), 0);
    lv_obj_set_style_transform_scale(s_date_shadow, 768, 0);
    lv_obj_align(s_date_shadow, LV_ALIGN_TOP_MID, shadow_ox, 260 + shadow_oy);

    /* ── Date line (4월 15일 (수)) — 3x ── */
    s_date_label = lv_label_create(menu_screen);
    lv_label_set_text(s_date_label, "----");
    lv_obj_set_style_text_font(s_date_label, font_big, 0);
    lv_obj_set_style_text_color(s_date_label, lv_color_hex(0xCCCCCC), 0);
    lv_obj_set_style_transform_pivot_x(s_date_label, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(s_date_label, lv_pct(50), 0);
    lv_obj_set_style_transform_scale(s_date_label, 768, 0);   /* 3x */
    lv_obj_align(s_date_label, LV_ALIGN_TOP_MID, 0, 260);

    /* ── Weather shadow ── */
    s_weather_shadow = lv_label_create(menu_screen);
    lv_label_set_text(s_weather_shadow, s_last_weather[0] ? s_last_weather : "--");
    lv_obj_set_style_text_font(s_weather_shadow, font_big, 0);
    lv_obj_set_style_text_color(s_weather_shadow, shadow_col, 0);
    lv_obj_set_style_transform_pivot_x(s_weather_shadow, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(s_weather_shadow, lv_pct(50), 0);
    lv_obj_set_style_transform_scale(s_weather_shadow, 768, 0);
    lv_obj_align(s_weather_shadow, LV_ALIGN_TOP_MID, shadow_ox, 360 + shadow_oy);

    /* ── Weather main line (부천 맑음 24°C) — 3x ── */
    s_weather_label = lv_label_create(menu_screen);
    lv_label_set_text(s_weather_label, s_last_weather[0] ? s_last_weather : "--");
    lv_obj_set_style_text_font(s_weather_label, font_big, 0);
    lv_obj_set_style_text_color(s_weather_label, lv_color_hex(0xFFE082), 0);
    lv_obj_set_style_transform_pivot_x(s_weather_label, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(s_weather_label, lv_pct(50), 0);
    lv_obj_set_style_transform_scale(s_weather_label, 768, 0);  /* 3x */
    lv_obj_align(s_weather_label, LV_ALIGN_TOP_MID, 0, 360);

    /* ── Weather detail line (최저 18° 습도 50% 강수 0%) — 2x ── */
    s_weather_detail_label = lv_label_create(menu_screen);
    lv_label_set_text(s_weather_detail_label, s_last_weather_detail[0] ? s_last_weather_detail : "");
    lv_obj_set_style_text_font(s_weather_detail_label, font_big, 0);
    lv_obj_set_style_text_color(s_weather_detail_label, lv_color_hex(0xBBBBBB), 0);
    lv_obj_set_style_transform_pivot_x(s_weather_detail_label, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(s_weather_detail_label, lv_pct(50), 0);
    lv_obj_set_style_transform_scale(s_weather_detail_label, 512, 0);  /* 2x */
    lv_obj_align(s_weather_detail_label, LV_ALIGN_TOP_MID, 0, 450);

    /* ── Footer ── */
    lv_obj_t *footer = lv_label_create(menu_screen);
    lv_label_set_text(footer, "\ub9c8\uc744\ubc29\uc1a1 \uc218\uc2e0\uae30");
    lv_obj_set_style_text_font(footer, font_small, 0);
    lv_obj_set_style_text_color(footer, lv_color_hex(0x888888), 0);
    lv_obj_align(footer, LV_ALIGN_BOTTOM_MID, 0, -40);

    /* Make the whole wait screen tappable — any touch goes to audio list. */
    lv_obj_add_flag(menu_screen, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(menu_screen, home_tap_cb, LV_EVENT_CLICKED, NULL);

    /* Initial value paint */
    refresh_clock_label();

    /* Start 1Hz tick to update the clock display */
    if (s_clock_timer == NULL) {
        s_clock_timer = lv_timer_create(clock_timer_cb, 1000, NULL);
    }
}
