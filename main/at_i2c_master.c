/**
 * @file at_i2c_master.c
 * @brief I2C Master AT Command Client for ESP32-P4
 *
 * Sends AT commands to slave module (0x28) via BSP I2C bus and reads responses.
 *
 * Protocol (matches at_transport_i2c.c on slave side):
 *   - Master Write: "AT+CMD\r\n" bytes
 *   - Master Read:  Response bytes (e.g., "\r\nOK\r\n")
 *   - Slave buffers response via i2c_slave_transmit() after processing
 */
#include <string.h>
#include <stdio.h>
#include "at_i2c_master.h"
#include "bsp/esp-bsp.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "at_i2c";

static i2c_master_dev_handle_t s_dev_handle = NULL;
static bool s_initialized = false;

esp_err_t at_i2c_master_init(void)
{
    if (s_initialized) return ESP_OK;

    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    if (bus == NULL) {
        ESP_LOGE(TAG, "I2C bus not initialized, call bsp_i2c_init() first");
        return ESP_ERR_INVALID_STATE;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = AT_SLAVE_ADDR,
        .scl_speed_hz = AT_SLAVE_SCL_HZ,
    };

    esp_err_t ret = i2c_master_bus_add_device(bus, &dev_cfg, &s_dev_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add AT slave device (0x%02X): %s",
                 AT_SLAVE_ADDR, esp_err_to_name(ret));
        return ret;
    }

    s_initialized = true;
    ESP_LOGI(TAG, "AT I2C master initialized (slave addr: 0x%02X)", AT_SLAVE_ADDR);
    return ESP_OK;
}

esp_err_t at_i2c_master_deinit(void)
{
    if (!s_initialized) return ESP_OK;

    if (s_dev_handle) {
        i2c_master_bus_rm_device(s_dev_handle);
        s_dev_handle = NULL;
    }
    s_initialized = false;

    ESP_LOGI(TAG, "AT I2C master deinitialized");
    return ESP_OK;
}

esp_err_t at_i2c_send_cmd(const char *cmd, char *resp, size_t resp_size, uint32_t timeout_ms)
{
    if (!s_initialized) return ESP_ERR_INVALID_STATE;
    if (!cmd) return ESP_ERR_INVALID_ARG;

    /* Build command with \r\n terminator */
    char tx_buf[AT_CMD_BUF_SIZE];
    int cmd_len = snprintf(tx_buf, sizeof(tx_buf), "%s\r\n", cmd);
    if (cmd_len <= 0 || cmd_len >= (int)sizeof(tx_buf)) {
        ESP_LOGE(TAG, "Command too long: %s", cmd);
        return ESP_ERR_INVALID_SIZE;
    }

    /* Drain any stale data in slave TX buffer before sending */
    uint8_t drain[64];
    i2c_master_receive(s_dev_handle, drain, sizeof(drain), pdMS_TO_TICKS(50));

    /* Send command to slave */
    esp_err_t ret = i2c_master_transmit(s_dev_handle, (const uint8_t *)tx_buf, cmd_len,
                                         pdMS_TO_TICKS(1000));
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "TX failed [%s]: %s (slave not connected?)", cmd, esp_err_to_name(ret));
        return ret;
    }

    /* If no response buffer, just send */
    if (!resp || resp_size == 0) return ESP_OK;

    /* Wait for slave to process command - longer for slow commands */
    int poll_interval = (timeout_ms > 5000) ? 2000 : 200;
    vTaskDelay(pdMS_TO_TICKS(poll_interval));

    /* Read response */
    memset(resp, 0, resp_size);
    uint8_t rx_buf[128];
    uint32_t elapsed = poll_interval;
    int nack_count = 0;

    while (elapsed < timeout_ms) {
        memset(rx_buf, 0, sizeof(rx_buf));
        ret = i2c_master_receive(s_dev_handle, rx_buf, sizeof(rx_buf),
                                  pdMS_TO_TICKS(100));
        if (ret != ESP_OK) {
            nack_count++;
            vTaskDelay(pdMS_TO_TICKS(poll_interval));
            elapsed += poll_interval;
            continue;
        }

        /* Extract only the last complete response: find last \r\nOK\r\n or \r\nERROR\r\n */
        int data_len = 0;
        for (int i = 0; i < (int)sizeof(rx_buf); i++) {
            uint8_t c = rx_buf[i];
            if (c == '\r' || c == '\n' || (c >= 0x20 && c <= 0x7E)) {
                data_len++;
            } else {
                break;
            }
        }

        if (data_len > 0) {
            /* Copy all valid data to response buffer */
            int copy = data_len;
            if (copy >= (int)resp_size - 1) copy = resp_size - 1;
            memcpy(resp, rx_buf, copy);
            resp[copy] = '\0';

            /* Done if response contains OK or ERROR */
            if (strstr(resp, "OK") || strstr(resp, "ERROR") || strstr(resp, "ERR CODE:")) {
                return ESP_OK;
            }
        }

        vTaskDelay(pdMS_TO_TICKS(AT_RESP_POLL_MS));
        elapsed += AT_RESP_POLL_MS;
    }

    ESP_LOGW(TAG, "Timeout for: %s", cmd);
    return ESP_ERR_TIMEOUT;
}

esp_err_t at_i2c_ping(void)
{
    char resp[64];
    esp_err_t ret = at_i2c_send_cmd("AT", resp, sizeof(resp), 1000);
    if (ret != ESP_OK) return ret;

    if (strstr(resp, "OK")) {
        ESP_LOGI(TAG, "Slave ping OK");
        return ESP_OK;
    }

    ESP_LOGW(TAG, "Unexpected ping response: %s", resp);
    return ESP_FAIL;
}

esp_err_t at_i2c_read_raw(uint8_t *buf, size_t buf_size, int *out_len, uint32_t timeout_ms)
{
    if (!s_initialized || !buf) return ESP_ERR_INVALID_STATE;

    memset(buf, 0, buf_size);
    esp_err_t ret = i2c_master_receive(s_dev_handle, buf, buf_size, pdMS_TO_TICKS(timeout_ms));
    if (ret != ESP_OK) return ret;

    /* The legacy I2C slave pads remaining bytes with 0xFF (I2C idle line) when
     * the master reads more than the slave has buffered. Our memset also
     * pre-filled with 0x00, so trailing 0x00/0xFF are padding — trim them.
     * Everything else (including Korean UTF-8 bytes > 0x7F) is real data. */
    int len = (int)buf_size;
    while (len > 0 && (buf[len - 1] == 0xFF || buf[len - 1] == 0x00)) {
        len--;
    }

    if (out_len) *out_len = len;
    return (len > 0) ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t at_i2c_read_binary(uint8_t *buf, size_t buf_size, uint32_t timeout_ms)
{
    if (!s_initialized || !buf) return ESP_ERR_INVALID_STATE;
    return i2c_master_receive(s_dev_handle, buf, buf_size, pdMS_TO_TICKS(timeout_ms));
}

i2c_master_dev_handle_t at_i2c_get_dev_handle(void)
{
    return s_dev_handle;
}
