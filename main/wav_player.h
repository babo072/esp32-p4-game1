/**
 * @file wav_player.h
 * @brief WAV/ADPCM audio player using ES8311 codec via BSP
 */
#pragma once

#include "esp_err.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t wav_player_init(void);
/* play_count: 0 = loop forever (cancel via wav_player_stop), N = play N times */
esp_err_t wav_player_play(const char *filepath, int play_count);
esp_err_t wav_player_stop(void);
bool wav_player_is_playing(void);
esp_err_t wav_player_set_volume(int vol);

#ifdef __cplusplus
}
#endif
