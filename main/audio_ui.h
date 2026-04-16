/**
 * @file audio_ui.h
 * @brief LVGL Audio file browser and player UI
 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Create and show audio player screen
 * @param prev_screen Screen to return to (menu)
 */
void audio_ui_start(lv_obj_t *prev_screen);

#ifdef __cplusplus
}
#endif
