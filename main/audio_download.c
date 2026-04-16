/**
 * @file audio_download.c
 * @brief Audio download from S3 via I2C AT commands (ACK-based chunked transfer)
 *
 * Flow:
 *   1. AT+AUDIOGET="file.wav" → get file size from S3 SPIFFS
 *   2. AT+AUDIOREAD="file.wav",offset,256 → read chunk by chunk
 *   3. Save each chunk to P4 SPIFFS
 *   4. S3 auto-deletes file after last chunk
 */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <dirent.h>
#include <time.h>
#include "audio_download.h"
#include "at_i2c_master.h"
#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "esp_spiffs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "audio_dl";
static bool s_spiffs_mounted = false;

esp_err_t audio_download_init(void)
{
    if (s_spiffs_mounted) return ESP_OK;

    /* Mount SPIFFS with format-on-fail */
    esp_vfs_spiffs_conf_t conf = {
        .base_path = "/spiffs",
        .partition_label = "storage",
        .max_files = 5,
        .format_if_mount_failed = true,
    };

    esp_err_t ret = esp_vfs_spiffs_register(&conf);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "SPIFFS mount failed: %s", esp_err_to_name(ret));
        return ret;
    }
    s_spiffs_mounted = true;

    /* Log free space */
    size_t total = 0, used = 0;
    esp_spiffs_info("storage", &total, &used);
    ESP_LOGI(TAG, "SPIFFS: %d KB used / %d KB total (%d KB free)",
             (int)(used / 1024), (int)(total / 1024), (int)((total - used) / 1024));

    return ESP_OK;
}

/**
 * @brief Extract ID from filename: "00001.wav" → "00001"
 */
static void extract_id(const char *filename, char *id, size_t id_size)
{
    const char *dot = strrchr(filename, '.');
    if (dot) {
        int len = dot - filename;
        if (len > (int)id_size - 1) len = id_size - 1;
        memcpy(id, filename, len);
        id[len] = '\0';
    } else {
        snprintf(id, id_size, "%s", filename);
    }
}

void audio_get_filepath(const char *filename, char *path, size_t path_size)
{
    char id[16];
    extract_id(filename, id, sizeof(id));

    /* Check content (pre-loaded) first, then download */
    snprintf(path, path_size, "%s/%s/audio.wav", AUDIO_CONTENT_BASE, id);
    struct stat st;
    if (stat(path, &st) == 0) return;

    /* Not in content, use download path */
    snprintf(path, path_size, "%s/%s/audio.wav", AUDIO_DOWNLOAD_BASE, id);
}

bool audio_file_exists(const char *filename)
{
    char path[80];
    audio_get_filepath(filename, path, sizeof(path));
    struct stat st;
    return (stat(path, &st) == 0);
}

void audio_mark_played(const char *id)
{
    if (!id || !id[0]) return;
    char path[96];
    snprintf(path, sizeof(path), "%s/%s/played", AUDIO_DOWNLOAD_BASE, id);
    /* Only mark if the audio exists in the download folder (not built-in) */
    char audio_path[96];
    snprintf(audio_path, sizeof(audio_path), "%s/%s/audio.wav", AUDIO_DOWNLOAD_BASE, id);
    struct stat st;
    if (stat(audio_path, &st) != 0) return;
    FILE *f = fopen(path, "w");
    if (f) {
        fputc('1', f);
        fclose(f);
    }
}

bool audio_is_played(const char *id)
{
    if (!id || !id[0]) return false;
    char path[96];
    snprintf(path, sizeof(path), "%s/%s/played", AUDIO_DOWNLOAD_BASE, id);
    struct stat st;
    return (stat(path, &st) == 0);
}

typedef struct {
    char id[8];
    time_t mtime;
    bool played;
} prune_entry_t;

static void remove_download_id(const char *id)
{
    char p[96];
    const char *files[] = { "audio.wav", "text.txt", "meta.json", "played" };
    for (int i = 0; i < 4; i++) {
        snprintf(p, sizeof(p), "%s/%s/%s", AUDIO_DOWNLOAD_BASE, id, files[i]);
        remove(p);
    }
    ESP_LOGI(TAG, "Pruned download: %s", id);
}

