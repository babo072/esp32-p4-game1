/**
 * @file audio_ui.c
 * @brief Village content browser
 *
 * Lists all built-in (/spiffs/content/) AND runtime downloaded
 * (/spiffs/download/) village contents with Korean names from meta.json.
 *
 * Tapping a content opens broadcast_ui to play audio + show text. When
 * playback finishes (or user taps to cancel), broadcast_ui automatically
 * returns to this list screen (because it captured it as prev_screen).
 */
#include <string.h>
#include <stdio.h>
#include <dirent.h>
#include <sys/stat.h>
#include "audio_ui.h"
#include "broadcast_ui.h"
#include "wav_player.h"
#include "audio_download.h"
#include "korean_font.h"
#include "esp_log.h"

static const char *TAG = "audio_ui";

static lv_obj_t *s_screen = NULL;
static lv_obj_t *s_prev_screen = NULL;
static lv_obj_t *s_list = NULL;

#define MAX_AUDIO_FILES 32

typedef struct {
    char id[8];           /* "00001" */
    char name[48];        /* "아침 인사 방송" from meta.json */
    char text[256];       /* from text.txt */
    char audio_file[16];  /* "00001.wav" */
    bool is_builtin;      /* true=/spiffs/content/ false=/spiffs/download/ */
    bool played;          /* downloaded content already played at least once */
    long size;
} audio_entry_t;

static audio_entry_t s_files[MAX_AUDIO_FILES];
static int s_file_count = 0;

/* Try to read a field value from a simple meta.json like:
 * {"name":"아침 인사 방송","category":"general",...}
 * Returns true if key was found. */
static bool read_meta_field(const char *meta_path, const char *key, char *out, size_t out_size)
{
    FILE *mf = fopen(meta_path, "r");
    if (!mf) return false;

    char buf[256];
    int n = fread(buf, 1, sizeof(buf) - 1, mf);
    fclose(mf);
    if (n <= 0) return false;
    buf[n] = '\0';

    char needle[32];
    snprintf(needle, sizeof(needle), "\"%s\":\"", key);
    char *p = strstr(buf, needle);
    if (!p) return false;
    p += strlen(needle);
    char *end = strchr(p, '"');
    if (!end) return false;
    size_t len = (size_t)(end - p);
    if (len >= out_size) len = out_size - 1;
    memcpy(out, p, len);
    out[len] = '\0';
    return true;
}

/* Read /spiffs/<dir>/<id>/text.txt into out, trimmed. */
static bool read_text_file(const char *dir, const char *id, char *out, size_t out_size)
{
    char path[80];
    snprintf(path, sizeof(path), "/spiffs/%s/%s/text.txt", dir, id);
    FILE *tf = fopen(path, "r");
    if (!tf) return false;
    size_t n = fread(out, 1, out_size - 1, tf);
    fclose(tf);
    out[n] = '\0';
    while (n > 0 && (out[n-1] == '\n' || out[n-1] == '\r' || out[n-1] == ' ')) {
        out[--n] = '\0';
    }
    return n > 0;
}

static void add_entry(const char *id, const char *subdir, bool is_builtin)
{
    if (s_file_count >= MAX_AUDIO_FILES) return;
    audio_entry_t *af = &s_files[s_file_count];

    snprintf(af->id, sizeof(af->id), "%s", id);
    snprintf(af->audio_file, sizeof(af->audio_file), "%s.wav", id);
    af->is_builtin = is_builtin;
    af->played = (!is_builtin) && audio_is_played(id);

    /* Default name = id */
    snprintf(af->name, sizeof(af->name), "%s", id);

    /* Override name from meta.json "name" field */
    char meta_path[96];
    snprintf(meta_path, sizeof(meta_path), "/spiffs/%s/%s/meta.json", subdir, id);
    read_meta_field(meta_path, "name", af->name, sizeof(af->name));

    /* Load text */
    af->text[0] = '\0';
    read_text_file(subdir, id, af->text, sizeof(af->text));

    /* File size */
    char audio_path[96];
    snprintf(audio_path, sizeof(audio_path), "/spiffs/%s/%s/audio.wav", subdir, id);
    struct stat st;
    af->size = (stat(audio_path, &st) == 0) ? st.st_size : 0;

    s_file_count++;
}

/* SPIFFS is flat — readdir returns paths like "content/00001/audio.wav".
 * We look for "<subdir>/<id>/audio.wav" entries. */
static void scan_subdir(const char *subdir, bool is_builtin)
{
    DIR *dir = opendir("/spiffs");
    if (!dir) return;

    size_t sub_len = strlen(subdir);
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && s_file_count < MAX_AUDIO_FILES) {
        if (strncmp(ent->d_name, subdir, sub_len) != 0) continue;
        if (ent->d_name[sub_len] != '/') continue;

        const char *tail = ent->d_name + sub_len + 1;  /* "00001/audio.wav" */
        char *slash = strchr(tail, '/');
        if (!slash || strcmp(slash, "/audio.wav") != 0) continue;

        char id[8];
        int id_len = slash - tail;
        if (id_len <= 0 || id_len >= (int)sizeof(id)) continue;
        memcpy(id, tail, id_len);
        id[id_len] = '\0';

        /* Avoid duplicates — if same id already listed, skip */
        bool dup = false;
        for (int i = 0; i < s_file_count; i++) {
            if (strcmp(s_files[i].id, id) == 0) { dup = true; break; }
        }
        if (dup) continue;

        add_entry(id, subdir, is_builtin);
    }
    closedir(dir);
}

