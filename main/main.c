#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "esp_memory_utils.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "lvgl.h"
#include "menu.h"
#include "village_client.h"
#include "audio_download.h"
#include "wav_player.h"
#include "korean_font.h"
#include "broadcast_ui.h"
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string.h>

static const char *TAG = "MAIN";

/* Play count by broadcast priority:
 *   EMERGENCY → loop forever (until cancelled)
 *   NOTICE    → play twice
 *   GENERAL   → play once
 */
static int play_count_for_priority(const char *prio)
{
    if (prio && strcmp(prio, "EMERGENCY") == 0) return 0;
    if (prio && strcmp(prio, "NOTICE")    == 0) return 2;
    return 1;
}

/* Audio download background task (single instance) */
static TaskHandle_t s_dl_task = NULL;

/* Set when BROADCAST_CANCEL or tap-close arrives while a runtime download
 * is in flight. The download task checks this before starting playback so a
 * newly-downloaded audio doesn't play after the user/server cancelled. */
static volatile bool s_cancel_pending = false;

/* Pending broadcast info - matched by audio_file when AUDIO_READY arrives */
static struct {
    int  id;
    char priority[16];
    char audio_file[32];
    char text[256];
    int  repeat;
} s_pending_broadcast = {0};

/* Broadcast id that has already been handed off to wav_player by the
 * BROADCAST event handler for built-in content. Used so the follow-up
 * AUDIO_READY event doesn't restart playback (would cause i2s errors).
 * -1 means "nothing already played", 0..N is a broadcast id match. */
static int s_already_played_bid = -1;

/* Public cancel entry point used by broadcast_ui.c screen tap.
 * Mirrors the cancel event handler logic without going through the village
 * event pipeline (tap is a local UI action). */
void app_broadcast_cancel_local(void)
{
    if (s_dl_task != NULL) {
        s_cancel_pending = true;
    }
    wav_player_stop();
    memset(&s_pending_broadcast, 0, sizeof(s_pending_broadcast));
    s_already_played_bid = -1;
}

/* Hard reset to idle. Called whenever the UI returns to the main/menu screen
 * so the device is always ready to receive the next broadcast regardless of
 * what edge case got us here (natural end, tap cancel, server cancel, error).
 * Everything transient is scrubbed; URC polling is force-resumed. */
void app_enter_idle(void)
{
    wav_player_stop();
    memset(&s_pending_broadcast, 0, sizeof(s_pending_broadcast));
    s_already_played_bid = -1;
    s_cancel_pending = false;

    /* Defensive: ensure URC polling is active. If a download task crashed
     * or was cancelled mid-way, the pause flag could be stuck. */
    village_client_pause_urc(false);
}

typedef struct {
    char filename[32];
    char priority[16];
    int  repeat;
} dl_params_t;

/* Load text from /spiffs/content/<id>/text.txt for built-in content.
 * Used as authoritative source when audio_file matches a built-in content,
 * bypassing fragile URC text parsing (which can truncate Korean UTF-8). */
static bool load_builtin_text(const char *audio_file, char *dst, size_t dst_size)
{
    if (!audio_file || !audio_file[0] || !dst || dst_size == 0) return false;

    /* Extract ID from "NNNNN.wav" */
    char id[16];
    const char *dot = strchr(audio_file, '.');
    int len = dot ? (int)(dot - audio_file) : (int)strlen(audio_file);
    if (len <= 0 || len >= (int)sizeof(id)) return false;
    memcpy(id, audio_file, len);
    id[len] = '\0';

    char path[80];
    snprintf(path, sizeof(path), "/spiffs/content/%s/text.txt", id);
    FILE *f = fopen(path, "r");
    if (!f) return false;

    size_t n = fread(dst, 1, dst_size - 1, f);
    fclose(f);
    dst[n] = '\0';

    /* Trim trailing newline/whitespace */
    while (n > 0 && (dst[n-1] == '\n' || dst[n-1] == '\r' || dst[n-1] == ' ')) {
        dst[--n] = '\0';
    }
    return n > 0;
}

