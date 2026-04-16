/**
 * @file village_client.c
 * @brief Village Broadcast Client for ESP32-P4
 *
 * Background task that:
 *   1. Initializes S3 AT module (WiFi → MQTT → Village start)
 *   2. Polls I2C for URCs (unsolicited responses)
 *   3. Parses URCs and dispatches events via callback
 */
#include <string.h>
#include <stdio.h>
#include "village_client.h"
#include "at_i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "village";

static village_config_t s_cfg;
static village_state_t s_state = VILLAGE_STATE_INIT;
static village_event_cb_t s_event_cb = NULL;
static void *s_event_user_data = NULL;
static TaskHandle_t s_task_handle = NULL;
static bool s_running = false;
static volatile bool s_urc_paused = false;

/* =====================================================
 *  URC Parser
 * ===================================================== */

static void dispatch_event(const village_event_t *evt)
{
    if (s_event_cb) {
        s_event_cb(evt, s_event_user_data);
    }
}

/**
 * @brief Extract quoted string from URC: +"text" → text
 */
static int extract_quoted(const char *src, char *dst, size_t dst_size)
{
    const char *start = strchr(src, '"');
    if (!start) return -1;
    start++;
    const char *end = strchr(start, '"');
    if (!end) return -1;
    int len = end - start;
    if (len >= (int)dst_size) len = dst_size - 1;
    memcpy(dst, start, len);
    dst[len] = '\0';
    return len;
}

/* Extract one quoted CSV field starting at or before p, write into dst,
 * return pointer past the trailing comma (or past the closing quote if at EOL).
 *
 * Resilient to a dropped closing quote (observed on flaky I2C transport):
 *   "hello",world  → dst="hello",  p points to "world"
 *   "hello,world   → dst="hello",  p points to "world" (treat comma as terminator)
 *
 * Returns NULL only if the opening quote is missing or the field is empty. */
static const char *parse_quoted_field(const char *p, char *dst, size_t dst_size)
{
    if (!p) return NULL;
    while (*p == ' ') p++;
    if (*p != '"') { if (dst_size) dst[0] = '\0'; return NULL; }
    p++;                              /* past opening quote */

    const char *end = p;
    while (*end && *end != '"' && *end != '\r' && *end != '\n') {
        /* Stop at a comma if no closing quote has been seen — handles a
         * corrupted URC where the closing " was dropped in transit. */
        if (*end == ',') break;
        end++;
    }

    size_t len = (size_t)(end - p);
    if (len >= dst_size) len = dst_size - 1;
    memcpy(dst, p, len);
    dst[len] = '\0';

    p = end;
    if (*p == '"') p++;              /* consume closing quote if present */
    if (*p == ',') p++;              /* consume trailing comma */
    return p;
}

/**
 * @brief Parse a single URC line and dispatch event
 */