static void scan_content_files(void)
{
    s_file_count = 0;
    /* Built-in content is emergency/deploy — played by IoT server directly.
     * The browse list only shows runtime downloaded broadcasts. */
    scan_subdir("download", false);
    ESP_LOGI(TAG, "Found %d downloaded contents", s_file_count);
}

static void file_btn_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;

    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= s_file_count) return;

    audio_entry_t *af = &s_files[idx];
    char filepath[96];
    if (af->is_builtin) {
        snprintf(filepath, sizeof(filepath), "/spiffs/content/%s/audio.wav", af->id);
    } else {
        snprintf(filepath, sizeof(filepath), "/spiffs/download/%s/audio.wav", af->id);
    }

    ESP_LOGI(TAG, "Playing content: %s (%s)", af->name, filepath);

    /* Mark as played (downloaded content only — helper ignores built-ins) */
    if (!af->is_builtin) {
        audio_mark_played(af->id);
        af->played = true;
    }

    /* Show the broadcast play screen — it will capture THIS audio_ui as
     * prev_screen and return here automatically after playback. */
    broadcast_ui_show("NOTICE", af->text, af->audio_file, true);
    wav_player_play(filepath, 1);
}

static void back_btn_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    wav_player_stop();
    if (s_prev_screen) {
        lv_screen_load(s_prev_screen);
    }
}

static void refresh_btn_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    audio_ui_start(s_prev_screen);
}

void audio_ui_start(lv_obj_t *prev_screen)
{
    s_prev_screen = prev_screen;
    scan_content_files();

    const lv_font_t *font_big = korean_font_get_28();
    if (!font_big) font_big = &lv_font_montserrat_28;
    const lv_font_t *font_small = korean_font_get_18();
    if (!font_small) font_small = &lv_font_montserrat_18;

    if (s_screen) {
        lv_obj_del(s_screen);
    }
    s_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_screen, lv_color_hex(0x1a1a2e), 0);

    /* Title (2x scaled for elderly readability) */
    lv_obj_t *title = lv_label_create(s_screen);
    lv_label_set_text(title, LV_SYMBOL_AUDIO " \ub9c8\uc744\ubc29\uc1a1");
    lv_obj_set_style_text_font(title, font_big, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_transform_pivot_x(title, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(title, lv_pct(50), 0);
    lv_obj_set_style_transform_scale(title, 512, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 40);

    /* Back button */
    lv_obj_t *back_btn = lv_button_create(s_screen);
    lv_obj_set_size(back_btn, 200, 80);
    lv_obj_align(back_btn, LV_ALIGN_TOP_LEFT, 15, 15);
    lv_obj_set_style_bg_color(back_btn, lv_color_hex(0x444444), 0);
    lv_obj_add_event_cb(back_btn, back_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = lv_label_create(back_btn);
    lv_label_set_text(bl, LV_SYMBOL_LEFT " \ub4a4\ub85c");
    lv_obj_set_style_text_font(bl, font_big, 0);
    lv_obj_center(bl);

    /* Refresh button */
    lv_obj_t *refresh_btn = lv_button_create(s_screen);
    lv_obj_set_size(refresh_btn, 220, 80);
    lv_obj_align(refresh_btn, LV_ALIGN_TOP_RIGHT, -15, 15);
    lv_obj_set_style_bg_color(refresh_btn, lv_color_hex(0x2e7d32), 0);
    lv_obj_add_event_cb(refresh_btn, refresh_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *rl = lv_label_create(refresh_btn);
    lv_label_set_text(rl, LV_SYMBOL_REFRESH " \uc0c8\ub85c\uace0\uce68");
    lv_obj_set_style_text_font(rl, font_big, 0);
    lv_obj_center(rl);

    /* Content list */
    s_list = lv_list_create(s_screen);
    lv_obj_set_size(s_list, lv_pct(90), lv_pct(72));
    lv_obj_align(s_list, LV_ALIGN_CENTER, 0, 40);
    lv_obj_set_style_bg_color(s_list, lv_color_hex(0x16213e), 0);
    lv_obj_set_style_border_color(s_list, lv_color_hex(0x3282b8), 0);
    lv_obj_set_style_border_width(s_list, 2, 0);
    lv_obj_set_style_radius(s_list, 10, 0);

    if (s_file_count == 0) {
        lv_obj_t *empty = lv_label_create(s_list);
        lv_label_set_text(empty, "\ucf58\ud150\uce20\uac00 \uc5c6\uc2b5\ub2c8\ub2e4");
        lv_obj_set_style_text_color(empty, lv_color_hex(0x888888), 0);
        lv_obj_set_style_text_font(empty, font_big, 0);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_width(empty, lv_pct(100));
    } else {
        for (int i = 0; i < s_file_count; i++) {
            audio_entry_t *af = &s_files[i];
            char label_text[128];
            const char *src = af->is_builtin ? "\uae30\ubcf8" : "\uc218\uc2e0";  /* 기본 / 수신 */
            /* 재생됨 marker (✓) for downloaded content that has been played */
            const char *played_mark = af->played ? LV_SYMBOL_OK " " : "";
            snprintf(label_text, sizeof(label_text), "%s%s [%s]",
                     played_mark, af->name, src);

            lv_obj_t *btn = lv_list_add_button(s_list, LV_SYMBOL_AUDIO, label_text);
            lv_obj_set_style_bg_color(btn, lv_color_hex(0x0f3460), 0);
            lv_obj_set_style_text_color(btn, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
            lv_obj_set_style_text_font(btn, font_big, LV_PART_MAIN);
            lv_obj_set_height(btn, 90);
            lv_obj_add_event_cb(btn, file_btn_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        }
    }

    lv_screen_load(s_screen);
}