/* Recursively delete everything under a directory (files + subdirs).
 * The directory itself is kept. Used for factory reset of /spiffs/download. */
static void rmdir_contents(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return;

    struct dirent *ent;
    char path[160];
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);

        struct stat st;
        if (stat(path, &st) != 0) continue;

        if (S_ISDIR(st.st_mode)) {
            rmdir_contents(path);
            rmdir(path);
        } else {
            unlink(path);
        }
    }
    closedir(d);
}

static void audio_dl_task(void *arg)
{
    dl_params_t *p = (dl_params_t *)arg;

    village_client_pause_urc(true);   /* Pause URC polling - we own I2C */
    esp_err_t ret = audio_download_file(p->filename);
    village_client_pause_urc(false);  /* Resume URC polling */

    /* If a cancel arrived while URC polling was paused, abort playback.
     * The cancel handler already stopped any prior audio and closed the UI;
     * we just drop this newly-downloaded audio on the floor. */
    if (s_cancel_pending) {
        ESP_LOGW(TAG, "Cancel pending — discarding downloaded audio %s", p->filename);
        s_cancel_pending = false;
        free(p);
        s_dl_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    if (ret == ESP_OK) {
        /* Auto-play based on priority */
        char filepath[80];
        audio_get_filepath(p->filename, filepath, sizeof(filepath));

        int pc = play_count_for_priority(p->priority);
        ESP_LOGI(TAG, "Auto-play [%s] x%d: %s", p->priority, pc, filepath);
        wav_player_play(filepath, pc);
        bool will_play = true;

        bsp_display_lock(0);
        /* Replace play screen with one that tracks the new playback.
         * watch_timer will close the UI when wav_player finishes. */
        broadcast_ui_show(p->priority, s_pending_broadcast.text, p->filename, true);
        bsp_display_unlock();
        (void)will_play;
    }

    free(p);
    s_dl_task = NULL;
    vTaskDelete(NULL);
}

/* =====================================================
 *  Village Event Handler
 * ===================================================== */
static void on_village_event(const village_event_t *evt, void *user_data)
{
    switch (evt->type) {
    case VILLAGE_EVT_BROADCAST:
        ESP_LOGI(TAG, "BROADCAST #%d [%s]: \"%s\" audio=%s size=%lu repeat=%d",
                 evt->broadcast.id, evt->broadcast.priority, evt->broadcast.text,
                 evt->broadcast.audio_file, evt->broadcast.audio_size, evt->broadcast.repeat);

        /* New broadcast arriving — clear any stale cancel flag from a
         * previous cycle so this broadcast isn't dropped by accident. */
        s_cancel_pending = false;

        /* For built-in content, prefer the locally stored text.txt over the
         * inline URC text (which can be truncated by I2C fragmentation of
         * long Korean UTF-8 strings). */
        {
            char resolved_text[256];
            const char *display_text = evt->broadcast.text;
            if (evt->broadcast.audio_file[0] &&
                audio_is_builtin(evt->broadcast.audio_file) &&
                load_builtin_text(evt->broadcast.audio_file, resolved_text, sizeof(resolved_text))) {
                display_text = resolved_text;
                ESP_LOGI(TAG, "Using local text for built-in: \"%.40s\"", display_text);
            }

            /* Cache for upcoming +AUDIOREADY event */
            s_pending_broadcast.id = evt->broadcast.id;
            snprintf(s_pending_broadcast.priority, sizeof(s_pending_broadcast.priority),
                     "%s", evt->broadcast.priority);
            snprintf(s_pending_broadcast.audio_file, sizeof(s_pending_broadcast.audio_file),
                     "%s", evt->broadcast.audio_file);
            snprintf(s_pending_broadcast.text, sizeof(s_pending_broadcast.text),
                     "%s", display_text);
            s_pending_broadcast.repeat = evt->broadcast.repeat;

            /* Show broadcast UI immediately (text-only or audio pending) */
            bsp_display_lock(0);
            bool will_play = false;
            if (evt->broadcast.audio_file[0] && audio_is_builtin(evt->broadcast.audio_file)) {
                char filepath[80];
                audio_get_filepath(evt->broadcast.audio_file, filepath, sizeof(filepath));
                ESP_LOGI(TAG, "Built-in content, play immediately: %s", filepath);

                /* Deploy content always auto-plays regardless of priority.
                 * EMERGENCY loops forever, NOTICE plays twice, GENERAL once. */
                int pc = play_count_for_priority(evt->broadcast.priority);
                wav_player_play(filepath, pc);
                will_play = true;
                /* Remember this broadcast id so the follow-up AUDIO_READY
                 * event skips restarting playback. Using the id (not an empty
                 * string sentinel) avoids stale state from previous cycles. */
                s_already_played_bid = evt->broadcast.id;
            }

            /* Pass has_audio = "audio file exists" (not "playing right now")
             * so the UI stays up during runtime download until audio starts
             * or the download-wait timeout expires. */
            bool has_audio_file = (evt->broadcast.audio_file[0] != '\0');
            broadcast_ui_show(evt->broadcast.priority,
                              display_text,
                              evt->broadcast.audio_file,
                              has_audio_file);
            bsp_display_unlock();
        }

        /* Save broadcast to download/{id}/ */
        if (evt->broadcast.id > 0) {
            char dir_path[80];
            snprintf(dir_path, sizeof(dir_path), "/spiffs/download/%05d", evt->broadcast.id);

            /* Save text.txt */
            if (evt->broadcast.text[0]) {
                char txt_path[80];
                snprintf(txt_path, sizeof(txt_path), "%s/text.txt", dir_path);
                FILE *tf = fopen(txt_path, "w");
                if (tf) {
                    fputs(evt->broadcast.text, tf);
                    fclose(tf);
                }
            }

            /* Save meta.json */
            char meta_path[80];
            snprintf(meta_path, sizeof(meta_path), "%s/meta.json", dir_path);
            FILE *mf = fopen(meta_path, "w");
            if (mf) {
                fprintf(mf, "{\"name\":\"Broadcast #%d\",\"category\":\"%s\",\"audio\":\"%s\"}",
                        evt->broadcast.id,
                        evt->broadcast.priority,
                        evt->broadcast.audio_file);
                fclose(mf);
            }
        }

        /* Display text */
        if (evt->broadcast.text[0]) {
            if (strcmp(evt->broadcast.priority, "EMERGENCY") == 0) {
                ESP_LOGW(TAG, "*** EMERGENCY: %s ***", evt->broadcast.text);
            } else {
                ESP_LOGI(TAG, "NOTICE: %s", evt->broadcast.text);
            }
            /* TODO: LVGL UI - show text */
        }
        break;

    case VILLAGE_EVT_BROADCAST_CANCEL:
        ESP_LOGW(TAG, "EMERGENCY CANCELLED");
        /* If a runtime download is in flight, flag it so the task discards
         * the audio instead of playing after the cancel. */
        if (s_dl_task != NULL) {
            s_cancel_pending = true;
        }
        wav_player_stop();
        memset(&s_pending_broadcast, 0, sizeof(s_pending_broadcast));
        s_already_played_bid = -1;
        bsp_display_lock(0);
        broadcast_ui_close();
        bsp_display_unlock();
        break;

    case VILLAGE_EVT_FACTORY_RESET:
        ESP_LOGW(TAG, "FACTORY RESET: wiping runtime cache");
        wav_player_stop();
        memset(&s_pending_broadcast, 0, sizeof(s_pending_broadcast));
        s_already_played_bid = -1;
        rmdir_contents(AUDIO_DOWNLOAD_BASE);  /* wipe /spiffs/download */
        ESP_LOGI(TAG, "Runtime cache wiped (deploy content preserved)");
        /* TODO: LVGL UI - return to home screen */
        break;

    case VILLAGE_EVT_AUDIO_READY:
        ESP_LOGI(TAG, "AUDIO READY: #%d %s", evt->audio_ready.broadcast_id, evt->audio_ready.filename);

        /* Built-in content: the BROADCAST handler may have already started
         * playback. Compare this AUDIO_READY's broadcast_id against
         * s_already_played_bid — if they match, playback is in progress and
         * we must not restart (would cause stop-then-restart and i2s errors).
         * If they don't match (e.g. BROADCAST parse failed, or a new broadcast
         * arrived), we fall through and start playback here. */
        if (audio_is_builtin(evt->audio_ready.filename)) {
            if (evt->audio_ready.broadcast_id > 0 &&
                evt->audio_ready.broadcast_id == s_already_played_bid) {
                ESP_LOGI(TAG, "Built-in #%d already playing, skip", evt->audio_ready.broadcast_id);
                break;
            }
            char filepath[80];
            audio_get_filepath(evt->audio_ready.filename, filepath, sizeof(filepath));

            const char *prio = s_pending_broadcast.priority[0] ?
                               s_pending_broadcast.priority : "NOTICE";
            ESP_LOGI(TAG, "Built-in content (%s), play immediately: %s", prio, filepath);

            /* Recover local text.txt if URC text was dropped */
            char local_text[256];
            const char *display_text = s_pending_broadcast.text;
            if (load_builtin_text(evt->audio_ready.filename, local_text, sizeof(local_text))) {
                display_text = local_text;
                snprintf(s_pending_broadcast.text, sizeof(s_pending_broadcast.text), "%s", local_text);
                ESP_LOGI(TAG, "Local text loaded: \"%.40s\"", display_text);
            }

            int pc = play_count_for_priority(prio);
            wav_player_play(filepath, pc);
            bool will_play = true;

            /* Mark as played so a duplicate AUDIO_READY won't restart it */
            s_already_played_bid = evt->audio_ready.broadcast_id;

            bsp_display_lock(0);
            /* Persistent-screen UI: show() safely replaces content in place.
             * Do NOT close() first — close() wipes s_pending_broadcast and
             * stops the wav_player we just started. */
            broadcast_ui_show(prio,
                              display_text,
                              evt->audio_ready.filename,
                              will_play);
            bsp_display_unlock();
            break;
        }

        /* Operational content: download from S3, then auto-play */
        if (s_dl_task == NULL) {
            dl_params_t *p = malloc(sizeof(dl_params_t));
            if (p) {
                snprintf(p->filename, sizeof(p->filename), "%s", evt->audio_ready.filename);
                snprintf(p->priority, sizeof(p->priority), "%s",
                         s_pending_broadcast.priority[0] ? s_pending_broadcast.priority : "GENERAL");
                p->repeat = s_pending_broadcast.repeat;
                xTaskCreate(audio_dl_task, "audio_dl", 8192, p, 3, &s_dl_task);
            }
        } else {
            ESP_LOGW(TAG, "Download already in progress, skipping %s", evt->audio_ready.filename);
        }
        break;

    case VILLAGE_EVT_SMS:
        ESP_LOGI(TAG, "New message: %s #%d", evt->sms.store, evt->sms.index);
        break;

    case VILLAGE_EVT_WEATHER:
        ESP_LOGI(TAG, "Weather: %s", evt->weather.data);
        bsp_display_lock(0);
        menu_set_weather(evt->weather.data);
        bsp_display_unlock();
        break;

    case VILLAGE_EVT_TIME_SYNC:
        ESP_LOGI(TAG, "Time: %s", evt->time_sync.datetime);
        bsp_display_lock(0);
        menu_set_time(evt->time_sync.datetime);
        bsp_display_unlock();
        break;

    case VILLAGE_EVT_CONNECTED:
        ESP_LOGI(TAG, "Server connected - ready for broadcasts");
        break;

    case VILLAGE_EVT_DISCONNECTED:
        ESP_LOGW(TAG, "Server disconnected");
        break;

    default:
        break;
    }
}

/* =====================================================
 *  GT911 Touch
 * ===================================================== */
static esp_err_t test_gt911_communication(void)
{
    ESP_LOGI(TAG, "Testing GT911 communication...");

    esp_err_t ret = bsp_i2c_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "I2C initialization failed: %s", esp_err_to_name(ret));
        return ret;
    }

    gpio_config_t io_conf = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << BSP_LCD_TOUCH_RST) | (1ULL << BSP_LCD_TOUCH_INT),
        .pull_down_en = 0,
        .pull_up_en = 0,
    };
    gpio_config(&io_conf);

    gpio_set_level(BSP_LCD_TOUCH_RST, 0);
    gpio_set_level(BSP_LCD_TOUCH_INT, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(BSP_LCD_TOUCH_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(100));

    io_conf.pin_bit_mask = (1ULL << BSP_LCD_TOUCH_INT);
    io_conf.mode = GPIO_MODE_INPUT;
    gpio_config(&io_conf);

    i2c_master_bus_handle_t i2c_handle = bsp_i2c_get_handle();
    if (i2c_handle == NULL) {
        ESP_LOGE(TAG, "Failed to get I2C handle");
        return ESP_FAIL;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x5D,
        .scl_speed_hz = 400000,
    };
    i2c_master_dev_handle_t dev_handle;
    ret = i2c_master_bus_add_device(i2c_handle, &dev_cfg, &dev_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add GT911 device: %s", esp_err_to_name(ret));
        return ret;
    }

    uint8_t reg_addr[2] = {0x81, 0x40};
    uint8_t product_id[4];
    ret = i2c_master_transmit_receive(dev_handle, reg_addr, 2, product_id, 4, 1000);

    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "GT911 OK (ID: %c%c%c%c)", product_id[0], product_id[1], product_id[2], product_id[3]);
    } else {
        ESP_LOGE(TAG, "GT911 failed: %s", esp_err_to_name(ret));
    }

    i2c_master_bus_rm_device(dev_handle);
    return ret;
}