static void parse_urc(const char *line)
{
    village_event_t evt = {0};

    /* +BROADCAST:CANCEL */
    if (strcmp(line, "+BROADCAST:CANCEL") == 0) {
        evt.type = VILLAGE_EVT_BROADCAST_CANCEL;
        ESP_LOGW(TAG, "BROADCAST CANCEL");
        dispatch_event(&evt);
        return;
    }

    /* +FACTORYRESET — server asked device to wipe runtime cache */
    if (strcmp(line, "+FACTORYRESET") == 0) {
        evt.type = VILLAGE_EVT_FACTORY_RESET;
        ESP_LOGW(TAG, "FACTORY RESET");
        dispatch_event(&evt);
        return;
    }

    /* +BROADCAST:<id>,"<priority>","<text>","<audioFile>",<audioSize>,<repeat>[,<contentId>] */
    if (strncmp(line, "+BROADCAST:", 11) == 0) {
        evt.type = VILLAGE_EVT_BROADCAST;
        const char *p = line + 11;

        /* Field 1: broadcast id (unquoted int) */
        evt.broadcast.id = atoi(p);
        p = strchr(p, ',');
        if (!p) return;
        p++;

        /* Field 2: priority (quoted) */
        p = parse_quoted_field(p, evt.broadcast.priority, sizeof(evt.broadcast.priority));
        if (!p) return;

        /* Field 3: text (quoted, may be empty) */
        p = parse_quoted_field(p, evt.broadcast.text, sizeof(evt.broadcast.text));
        if (!p) return;

        /* Field 4: audio filename (quoted, may be empty) */
        p = parse_quoted_field(p, evt.broadcast.audio_file, sizeof(evt.broadcast.audio_file));
        if (!p) return;

        /* Field 5: audio size (unquoted) */
        evt.broadcast.audio_size = strtoul(p, NULL, 10);
        p = strchr(p, ',');
        if (p) p++;

        /* Field 6: repeat (unquoted) */
        if (p) {
            evt.broadcast.repeat = atoi(p);
            p = strchr(p, ',');
            if (p) p++;
        }

        /* Field 7: content_id (optional, unquoted) */
        if (p) {
            evt.broadcast.content_id = atoi(p);
        }

        ESP_LOGI(TAG, "BROADCAST #%d %s: text=\"%.30s\" audio=\"%s\" size=%lu repeat=%d content=%d",
                 evt.broadcast.id, evt.broadcast.priority, evt.broadcast.text,
                 evt.broadcast.audio_file, evt.broadcast.audio_size,
                 evt.broadcast.repeat, evt.broadcast.content_id);
        dispatch_event(&evt);
        return;
    }

    /* +AUDIOREADY:<broadcastId>,"<filename>",LOCAL */
    if (strncmp(line, "+AUDIOREADY:", 12) == 0) {
        evt.type = VILLAGE_EVT_AUDIO_READY;
        evt.audio_ready.broadcast_id = atoi(line + 12);
        extract_quoted(line + 12, evt.audio_ready.filename, sizeof(evt.audio_ready.filename));
        ESP_LOGI(TAG, "AUDIO READY: #%d %s", evt.audio_ready.broadcast_id, evt.audio_ready.filename);
        dispatch_event(&evt);
        return;
    }

    /* +CMTI:"store",idx */
    if (strncmp(line, "+CMTI:", 6) == 0) {
        evt.type = VILLAGE_EVT_SMS;
        extract_quoted(line + 6, evt.sms.store, sizeof(evt.sms.store));
        const char *comma = strrchr(line, ',');
        if (comma) evt.sms.index = atoi(comma + 1);
        ESP_LOGI(TAG, "New message: %s #%d", evt.sms.store, evt.sms.index);
        dispatch_event(&evt);
        return;
    }

    /* +WEATHER:"data" */
    if (strncmp(line, "+WEATHER:", 9) == 0) {
        evt.type = VILLAGE_EVT_WEATHER;
        extract_quoted(line + 9, evt.weather.data, sizeof(evt.weather.data));
        ESP_LOGI(TAG, "Weather: %s", evt.weather.data);
        dispatch_event(&evt);
        return;
    }

    /* +CCLK:"datetime" */
    if (strncmp(line, "+CCLK:", 6) == 0) {
        evt.type = VILLAGE_EVT_TIME_SYNC;
        extract_quoted(line + 6, evt.time_sync.datetime, sizeof(evt.time_sync.datetime));
        ESP_LOGI(TAG, "Time sync: %s", evt.time_sync.datetime);
        dispatch_event(&evt);
        return;
    }

    /* +AUDIOPLAY:<category>,<filename> - fallback from S3 download worker */
    if (strncmp(line, "+AUDIOPLAY:", 11) == 0) {
        evt.type = VILLAGE_EVT_AUDIO_READY;
        evt.audio_ready.broadcast_id = 0;
        /* Parse: +AUDIOPLAY:NOTICE,20005.wav */
        const char *comma = strchr(line + 11, ',');
        if (comma) {
            snprintf(evt.audio_ready.filename, sizeof(evt.audio_ready.filename), "%s", comma + 1);
        }
        ESP_LOGI(TAG, "AUDIO READY (legacy): %s", evt.audio_ready.filename);
        dispatch_event(&evt);
        return;
    }

    /* +IOTDATA:"topic","data" - raw MQTT data (ignored, S3 sends +BROADCAST) */
    if (strncmp(line, "+IOTDATA:", 9) == 0) {
        return;
    }
}

/**
 * @brief Parse response/URC buffer - may contain multiple lines
 */
