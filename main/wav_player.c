/**
 * @file audio_player.c
 * @brief WAV audio player with IMA ADPCM decoder using ES8311 codec via BSP
 *
 * Supports:
 *   - PCM WAV (format 1): direct playback
 *   - IMA ADPCM WAV (format 0x11): decode to 16-bit PCM, then play
 *   - 8kHz mono (village broadcast standard)
 */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "wav_player.h"
#include "bsp/esp-bsp.h"
#include "esp_codec_dev.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "audio_play";

static esp_codec_dev_handle_t s_spk_dev = NULL;
static TaskHandle_t s_play_task = NULL;
static volatile bool s_playing = false;
static volatile bool s_stop_request = false;
static int s_volume = 60;
static int s_sw_gain = 1;  /* Software gain multiplier (1=normal, 2=2x, 4=4x) */

/* =====================================================
 *  IMA ADPCM Decoder
 * ===================================================== */

static const int ima_index_table[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};

static const int ima_step_table[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

typedef struct {
    int16_t predicted;
    int step_index;
} ima_state_t;

static int16_t ima_decode_nibble(ima_state_t *state, uint8_t nibble)
{
    int step = ima_step_table[state->step_index];
    int diff = step >> 3;

    if (nibble & 1) diff += step >> 2;
    if (nibble & 2) diff += step >> 1;
    if (nibble & 4) diff += step;
    if (nibble & 8) diff = -diff;

    int predicted = state->predicted + diff;
    if (predicted > 32767) predicted = 32767;
    if (predicted < -32768) predicted = -32768;
    state->predicted = (int16_t)predicted;

    state->step_index += ima_index_table[nibble];
    if (state->step_index < 0) state->step_index = 0;
    if (state->step_index > 88) state->step_index = 88;

    return state->predicted;
}

/**
 * @brief Decode one IMA ADPCM block (256 bytes) to PCM samples
 * @param block      ADPCM block data (block_align bytes)
 * @param block_size Block size (typically 256)
 * @param pcm_out    Output PCM buffer (must hold (block_size - 4) * 2 + 1 samples)
 * @return Number of PCM samples written
 */
static int ima_decode_block(const uint8_t *block, int block_size, int16_t *pcm_out)
{
    /* Block header: 4 bytes */
    /* [0-1] = predicted value (int16_t, little-endian) */
    /* [2]   = step index */
    /* [3]   = reserved (0) */
    ima_state_t state;
    state.predicted = (int16_t)(block[0] | (block[1] << 8));
    state.step_index = block[2];
    if (state.step_index > 88) state.step_index = 88;

    int out_idx = 0;
    pcm_out[out_idx++] = state.predicted;

    /* Decode data bytes (each byte = 2 nibbles = 2 samples) */
    for (int i = 4; i < block_size; i++) {
        uint8_t byte = block[i];
        pcm_out[out_idx++] = ima_decode_nibble(&state, byte & 0x0F);
        pcm_out[out_idx++] = ima_decode_nibble(&state, (byte >> 4) & 0x0F);
    }

    return out_idx;
}

/* =====================================================
 *  WAV Parsing
 * ===================================================== */

typedef struct {
    uint16_t audio_format;
    uint16_t channels;
    uint32_t sample_rate;
    uint16_t block_align;
    uint16_t bits_per_sample;
    uint32_t data_size;
    long     data_offset;
} wav_info_t;

static bool parse_wav_header(FILE *f, wav_info_t *info)
{
    uint8_t hdr[12];
    if (fread(hdr, 1, 12, f) != 12) return false;

    /* Debug: dump first 12 bytes */
    ESP_LOGI(TAG, "WAV header: %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X",
             hdr[0], hdr[1], hdr[2], hdr[3], hdr[4], hdr[5],
             hdr[6], hdr[7], hdr[8], hdr[9], hdr[10], hdr[11]);

    if (memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0) {
        ESP_LOGE(TAG, "Not RIFF/WAVE: %.4s / %.4s", hdr, hdr + 8);
        return false;
    }

    /* Parse chunks */
    bool got_fmt = false, got_data = false;
    char chunk_id[4];
    uint32_t chunk_size;

    while (fread(chunk_id, 1, 4, f) == 4 && fread(&chunk_size, 1, 4, f) == 4) {
        long chunk_start = ftell(f);

        if (memcmp(chunk_id, "fmt ", 4) == 0) {
            uint8_t fmt[20];
            int read_size = (chunk_size < sizeof(fmt)) ? chunk_size : sizeof(fmt);
            if (fread(fmt, 1, read_size, f) != read_size) return false;

            info->audio_format   = fmt[0] | (fmt[1] << 8);
            info->channels       = fmt[2] | (fmt[3] << 8);
            info->sample_rate    = fmt[4] | (fmt[5] << 8) | (fmt[6] << 16) | (fmt[7] << 24);
            info->block_align    = fmt[12] | (fmt[13] << 8);
            info->bits_per_sample = fmt[14] | (fmt[15] << 8);
            got_fmt = true;
        }
        else if (memcmp(chunk_id, "data", 4) == 0) {
            info->data_size = chunk_size;
            info->data_offset = ftell(f);
            got_data = true;
            break;  /* data is the last chunk we need */
        }

        /* Seek to next chunk */
        fseek(f, chunk_start + chunk_size, SEEK_SET);
        /* Chunks are word-aligned */
        if (chunk_size & 1) fseek(f, 1, SEEK_CUR);
    }

    return got_fmt && got_data;
}

/* =====================================================
 *  Playback
 * ===================================================== */

esp_err_t wav_player_init(void)
{
    if (s_spk_dev) return ESP_OK;

    s_spk_dev = bsp_audio_codec_speaker_init();
    if (!s_spk_dev) {
        ESP_LOGE(TAG, "Speaker codec init failed");
        return ESP_FAIL;
    }

    esp_codec_dev_set_out_vol(s_spk_dev, s_volume);
    ESP_LOGI(TAG, "Audio player initialized (vol: %d)", s_volume);
    return ESP_OK;
}

esp_err_t wav_player_set_volume(int vol)
{
    if (vol < 0) vol = 0;
    if (vol > 100) vol = 100;
    s_volume = vol;
    if (s_spk_dev) {
        esp_codec_dev_set_out_vol(s_spk_dev, s_volume);
    }
    return ESP_OK;
}

bool wav_player_is_playing(void)
{
    return s_playing;
}

static void play_wav_file(const char *filepath, int play_count)
{
    FILE *f = fopen(filepath, "rb");
    if (!f) {
        ESP_LOGE(TAG, "Cannot open: %s", filepath);
        return;
    }

    wav_info_t info = {0};
    if (!parse_wav_header(f, &info)) {
        ESP_LOGE(TAG, "Invalid WAV file: %s", filepath);
        fclose(f);
        return;
    }

    const char *fmt_name = "Unknown";
    if (info.audio_format == 1) fmt_name = "PCM";
    else if (info.audio_format == 0x11) fmt_name = "IMA ADPCM";

    ESP_LOGI(TAG, "Playing: %s (%s, %luHz, %d-bit, %dch, %lu bytes)",
             filepath, fmt_name,
             (unsigned long)info.sample_rate, (int)info.bits_per_sample,
             (int)info.channels, (unsigned long)info.data_size);

    /* Configure codec for 16-bit stereo PCM output
     * I2S on this board is stereo, so we always open with 2 channels
     * and convert mono to stereo in software */
    esp_codec_dev_sample_info_t fs = {
        .sample_rate = info.sample_rate,
        .channel = 2,
        .bits_per_sample = 16,
    };
    esp_codec_dev_open(s_spk_dev, &fs);

    if (info.audio_format == 0x11) {
        /* ---- IMA ADPCM playback ---- */
        int block_align = info.block_align;  /* 256 for our files */
        /* Each block: 4 bytes header + (block_align-4) data bytes
         * Each data byte = 2 samples, plus 1 sample from header
         * Total samples per block = (block_align - 4) * 2 + 1 */
        int samples_per_block = (block_align - 4) * 2 + 1;
        uint8_t *adpcm_block = malloc(block_align);
        int16_t *pcm_buf = malloc(samples_per_block * sizeof(int16_t));

        if (!adpcm_block || !pcm_buf) {
            ESP_LOGE(TAG, "Malloc failed for ADPCM decode");
            free(adpcm_block);
            free(pcm_buf);
            esp_codec_dev_close(s_spk_dev);
            fclose(f);
            return;
        }

        int played = 0;
        do {
            fseek(f, info.data_offset, SEEK_SET);
            int remaining = info.data_size;

            while (remaining >= block_align && !s_stop_request) {
                int n = fread(adpcm_block, 1, block_align, f);
                if (n < block_align) break;

                int pcm_samples = ima_decode_block(adpcm_block, block_align, pcm_buf);

                /* Software gain amplification */
                if (s_sw_gain > 1) {
                    for (int s = 0; s < pcm_samples; s++) {
                        int32_t val = (int32_t)pcm_buf[s] * s_sw_gain;
                        if (val > 32767) val = 32767;
                        if (val < -32768) val = -32768;
                        pcm_buf[s] = (int16_t)val;
                    }
                }

                /* Mono to stereo: duplicate each sample for L+R */
                int16_t stereo_buf[505 * 2];  /* max samples_per_block = 505 */
                for (int s = 0; s < pcm_samples; s++) {
                    stereo_buf[s * 2]     = pcm_buf[s];  /* Left */
                    stereo_buf[s * 2 + 1] = pcm_buf[s];  /* Right */
                }

                esp_codec_dev_write(s_spk_dev, stereo_buf, pcm_samples * 2 * sizeof(int16_t));
                remaining -= block_align;
            }

            if (s_stop_request) break;
            played++;
            bool more = (play_count == 0) || (played < play_count);
            if (more) ESP_LOGI(TAG, "Repeating (%d/%d): %s",
                               played + 1, play_count, filepath);
            if (!more) break;
        } while (!s_stop_request);

        free(adpcm_block);
        free(pcm_buf);
    }
    else if (info.audio_format == 1) {
        /* ---- PCM playback (direct) ---- */
        uint8_t buf[2048];
        int n;
        int played = 0;

        do {
            fseek(f, info.data_offset, SEEK_SET);

            while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
                if (s_stop_request) break;
                esp_codec_dev_write(s_spk_dev, buf, n);
            }

            if (s_stop_request) break;
            played++;
            bool more = (play_count == 0) || (played < play_count);
            if (more) ESP_LOGI(TAG, "Repeating (%d/%d): %s",
                               played + 1, play_count, filepath);
            if (!more) break;
        } while (!s_stop_request);
    }
    else {
        ESP_LOGE(TAG, "Unsupported format: 0x%04X", info.audio_format);
    }

    esp_codec_dev_close(s_spk_dev);
    fclose(f);
    ESP_LOGI(TAG, "Playback finished: %s", filepath);
}