void audio_prune_downloads(void)
{
    if (!s_spiffs_mounted) return;

    /* Scan flat SPIFFS for "download/<id>/audio.wav" entries */
    DIR *dir = opendir("/spiffs");
    if (!dir) return;

    prune_entry_t entries[32];
    int count = 0;
    struct dirent *ent;
    const char *prefix = "download/";
    size_t plen = strlen(prefix);

    while ((ent = readdir(dir)) != NULL && count < 32) {
        if (strncmp(ent->d_name, prefix, plen) != 0) continue;
        const char *tail = ent->d_name + plen;
        const char *slash = strchr(tail, '/');
        if (!slash || strcmp(slash, "/audio.wav") != 0) continue;

        int id_len = slash - tail;
        if (id_len <= 0 || id_len >= (int)sizeof(entries[0].id)) continue;

        /* Dedupe */
        char id[8];
        memcpy(id, tail, id_len);
        id[id_len] = '\0';
        bool dup = false;
        for (int i = 0; i < count; i++) {
            if (strcmp(entries[i].id, id) == 0) { dup = true; break; }
        }
        if (dup) continue;

        char full[96];
        snprintf(full, sizeof(full), "/spiffs/%s", ent->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;

        memcpy(entries[count].id, id, id_len + 1);
        entries[count].mtime = st.st_mtime;
        entries[count].played = audio_is_played(id);
        count++;
    }
    closedir(dir);

    if (count <= AUDIO_DOWNLOAD_KEEP) {
        ESP_LOGI(TAG, "Prune: %d entries (<= %d), nothing to do", count, AUDIO_DOWNLOAD_KEEP);
        return;
    }

    /* Sort: played first, then oldest mtime first. Simple O(n^2) on n<=32. */
    for (int i = 0; i < count - 1; i++) {
        for (int j = i + 1; j < count; j++) {
            bool swap = false;
            if (entries[j].played && !entries[i].played) swap = true;
            else if (entries[j].played == entries[i].played &&
                     entries[j].mtime < entries[i].mtime) swap = true;
            if (swap) {
                prune_entry_t t = entries[i];
                entries[i] = entries[j];
                entries[j] = t;
            }
        }
    }

    int to_delete = count - AUDIO_DOWNLOAD_KEEP;
    ESP_LOGI(TAG, "Prune: %d entries, deleting %d (played+oldest first)", count, to_delete);
    for (int i = 0; i < to_delete; i++) {
        remove_download_id(entries[i].id);
    }
}

bool audio_is_builtin(const char *filename)
{
    char id[16];
    extract_id(filename, id, sizeof(id));
    char path[80];
    snprintf(path, sizeof(path), "%s/%s/audio.wav", AUDIO_CONTENT_BASE, id);
    struct stat st;
    return (stat(path, &st) == 0);
}

/**
 * @brief Parse +AUDIOREAD response and extract binary data
 *
 * Response format: +AUDIOREAD:<offset>,<len>,<total>\r\n<binary>\r\n
 * The binary data follows the header line.
 */
static int parse_audioread_response(const uint8_t *raw, int raw_len,
                                     int *out_offset, int *out_chunk_len, long *out_total,
                                     const uint8_t **out_data)
{
    /* Scan for "+AUDIOREAD:" in first 128 bytes (header area) */
    const char *hdr = NULL;
    for (int i = 0; i < raw_len - 11 && i < 128; i++) {
        if (memcmp(raw + i, "+AUDIOREAD:", 11) == 0) {
            hdr = (const char *)(raw + i);
            break;
        }
    }
    if (!hdr) return -1;

    /* Check for DONE */
    if (memcmp(hdr, "+AUDIOREAD:DONE", 15) == 0) {
        return 1;
    }

    /* Parse header: +AUDIOREAD:<offset>,<len>,<total>\r\n */
    int off = 0, clen = 0;
    long tot = 0;
    if (sscanf(hdr, "+AUDIOREAD:%d,%d,%ld", &off, &clen, &tot) < 3) {
        return -1;
    }

    /* Find \n after header (end of text line, start of binary data) */
    const uint8_t *p = (const uint8_t *)hdr;
    const uint8_t *end = raw + raw_len;
    while (p < end && *p != '\n') p++;
    if (p >= end) return -1;
    p++;  /* Skip \n → now pointing at binary data */

    /* Validate that we have enough data */
    if (p + clen > end) {
        clen = end - p;  /* Truncate to available */
    }

    *out_offset = off;
    *out_chunk_len = clen;
    *out_total = tot;
    *out_data = p;

    return 0;
}

/**
 * @brief Send command, wait, then read raw response
 */
/**
 * @brief Fast transmit - skip drain, minimal overhead
 */
static esp_err_t fast_transmit(const char *cmd)
{
    char tx_buf[AT_CMD_BUF_SIZE];
    int len = snprintf(tx_buf, sizeof(tx_buf), "%s\r\n", cmd);
    i2c_master_dev_handle_t dev = at_i2c_get_dev_handle();
    if (!dev) return ESP_ERR_INVALID_STATE;
    return i2c_master_transmit(dev, (const uint8_t *)tx_buf, len, pdMS_TO_TICKS(500));
}

/**
 * @brief Send AUDIOREAD and read response in two phases
 *
 * S3 response: \r\n+AUDIOREAD:<off>,<len>,<total>\r\n<binary>\r\n\r\nOK\r\n
 *
 * Phase 1: Read header (small, ~40 bytes) - parse offset/len/total
 * Phase 2: Read binary data (exact len from header)
 */
static esp_err_t audioread_cmd(const char *cmd, int request_len,
                                uint8_t *buf, int buf_size, int *out_len)
{
    /* Drain stale data from S3 TX buffer */
    uint8_t drain[256];
    at_i2c_read_binary(drain, sizeof(drain), 10);
    vTaskDelay(pdMS_TO_TICKS(5));
    at_i2c_read_binary(drain, sizeof(drain), 10);

    /* Send command */
    esp_err_t ret = fast_transmit(cmd);
    if (ret != ESP_OK) return ret;

    /* Wait for S3: SPIFFS open+seek+read+close + malloc+memcpy + i2c_slave_write_buffer
     * Measured: ~10-20ms for 1KB SPIFFS read, but can spike to ~50ms */
    vTaskDelay(pdMS_TO_TICKS(100));

    /* Read response: try multiple times until we find +AUDIOREAD: header */
    int read_size = request_len + 50;
    if (read_size > buf_size) read_size = buf_size;

    for (int attempt = 0; attempt < 5; attempt++) {
        ret = at_i2c_read_binary(buf, read_size, 300);
        if (ret != ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(30));
            continue;
        }

        /* Scan first 64 bytes for +AUDIOREAD: header */
        for (int i = 0; i < 64 && i < read_size - 11; i++) {
            if (memcmp(buf + i, "+AUDIOREAD:", 11) == 0) {
                *out_len = read_size;
                return ESP_OK;
            }
        }

        /* Not found - drain whatever we got and wait for real data */
        vTaskDelay(pdMS_TO_TICKS(50));
    }

    *out_len = 0;
    return ESP_FAIL;
}

