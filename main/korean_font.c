/**
 * @file korean_font.c
 * @brief Korean font loader using LVGL 9 memory-based binfont API
 *
 * Reads font files from SPIFFS into heap buffers once, then creates LVGL
 * font objects directly from memory (no repeated file I/O).
 */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include "korean_font.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "lvgl.h"
#include "src/font/lv_binfont_loader.h"

static const char *TAG = "korean_font";

static lv_font_t *s_font_18 = NULL;
static lv_font_t *s_font_28 = NULL;
static uint8_t *s_buf_18 = NULL;
static uint8_t *s_buf_28 = NULL;

/**
 * @brief Load a file from SPIFFS into a heap buffer (PSRAM preferred)
 */
static uint8_t *load_file(const char *path, size_t *out_size)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        ESP_LOGE(TAG, "Cannot open %s", path);
        return NULL;
    }

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (size <= 0) {
        fclose(f);
        return NULL;
    }

    /* Prefer PSRAM for large font buffers */
    uint8_t *buf = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        buf = malloc(size);
    }
    if (!buf) {
        ESP_LOGE(TAG, "Cannot allocate %ld bytes for %s", size, path);
        fclose(f);
        return NULL;
    }

    size_t n = fread(buf, 1, size, f);
    fclose(f);

    if (n != (size_t)size) {
        ESP_LOGE(TAG, "Short read on %s (%u/%ld)", path, (unsigned)n, size);
        free(buf);
        return NULL;
    }

    *out_size = size;
    ESP_LOGI(TAG, "Loaded %s (%ld bytes)", path, size);
    return buf;
}

esp_err_t korean_font_init(void)
{
    ESP_LOGI(TAG, "Loading Korean fonts into memory...");

    size_t size_18 = 0, size_28 = 0;
    s_buf_18 = load_file("/spiffs/fonts/lv_font_korean_18.bin", &size_18);
    s_buf_28 = load_file("/spiffs/fonts/lv_font_korean_28.bin", &size_28);

    if (s_buf_18) {
        s_font_18 = lv_binfont_create_from_buffer(s_buf_18, size_18);
        if (s_font_18) {
            /* Fallback to Montserrat for LVGL symbols (arrows, audio icon, etc.) */
            s_font_18->fallback = &lv_font_montserrat_20;
            ESP_LOGI(TAG, "18px font created (line_height=%d)", s_font_18->line_height);
        } else {
            ESP_LOGW(TAG, "lv_binfont_create_from_buffer failed for 18px");
        }
    }

    if (s_buf_28) {
        s_font_28 = lv_binfont_create_from_buffer(s_buf_28, size_28);
        if (s_font_28) {
            /* Fallback to Montserrat for LVGL symbols */
            s_font_28->fallback = &lv_font_montserrat_28;
            ESP_LOGI(TAG, "28px font created (line_height=%d)", s_font_28->line_height);
        } else {
            ESP_LOGW(TAG, "lv_binfont_create_from_buffer failed for 28px");
        }
    }

    if (!s_font_18 && !s_font_28) {
        ESP_LOGE(TAG, "No Korean fonts loaded");
        return ESP_FAIL;
    }
    return ESP_OK;
}

const lv_font_t *korean_font_get_18(void)
{
    return s_font_18;
}

const lv_font_t *korean_font_get_28(void)
{
    return s_font_28;
}

void korean_font_deinit(void)
{
    if (s_font_18) {
        lv_binfont_destroy(s_font_18);
        s_font_18 = NULL;
    }
    if (s_font_28) {
        lv_binfont_destroy(s_font_28);
        s_font_28 = NULL;
    }
    if (s_buf_18) { free(s_buf_18); s_buf_18 = NULL; }
    if (s_buf_28) { free(s_buf_28); s_buf_28 = NULL; }
}