static void parse_response(const char *data)
{
    if (!data || data[0] == '\0') return;

    char buf[512];
    strncpy(buf, data, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    /* Split by \r\n and process each line */
    char *line = strtok(buf, "\r\n");
    while (line) {
        /* Skip empty lines and echo/OK/ERROR */
        if (line[0] == '+') {
            parse_urc(line);
        }
        line = strtok(NULL, "\r\n");
    }
}

/* =====================================================
 *  I2C URC Polling
 * ===================================================== */

/**
 * @brief Poll slave for pending URCs (no command sent, just read)
 */
/* Accumulation buffer for split URCs */
static char s_urc_accum[512];
static int s_urc_accum_len = 0;

static void poll_urc(void)
{
    if (s_urc_paused) return;

    uint8_t rx_buf[128];
    int len = 0;

    esp_err_t ret = at_i2c_read_raw(rx_buf, sizeof(rx_buf), &len, 50);
    if (ret != ESP_OK || len < 2) {
        return;  /* keep any partial line buffered for next poll */
    }

    /* Append to accumulation buffer */
    int space = sizeof(s_urc_accum) - 1 - s_urc_accum_len;
    int copy = (len < space) ? len : space;
    memcpy(s_urc_accum + s_urc_accum_len, rx_buf, copy);
    s_urc_accum_len += copy;
    s_urc_accum[s_urc_accum_len] = '\0';

    /* Process all complete lines (ending with \n), keep remainder for next poll */
    char *last_lf = strrchr(s_urc_accum, '\n');
    if (!last_lf) {
        /* No complete line yet — wait for more data (or drop if buffer nearly full) */
        if (s_urc_accum_len >= (int)sizeof(s_urc_accum) - 16) {
            ESP_LOGW("urc_poll", "buffer full without newline, dropping %d bytes", s_urc_accum_len);
            s_urc_accum_len = 0;
        }
        return;
    }

    /* Guard against I2C fragmentation splitting a +BROADCAST URC mid-line.
     * A valid broadcast payload URC has 6 commas (7 fields). If we see one
     * with fewer commas, the rest will arrive in a later poll — wait for it.
     *
     * Exception: "+BROADCAST:CANCEL" is a legitimate 0-comma control URC and
     * must never be held back (otherwise cancel is delayed indefinitely). */
    {
        char *brd = strstr(s_urc_accum, "+BROADCAST:");
        if (brd && strstr(brd, "+BROADCAST:CANCEL") == NULL) {
            char *brd_nl = strchr(brd, '\n');
            if (brd_nl && brd_nl <= last_lf) {
                int commas = 0;
                for (char *q = brd; q < brd_nl; q++) if (*q == ',') commas++;
                if (commas < 6) {
                    /* Incomplete: keep buffer for next poll unless it's full */
                    if (s_urc_accum_len < (int)sizeof(s_urc_accum) - 16) {
                        return;
                    }
                    ESP_LOGW("urc_poll", "BROADCAST incomplete but buffer full, forcing parse");
                }
            }
        }
    }

    /* Temporarily terminate after the last \n to parse only complete lines */
    int processed = (int)(last_lf - s_urc_accum) + 1;
    char save = s_urc_accum[processed];
    s_urc_accum[processed] = '\0';

    if (strchr(s_urc_accum, '+')) {
        ESP_LOGI("urc_poll", "RX [%d]: %s", processed, s_urc_accum);
        parse_response(s_urc_accum);
    }

    s_urc_accum[processed] = save;

    /* Shift any remaining partial bytes to the start of the buffer */
    int remaining = s_urc_accum_len - processed;
    if (remaining > 0) {
        memmove(s_urc_accum, s_urc_accum + processed, remaining);
    }
    s_urc_accum_len = remaining;
    s_urc_accum[s_urc_accum_len] = '\0';
}

/* =====================================================
 *  AT Command Helpers
 * ===================================================== */

/* send_cmd removed - not needed for current flow */
#if 0
static esp_err_t send_cmd(const char *cmd, uint32_t timeout_ms)
{
    char resp[256];
    esp_err_t ret = at_i2c_send_cmd(cmd, resp, sizeof(resp), timeout_ms);
    if (ret == ESP_OK) {
        parse_response(resp);
    }
    return ret;
}
#endif

static esp_err_t send_cmd_check_ok(const char *cmd, uint32_t timeout_ms)
{
    char resp[256];
    esp_err_t ret = at_i2c_send_cmd(cmd, resp, sizeof(resp), timeout_ms);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "CMD failed [%s]: %s", cmd, esp_err_to_name(ret));
        return ret;
    }
    if (strstr(resp, "OK")) {
        return ESP_OK;
    }
    ESP_LOGW(TAG, "CMD no OK [%s]: %s", cmd, resp);
    return ESP_FAIL;
}

