/**
 * @file audio_download.h
 * @brief Audio download from S3 via I2C AT commands (ACK-based chunked transfer)
 *
 * Protocol:
 *   AT+AUDIOGET="file.wav"         → +AUDIOGET:"file.wav",<size>
 *   AT+AUDIOREAD="file.wav",0,256  → +AUDIOREAD:0,256,<total>\r\n<binary>
 *   ... repeat until done ...
 *   → +AUDIOREAD:DONE,"file.wav",<total>  (auto-delete on S3)
 */
#pragma once

#include "esp_err.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AUDIO_CONTENT_BASE  "/spiffs/content"   /* Pre-loaded (build-time) */
#define AUDIO_DOWNLOAD_BASE "/spiffs/download"  /* Server downloads (runtime) */
#define AUDIO_CHUNK_SIZE    8192                /* 8 KB per AT+AUDIOREAD round-trip */
#define AUDIO_DOWNLOAD_KEEP 10                  /* Max downloaded broadcasts retained */

/**
 * @brief Initialize audio storage (mount SPIFFS, create directory)
 */
esp_err_t audio_download_init(void);

/**
 * @brief Download audio file from S3 to P4 SPIFFS
 * @param filename  e.g. "20002.wav"
 * @return ESP_OK on success
 */
esp_err_t audio_download_file(const char *filename);

/**
 * @brief Check if audio file exists locally (any folder)
 */
bool audio_file_exists(const char *filename);

/**
 * @brief Check if audio file is in the built-in content/ folder (read-only, pre-loaded)
 */
bool audio_is_builtin(const char *filename);

/**
 * @brief Get local file path for audio
 * @param filename  e.g. "20002.wav"
 * @param path      output buffer
 * @param path_size buffer size
 */
void audio_get_filepath(const char *filename, char *path, size_t path_size);

/**
 * @brief Mark a downloaded content as "played" (creates a marker file).
 *        Built-in content is ignored.
 */
void audio_mark_played(const char *id);

/**
 * @brief Check whether a downloaded content has been played at least once.
 */
bool audio_is_played(const char *id);

/**
 * @brief Prune downloaded cache to at most AUDIO_DOWNLOAD_KEEP entries.
 *        Delete order: played entries first, then oldest by mtime.
 */
void audio_prune_downloads(void);

#ifdef __cplusplus
}
#endif
