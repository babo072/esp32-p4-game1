/**
 * @file broadcast_ui.h
 * @brief Broadcast playback fullscreen UI
 *
 * Shows priority-colored fullscreen with scrolling text + audio info.
 * Auto-returns to menu when playback finishes (NOTICE/GENERAL) or
 * EMERGENCY CANCEL received.
 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Show broadcast playback screen
 * @param priority   "EMERGENCY", "NOTICE", or "GENERAL"
 * @param text       Display text (NULL or empty = audio only)
 * @param audio_file Audio filename (NULL or empty = text only)
 * @param has_audio  true if audio is currently playing via wav_player
 *
 * Must be called with LVGL lock held (bsp_display_lock).
 */
void broadcast_ui_show(const char *priority,
                       const char *text,
                       const char *audio_file,
                       bool has_audio);

/**
 * @brief Manually close the broadcast screen (e.g. on CANCEL)
 * Must be called with LVGL lock held.
 */
void broadcast_ui_close(void);

/**
 * @brief Check if the broadcast screen is currently visible
 */
bool broadcast_ui_is_active(void);

#ifdef __cplusplus
}
#endif