/* =====================================================
 *  Initialization Sequence
 * ===================================================== */

static esp_err_t wait_for_at_ready(int max_seconds)
{
    for (int i = 0; i < max_seconds; i++) {
        if (send_cmd_check_ok("AT", 1000) == ESP_OK) {
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    return ESP_FAIL;
}

static esp_err_t init_at_module(void)
{
    ESP_LOGI(TAG, "Waiting for AT module...");
    s_state = VILLAGE_STATE_INIT;

    /* Wait for S3 boot - just read I2C silently until we get 'ready' or valid response */
    for (int i = 0; i < 60; i++) {
        /* Try reading from I2C (catches 'ready' or any response) */
        uint8_t rx_buf[128];
        int len = 0;
        if (at_i2c_read_raw(rx_buf, sizeof(rx_buf), &len, 100) == ESP_OK && len >= 4) {
            rx_buf[len] = '\0';
            if (strstr((char *)rx_buf, "ready") || strstr((char *)rx_buf, "OK")) {
                ESP_LOGI(TAG, "S3 responded (%d sec)", i / 2);
                break;
            }
        }

        /* Every 5 seconds, try a quiet AT ping */
        if (i > 0 && (i % 10) == 0) {
            char resp[64];
            if (at_i2c_send_cmd("AT", resp, sizeof(resp), 500) == ESP_OK) {
                ESP_LOGI(TAG, "AT ping OK (%d sec)", i / 2);
                break;
            }
        }

        vTaskDelay(pdMS_TO_TICKS(500));
    }

    /* Final verify */
    if (wait_for_at_ready(3) != ESP_OK) {
        ESP_LOGE(TAG, "AT module not responding");
        s_state = VILLAGE_STATE_ERROR;
        return ESP_FAIL;
    }

    s_state = VILLAGE_STATE_AT_READY;
    ESP_LOGI(TAG, "AT module ready");

    /* Disable echo */
    send_cmd_check_ok("ATE0", 1000);
    vTaskDelay(pdMS_TO_TICKS(200));

    return ESP_OK;
}

static esp_err_t init_wifi(void)
{
    if (strlen(s_cfg.wifi_ssid) == 0) {
        ESP_LOGW(TAG, "No WiFi SSID configured");
        return ESP_FAIL;
    }

    /* Check if already connected.
     * CWSTATE:2 = associated to AP but no IP yet — NOT ready for TCP/MQTT.
     * Only CWSTATE:3 (got IP) counts as fully connected. */
    char resp[256];
    if (at_i2c_send_cmd("AT+CWSTATE?", resp, sizeof(resp), 2000) == ESP_OK) {
        if (strstr(resp, "+CWSTATE:3,") || strstr(resp, "WIFI GOT IP")) {
            s_state = VILLAGE_STATE_WIFI_CONNECTED;
            ESP_LOGI(TAG, "WiFi already connected");
            return ESP_OK;
        }
    }

    ESP_LOGI(TAG, "Connecting WiFi: %s", s_cfg.wifi_ssid);
    s_state = VILLAGE_STATE_WIFI_CONNECTING;

    /* Set station mode - wait for S3 to process */
    send_cmd_check_ok("AT+CWMODE=1", 2000);
    vTaskDelay(pdMS_TO_TICKS(1000));

    /* Ensure S3 is ready before sending long command */
    wait_for_at_ready(5);
    vTaskDelay(pdMS_TO_TICKS(500));

    /* Send CWJAP - fire and forget (S3 blocks during WiFi connect) */
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "AT+CWJAP=\"%s\",\"%s\"", s_cfg.wifi_ssid, s_cfg.wifi_pass);
    at_i2c_send_cmd(cmd, NULL, 0, 2000);

    /* Poll slave TX buffer for WiFi result */
    ESP_LOGI(TAG, "Waiting for WiFi connection...");
    for (int i = 0; i < 20; i++) {
        vTaskDelay(pdMS_TO_TICKS(2000));

        uint8_t rx_buf[128];
        int len = 0;
        if (at_i2c_read_raw(rx_buf, sizeof(rx_buf), &len, 200) == ESP_OK && len > 0) {
            rx_buf[len] = '\0';
            ESP_LOGI(TAG, "WiFi poll: %s", (char *)rx_buf);

            if (strstr((char *)rx_buf, "WIFI GOT IP")) {
                s_state = VILLAGE_STATE_WIFI_CONNECTED;
                ESP_LOGI(TAG, "WiFi connected!");
                /* Drain any remaining data */
                vTaskDelay(pdMS_TO_TICKS(1000));
                at_i2c_read_raw(rx_buf, sizeof(rx_buf), &len, 200);
                return ESP_OK;
            }
            if (strstr((char *)rx_buf, "FAIL") || strstr((char *)rx_buf, "DISCONNECT")) {
                ESP_LOGW(TAG, "WiFi connection failed");
                return ESP_FAIL;
            }
        }
    }

    ESP_LOGW(TAG, "WiFi connection timeout");
    return ESP_ERR_TIMEOUT;
}

static esp_err_t init_mqtt(void)
{
    if (strlen(s_cfg.broker) == 0) {
        ESP_LOGW(TAG, "No MQTT broker configured");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Connecting MQTT: %s:%d", s_cfg.broker, s_cfg.broker_port);
    s_state = VILLAGE_STATE_MQTT_CONNECTING;

    /* Wait until S3 is responsive (may be busy with second CWJAP) */
    ESP_LOGI(TAG, "Waiting for AT module to be ready...");
    for (int i = 0; i < 30; i++) {
        if (send_cmd_check_ok("AT", 1000) == ESP_OK) {
            ESP_LOGI(TAG, "AT module ready");
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }

    /* Send config commands */
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "AT+IOTCFG=\"BROKER\",\"%s:%d\"", s_cfg.broker, s_cfg.broker_port);
    send_cmd_check_ok(cmd, 2000);

    snprintf(cmd, sizeof(cmd), "AT+IOTCFG=\"DEVICE_ID\",\"%s\"", s_cfg.device_id);
    send_cmd_check_ok(cmd, 2000);

    if (strlen(s_cfg.server_url) > 0) {
        snprintf(cmd, sizeof(cmd), "AT+IOTCFG=\"SERVER_URL\",\"%s\"", s_cfg.server_url);
        send_cmd_check_ok(cmd, 2000);
    }

    /* Send IOTCONN - fire and forget */
    at_i2c_send_cmd("AT+IOTCONN=1", NULL, 0, 2000);

    /* Start reading immediately - keep draining S3 TX buffer
     * so it doesn't overflow while MQTT connects */
    ESP_LOGI(TAG, "Waiting for MQTT (reading while connecting)...");
    uint8_t rx_buf[128];
    int len = 0;
    bool mqtt_confirmed = false;
    for (int i = 0; i < 50; i++) {  /* 50 * 200ms = 10s max */
        if (at_i2c_read_raw(rx_buf, sizeof(rx_buf), &len, 100) == ESP_OK && len >= 4) {
            rx_buf[len] = '\0';
            char *data = (char *)rx_buf;
            if (strchr(data, '+') || strstr(data, "OK") || strstr(data, "ERROR")) {
                ESP_LOGI(TAG, "MQTT init RX: %s", data);
                parse_response(data);
                /* If we got IOTDATA/IOTCONN, MQTT is connected */
                if (strstr(data, "+IOTDATA:") || strstr(data, "+IOTCONN:")) {
                    mqtt_confirmed = true;
                    break;
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }

    s_state = VILLAGE_STATE_MQTT_CONNECTED;
    ESP_LOGI(TAG, "MQTT init done, entering URC poll loop");

    village_event_t evt = { .type = VILLAGE_EVT_CONNECTED };
    dispatch_event(&evt);
    return ESP_OK;
}

/* =====================================================
 *  Main Task
 * ===================================================== */

static void village_task(void *pv)
{
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "  Village Broadcast Client (ESP32-P4)");
    ESP_LOGI(TAG, "========================================");

    /* Step 1: Initialize AT module */
    if (init_at_module() != ESP_OK) {
        ESP_LOGE(TAG, "Cannot start without AT module");
        goto exit;
    }

    /* Step 2: Connect WiFi */
    for (int retry = 0; retry < 3 && s_running; retry++) {
        if (init_wifi() == ESP_OK) break;
        vTaskDelay(pdMS_TO_TICKS(5000));
    }

    if (s_state != VILLAGE_STATE_WIFI_CONNECTED) {
        ESP_LOGE(TAG, "WiFi not connected, will keep retrying...");
    }

    /* Step 2b: Request SNTP time sync from S3. S3 starts its own NTP client,
     * waits up to 15s for a valid clock, and pushes a +CCLK URC. The URC
     * arrives INSIDE the synchronous AT+TIMESYNC response (before OK), so we
     * parse it out of the response buffer here instead of leaving it for the
     * background poll_urc loop — which wouldn't see it. */
    if (s_state == VILLAGE_STATE_WIFI_CONNECTED) {
        ESP_LOGI(TAG, "Requesting SNTP time sync from S3...");
        char tresp[256];
        if (at_i2c_send_cmd("AT+TIMESYNC", tresp, sizeof(tresp), 20000) == ESP_OK) {
            ESP_LOGI(TAG, "TIMESYNC resp: %s", tresp);
            /* Pull +CCLK:"..." out and dispatch it as a TIME_SYNC event */
            char *cclk = strstr(tresp, "+CCLK:");
            if (cclk) {
                village_event_t evt = {0};
                evt.type = VILLAGE_EVT_TIME_SYNC;
                extract_quoted(cclk + 6, evt.time_sync.datetime,
                               sizeof(evt.time_sync.datetime));
                if (evt.time_sync.datetime[0]) {
                    ESP_LOGI(TAG, "Time sync (from TIMESYNC resp): %s",
                             evt.time_sync.datetime);
                    dispatch_event(&evt);
                }
            }
        } else {
            ESP_LOGW(TAG, "TIMESYNC failed — will retry hourly");
        }
    }

    /* Step 3: Connect MQTT */
    if (s_state == VILLAGE_STATE_WIFI_CONNECTED) {
        for (int retry = 0; retry < 3 && s_running; retry++) {
            if (init_mqtt() == ESP_OK) break;
            vTaskDelay(pdMS_TO_TICKS(5000));
        }
    }

    /* Step 4: Main loop - poll for URCs */
    ESP_LOGI(TAG, "Entering URC poll loop");

    while (s_running) {
        poll_urc();
        vTaskDelay(pdMS_TO_TICKS(200));
    }

exit:
    s_task_handle = NULL;
    vTaskDelete(NULL);
}

/* =====================================================
 *  Public API
 * ===================================================== */

esp_err_t village_client_init(const village_config_t *cfg)
{
    if (!cfg) return ESP_ERR_INVALID_ARG;
    memcpy(&s_cfg, cfg, sizeof(village_config_t));

    ESP_LOGI(TAG, "Config: SSID=%s, Broker=%s:%d, ID=%s",
             s_cfg.wifi_ssid, s_cfg.broker, s_cfg.broker_port, s_cfg.device_id);
    return ESP_OK;
}

esp_err_t village_client_start(void)
{
    if (s_running) return ESP_OK;

    /* I2C master must be initialized first */
    esp_err_t ret = at_i2c_master_init();
    if (ret != ESP_OK) return ret;

    s_running = true;
    xTaskCreate(village_task, "village", 8192, NULL, 5, &s_task_handle);

    return ESP_OK;
}

esp_err_t village_client_stop(void)
{
    s_running = false;
    return ESP_OK;
}

void village_client_set_event_cb(village_event_cb_t cb, void *user_data)
{
    s_event_cb = cb;
    s_event_user_data = user_data;
}

village_state_t village_client_get_state(void)
{
    return s_state;
}

esp_err_t village_client_send_cmd(const char *cmd, char *resp, size_t resp_size, uint32_t timeout_ms)
{
    return at_i2c_send_cmd(cmd, resp, resp_size, timeout_ms);
}

void village_client_pause_urc(bool pause)
{
    s_urc_paused = pause;
    ESP_LOGI(TAG, "URC polling %s", pause ? "PAUSED" : "RESUMED");
}
