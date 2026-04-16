/**
 * @file at_i2c_master.h
 * @brief I2C Master AT Command Client for ESP32-P4
 *
 * Communicates with AT command slave module (ESP32-S3) via shared I2C bus.
 * Slave address: 0x28 on BSP I2C bus (GPIO7 SDA, GPIO8 SCL)
 */
#pragma once

#include "esp_err.h"
#include "driver/i2c_master.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AT_SLAVE_ADDR           0x28
#define AT_SLAVE_SCL_HZ         400000
#define AT_CMD_BUF_SIZE         256
#define AT_RESP_BUF_SIZE        1024
#define AT_RESP_TIMEOUT_MS      2000
#define AT_RESP_POLL_MS         20

/**
 * @brief Initialize AT I2C master client
 * @note Must be called after bsp_i2c_init()
 */
esp_err_t at_i2c_master_init(void);

/**
 * @brief Deinitialize AT I2C master client
 */
esp_err_t at_i2c_master_deinit(void);

/**
 * @brief Send AT command and receive response
 *
 * @param cmd       AT command string (e.g., "AT", "AT+VERSION")
 * @param resp      Response buffer (caller allocated)
 * @param resp_size Size of response buffer
 * @param timeout_ms Timeout in milliseconds for response
 * @return ESP_OK on success
 */
esp_err_t at_i2c_send_cmd(const char *cmd, char *resp, size_t resp_size, uint32_t timeout_ms);

/**
 * @brief Send bare "AT" and check for "OK" response
 * @return ESP_OK if slave responds with OK
 */
esp_err_t at_i2c_ping(void);

/**
 * @brief Read raw data from slave (for URC polling)
 * @return ESP_OK if data received
 */
esp_err_t at_i2c_read_raw(uint8_t *buf, size_t buf_size, int *out_len, uint32_t timeout_ms);

/**
 * @brief Read raw binary data from slave (no ASCII filter)
 * @return ESP_OK if data received
 */
esp_err_t at_i2c_read_binary(uint8_t *buf, size_t buf_size, uint32_t timeout_ms);

/**
 * @brief Get I2C device handle (for fast direct access)
 */
i2c_master_dev_handle_t at_i2c_get_dev_handle(void);

#ifdef __cplusplus
}
#endif
