/**
 * @file village_client.h
 * @brief Village Broadcast Client for ESP32-P4
 *
 * Communicates with ESP32-S3 AT command module (I2C slave 0x28)
 * to receive village broadcast events and control the system.
 *
 * Events received via URC (Unsolicited Result Code):
 *   +EMERGENCY:"text"          - Emergency broadcast text
 *   +NOTICE:"text"             - Notice broadcast text
 *   +AUDIOPLAY:type,file       - Audio playback request
 *   +AUDIOSTOP:type            - Audio stop request
 *   +CMTI:"store",idx          - New message indicator
 *   +WEATHER:"data"            - Weather update
 *   +CCLK:"datetime"           - Time sync
 *   +DEPLOY:id,"name",size,st  - Audio deploy status
 */
#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Event types */
typedef enum {
    VILLAGE_EVT_NONE = 0,
    VILLAGE_EVT_BROADCAST,      /* +BROADCAST: unified broadcast (text/audio/both) */
    VILLAGE_EVT_BROADCAST_CANCEL, /* +BROADCAST:CANCEL */
    VILLAGE_EVT_FACTORY_RESET,  /* +FACTORYRESET: wipe runtime cache, keep deploy */
    VILLAGE_EVT_AUDIO_READY,    /* +AUDIOREADY: audio file ready on S3 */
    VILLAGE_EVT_SMS,            /* +CMTI: SMS received */
    VILLAGE_EVT_WEATHER,        /* +WEATHER: weather update */
    VILLAGE_EVT_TIME_SYNC,      /* +CCLK: time synchronized */
    VILLAGE_EVT_CONNECTED,      /* MQTT connected */
    VILLAGE_EVT_DISCONNECTED,   /* MQTT disconnected */
} village_evt_type_t;

/* Event data */
typedef struct {
    village_evt_type_t type;
    union {
        struct {
            int id;                 /* broadcast_log.id from server */
            char priority[16];      /* "EMERGENCY", "NOTICE", "GENERAL" */
            char text[256];         /* display text (empty = audio only) */
            char audio_file[32];    /* "00004.wav" (empty = text only) */
            unsigned long audio_size;
            int repeat;             /* 0=once, 1=repeat */
            int content_id;         /* server content table id (0 if none) */
        } broadcast;
        struct {
            int broadcast_id;
            char filename[32];
        } audio_ready;
        struct {
            char store[8];          /* "EM", "NT", "SM" */
            int index;
        } sms;
        struct {
            char data[128];
        } weather;
        struct {
            char datetime[32];
        } time_sync;
    };
} village_event_t;

/* Event callback */
typedef void (*village_event_cb_t)(const village_event_t *event, void *user_data);

/* Connection state */
typedef enum {
    VILLAGE_STATE_INIT = 0,
    VILLAGE_STATE_AT_READY,
    VILLAGE_STATE_WIFI_CONNECTING,
    VILLAGE_STATE_WIFI_CONNECTED,
    VILLAGE_STATE_MQTT_CONNECTING,
    VILLAGE_STATE_MQTT_CONNECTED,
    VILLAGE_STATE_ERROR,
} village_state_t;

/* Configuration */
typedef struct {
    char wifi_ssid[64];
    char wifi_pass[64];
    char broker[128];
    int  broker_port;
    char device_id[32];
    char server_url[128];
} village_config_t;

/**
 * @brief Initialize village broadcast client
 * @param cfg Configuration (WiFi, MQTT, device info)
 * @return ESP_OK on success
 */
esp_err_t village_client_init(const village_config_t *cfg);

/**
 * @brief Start village broadcast client (launches background task)
 */
esp_err_t village_client_start(void);

/**
 * @brief Stop village broadcast client
 */
esp_err_t village_client_stop(void);

/**
 * @brief Register event callback
 */
void village_client_set_event_cb(village_event_cb_t cb, void *user_data);

/**
 * @brief Get current connection state
 */
village_state_t village_client_get_state(void);

/**
 * @brief Send AT command to slave module
 */
esp_err_t village_client_send_cmd(const char *cmd, char *resp, size_t resp_size, uint32_t timeout_ms);

/**
 * @brief Pause/resume URC polling (use during audio download)
 */
void village_client_pause_urc(bool pause);

#ifdef __cplusplus
}
#endif
