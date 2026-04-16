/**
 * @file korean_font.h
 * @brief Korean font loader from dedicated flash partition
 */
#pragma once

#include "esp_err.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize Korean fonts by mmap'ing the 'font' partition
 *
 * Partition layout (custom type 0x40):
 *   [0]             : uint32_t magic   = 0x4B4F5246 ('KORF')
 *   [4]             : uint32_t font18_size
 *   [8]             : uint32_t font28_size
 *   [16]            : font18 data (lv_font_korean_18.bin)
 *   [16 + size18]   : font28 data (lv_font_korean_28.bin)
 *
 * If no header found, fallback: assume first 1.5MB is 18px, rest is 28px
 * (matches the flash layout produced by CMake flash rules)
 */
esp_err_t korean_font_init(void);

const lv_font_t *korean_font_get_18(void);
const lv_font_t *korean_font_get_28(void);

void korean_font_deinit(void);

#ifdef __cplusplus
}
#endif