typedef struct {
    char filepath[64];
    int  play_count;   /* 0 = forever, N = play N times */
} play_params_t;

static void play_task(void *arg)
{
    play_params_t *params = (play_params_t *)arg;

    s_playing = true;
    s_stop_request = false;

    play_wav_file(params->filepath, params->play_count);

    s_playing = false;
    s_play_task = NULL;
    free(params);
    vTaskDelete(NULL);
}

esp_err_t wav_player_play(const char *filepath, int play_count)
{
    if (!s_spk_dev) {
        ESP_LOGE(TAG, "Audio not initialized");
        return ESP_ERR_INVALID_STATE;
    }

    /* If a previous playback is still alive, flag it to stop and wait a
     * short moment for the task to exit. This wait is bounded — up to ~1 s
     * — and runs in the caller's context (typically audio_dl_task or a
     * background task, NOT the LVGL task). */
    if (s_playing) {
        wav_player_stop();
        for (int i = 0; i < 10 && s_playing; i++) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }

    /* Make sure output is un-muted for the new playback. */
    if (s_spk_dev) {
        esp_codec_dev_set_out_mute(s_spk_dev, false);
    }

    play_params_t *params = malloc(sizeof(play_params_t));
    if (!params) return ESP_ERR_NO_MEM;

    snprintf(params->filepath, sizeof(params->filepath), "%s", filepath);
    params->play_count = play_count;

    xTaskCreate(play_task, "audio_play", 16384, params, 5, &s_play_task);
    return ESP_OK;
}

/* Non-blocking stop. Sets the mute + stop_request flags and returns
 * immediately. The play task polls s_stop_request on each block and exits
 * on its own. This avoids a 2-second vTaskDelay loop that would block the
 * LVGL task when called from an event callback and corrupt LVGL state.
 *
 * A subsequent wav_player_play() handles the unmute: it waits briefly for
 * the old task to finish and then starts the new playback un-muted. */
esp_err_t wav_player_stop(void)
{
    if (!s_playing) return ESP_OK;

    ESP_LOGI(TAG, "Stopping playback (async)");

    /* Mute the I2S DMA output immediately so the speaker goes silent
     * within one audio block (~63 ms) instead of draining the full
     * ~2 s DMA buffer. */
    if (s_spk_dev) {
        esp_codec_dev_set_out_mute(s_spk_dev, true);
    }
    s_stop_request = true;
    return ESP_OK;
}