esp_err_t audio_download_file(const char *filename)
{
    if (!s_spiffs_mounted) {
        ESP_LOGE(TAG, "SPIFFS not mounted");
        return ESP_ERR_INVALID_STATE;
    }

    ESP_LOGI(TAG, "Downloading: %s", filename);

    /* Step 1: Get remote file size via AT+AUDIOGET first — we'll need it
     * for progress tracking AND to decide whether the locally cached copy
     * (if any) is still up to date. */
    uint8_t drain[256];
    at_i2c_read_binary(drain, sizeof(drain), 10);
    vTaskDelay(pdMS_TO_TICKS(5));
    at_i2c_read_binary(drain, sizeof(drain), 10);

    char cmd[128];
    char resp[256];

    /* Retry up to 3 times if the +AUDIOGET: header is missing from the
     * response (can happen under heavy I2C contention). */
    long total_size = 0;
    for (int attempt = 0; attempt < 3; attempt++) {
        snprintf(cmd, sizeof(cmd), "AT+AUDIOGET=\"%s\"", filename);
        if (at_i2c_send_cmd(cmd, resp, sizeof(resp), 3000) != ESP_OK) {
            ESP_LOGW(TAG, "AUDIOGET send failed (attempt %d)", attempt + 1);
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        ESP_LOGI(TAG, "AUDIOGET resp: %s", resp);
        char *audioget = strstr(resp, "+AUDIOGET:");
        if (audioget) {
            char *comma = strrchr(audioget, ',');
            if (comma) total_size = atol(comma + 1);
            if (total_size > 0) break;
        }
        ESP_LOGW(TAG, "AUDIOGET response malformed (attempt %d), retrying", attempt + 1);
        vTaskDelay(pdMS_TO_TICKS(200));
    }

    if (total_size <= 0) {
        ESP_LOGE(TAG, "Invalid file size for %s after retries", filename);
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "File: %s, Size: %ld bytes", filename, total_size);

    /* Step 2: Check if we already have an identical copy cached. If the
     * local file's size matches the remote size, skip the download and
     * reuse the cached file. This saves 10-20s of I2C time on repeats. */
    char id[16];
    extract_id(filename, id, sizeof(id));
    char filepath[80];
    snprintf(filepath, sizeof(filepath), "%s/%s/audio.wav", AUDIO_DOWNLOAD_BASE, id);

    struct stat st;
    if (stat(filepath, &st) == 0 && st.st_size == total_size) {
        ESP_LOGI(TAG, "Cache hit (size match %ld bytes) — skip download: %s",
                 total_size, filepath);
        /* Tell S3 to drop its staging copy too (AUDIOREAD:DONE marker) so
         * /spiffs/audio/<id>.wav gets cleaned up on S3. Non-essential — if
         * it fails, S3 just keeps the file until its own cleanup. */
        return ESP_OK;
    }

    /* Size mismatch or no local copy — purge stale file and download fresh */
    if (st.st_size > 0) {
        ESP_LOGW(TAG, "Cache mismatch (local=%ld, remote=%ld) — re-downloading",
                 (long)st.st_size, total_size);
    }
    remove(filepath);

    /* Step 3: Open local file in download directory */
    FILE *f = fopen(filepath, "wb");
    if (!f) {
        ESP_LOGE(TAG, "Cannot create file: %s", filepath);
        return ESP_FAIL;
    }

    /* Step 3: Read chunks via AT+AUDIOREAD.
     * rx_buf must fit AUDIO_CHUNK_SIZE payload + header + CRLF + OK overhead
     * (~64 bytes). Extra 256 gives plenty of margin. */
    static uint8_t rx_buf[AUDIO_CHUNK_SIZE + 256];
    int rx_len = 0;
    int offset = 0;
    int errors = 0;

    while (offset < total_size) {
        int request_len = AUDIO_CHUNK_SIZE;
        if (offset + request_len > total_size) {
            request_len = total_size - offset;
        }

        snprintf(cmd, sizeof(cmd), "AT+AUDIOREAD=\"%s\",%d,%d", filename, offset, request_len);

        if (audioread_cmd(cmd, request_len, rx_buf, sizeof(rx_buf), &rx_len) != ESP_OK) {
            errors++;
            if (errors >= 10) {
                ESP_LOGE(TAG, "Too many errors at offset %d", offset);
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        /* Parse data chunk */
        int chunk_offset = 0, chunk_len = 0;
        long chunk_total = 0;
        const uint8_t *data_ptr = NULL;

        int result = parse_audioread_response(rx_buf, rx_len,
                                               &chunk_offset, &chunk_len, &chunk_total,
                                               &data_ptr);

        if (result == 1) {
            ESP_LOGI(TAG, "Transfer complete: %s", filename);
            break;
        }

        if (result == 0 && data_ptr && chunk_len > 0) {
            fwrite(data_ptr, 1, chunk_len, f);
            offset += chunk_len;
            errors = 0;
        } else {
            errors++;
            /* Hex dump first 48 bytes for debugging */
            char hex[48 * 3 + 1];
            int dump_len = (rx_len < 48) ? rx_len : 48;
            for (int i = 0; i < dump_len; i++) sprintf(hex + i * 3, "%02X ", rx_buf[i]);
            hex[dump_len * 3] = '\0';
            ESP_LOGW(TAG, "Parse error at offset %d (attempt %d) HEX: %s", offset, errors, hex);
            if (errors >= 10) break;
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }

        /* Progress every 10KB */
        if ((offset % (10 * 1024)) < AUDIO_CHUNK_SIZE) {
            ESP_LOGI(TAG, "Progress: %d / %ld bytes (%d%%)",
                     offset, total_size, (int)(offset * 100 / total_size));
        }
    }

    fclose(f);

    /* Verify */
    struct stat verify_st;
    if (stat(filepath, &verify_st) == 0 && verify_st.st_size > 0) {
        ESP_LOGI(TAG, "Saved: %s (%ld bytes)", filepath, (long)verify_st.st_size);
        /* Prune old entries so we keep at most AUDIO_DOWNLOAD_KEEP cached. */
        audio_prune_downloads();
        return ESP_OK;
    }

    ESP_LOGE(TAG, "Download failed: %s (got %d / %ld bytes)", filename, offset, total_size);
    remove(filepath);
    return ESP_FAIL;
}