/* =====================================================
 *  Main
 * ===================================================== */
void app_main(void)
{
    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "  Village Broadcast System (ESP32-P4)");
    ESP_LOGI(TAG, "========================================");

    /* GT911 touch test */
    test_gt911_communication();

    /* Initialize audio storage (SPIFFS) + player (ES8311 codec) */
    audio_download_init();
    wav_player_init();

    /* Village broadcast client */
    village_config_t cfg = {
        .wifi_ssid = "ASUS_2G",
        .wifi_pass = "mhte00**",
        .broker = "192.168.1.32",
        .broker_port = 1883,
        .device_id = "AA00001",
        .server_url = "http://192.168.1.32:3081",
    };
    village_client_init(&cfg);
    village_client_set_event_cb(on_village_event, NULL);
    village_client_start();

    /* Display */
    bsp_display_cfg_t disp_cfg = {
        .lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
        .buffer_size = BSP_LCD_DRAW_BUFF_SIZE,
        .double_buffer = BSP_LCD_DRAW_BUFF_DOUBLE,
        .flags = {
            .buff_dma = true,
            .buff_spiram = false,
            .sw_rotate = false,
        }
    };
    bsp_display_start_with_config(&disp_cfg);
    bsp_display_backlight_on();

    /* Load Korean fonts (memory-based, fast - reads file once then uses buffer) */
    bsp_display_lock(0);
    korean_font_init();
    menu_start();
    bsp_display_unlock();
}
