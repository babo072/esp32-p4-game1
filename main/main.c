#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "esp_memory_utils.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "bsp_board_extra.h"
#include "lvgl.h"
#include "lv_demos.h"
#include "menu.h"

static const char *TAG = "MAIN";

static esp_err_t test_gt911_communication(void)
{
    ESP_LOGI(TAG, "Testing GT911 communication...");
    
    // Initialize I2C
    esp_err_t ret = bsp_i2c_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "I2C initialization failed: %s", esp_err_to_name(ret));
        return ret;
    }
    
    // GT911 Reset sequence
    gpio_config_t io_conf = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << BSP_LCD_TOUCH_RST) | (1ULL << BSP_LCD_TOUCH_INT),
        .pull_down_en = 0,
        .pull_up_en = 0,
    };
    gpio_config(&io_conf);
    
    // Reset sequence to ensure GT911 uses address 0x5D
    gpio_set_level(BSP_LCD_TOUCH_RST, 0);
    gpio_set_level(BSP_LCD_TOUCH_INT, 0);  // INT low = address 0x5D
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(BSP_LCD_TOUCH_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(100));
    
    // Configure INT as input after reset
    io_conf.pin_bit_mask = (1ULL << BSP_LCD_TOUCH_INT);
    io_conf.mode = GPIO_MODE_INPUT;
    gpio_config(&io_conf);
    
    // Test I2C communication
    i2c_master_bus_handle_t i2c_handle = bsp_i2c_get_handle();
    if (i2c_handle == NULL) {
        ESP_LOGE(TAG, "Failed to get I2C handle");
        return ESP_FAIL;
    }
    
    // Create device handle for GT911
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x5D,
        .scl_speed_hz = 400000,
    };
    i2c_master_dev_handle_t dev_handle;
    ret = i2c_master_bus_add_device(i2c_handle, &dev_cfg, &dev_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add GT911 device: %s", esp_err_to_name(ret));
        return ret;
    }
    
    // Try to read product ID (register 0x8140)
    uint8_t reg_addr[2] = {0x81, 0x40};
    uint8_t product_id[4];
    ret = i2c_master_transmit_receive(dev_handle, reg_addr, 2, product_id, 4, 1000);
    
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "✅ GT911 communication successful!");
        ESP_LOGI(TAG, "Product ID: %c%c%c%c", product_id[0], product_id[1], product_id[2], product_id[3]);
        i2c_master_bus_rm_device(dev_handle);
        return ESP_OK;
    } else {
        ESP_LOGE(TAG, "❌ GT911 communication failed: %s", esp_err_to_name(ret));
        i2c_master_bus_rm_device(dev_handle);
        return ret;
    }
}

static void gt911_poll_task(void *arg)
{
    ESP_LOGI(TAG, "GT911 poll task started");

    i2c_master_bus_handle_t i2c_handle = bsp_i2c_get_handle();
    if (i2c_handle == NULL) {
        ESP_LOGE(TAG, "Failed to get I2C handle for poll task");
        vTaskDelete(NULL);
        return;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x5D,
        .scl_speed_hz = 400000,
    };
    i2c_master_dev_handle_t dev_handle;
    if (i2c_master_bus_add_device(i2c_handle, &dev_cfg, &dev_handle) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add GT911 device for poll task");
        vTaskDelete(NULL);
        return;
    }

    uint8_t reg_addr[2] = {0x81, 0x4E}; // GT911 touch status register (2-byte address)
    while (1) {
        uint8_t status = 0;
        esp_err_t ret = i2c_master_transmit_receive(dev_handle, reg_addr, 2, &status, 1, 1000);
        if (ret == ESP_OK) {
            uint8_t touch_points = status & 0x0F;
            ESP_LOGI(TAG, "GT911 touch points: %d (raw: 0x%02x)", touch_points, status);
        } else {
            ESP_LOGW(TAG, "GT911 poll read failed: %s", esp_err_to_name(ret));
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }

    i2c_master_bus_rm_device(dev_handle);
    vTaskDelete(NULL);
}
 
void app_main(void)
{
    ESP_LOGI(TAG, "Starting ESP32-P4 LVGL Demo");
    
    /* Run GT911 communication test once and start poll task if successful */
    if (test_gt911_communication() == ESP_OK) {
        ESP_LOGI(TAG, "GT911 test passed, starting GT911 poll task...");
        xTaskCreate(gt911_poll_task, "gt911_poll", 4096, NULL, 5, NULL);
    } else {
        ESP_LOGW(TAG, "GT911 test failed — poll task not started");
    }

    bsp_display_cfg_t cfg = {
        .lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
        .buffer_size = BSP_LCD_DRAW_BUFF_SIZE,
        .double_buffer = BSP_LCD_DRAW_BUFF_DOUBLE,
        .flags = {
            .buff_dma = true,
            .buff_spiram = false,
            .sw_rotate = false,
        }
    };
    bsp_display_start_with_config(&cfg);
    bsp_display_backlight_on();

    bsp_display_lock(0);

//    lv_demo_music();
//    lv_demo_benchmark();
//     lv_demo_widgets();

    /* Start main menu to select game */
    menu_start();

    bsp_display_unlock();
}
