# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

This is an ESP32-P4 LVGL Demo v8 project showcasing LVGL (Light and Versatile Graphics Library) capabilities on the ESP32-P4 Function Evaluation Board. The project demonstrates graphics performance with built-in LVGL demos including widgets, benchmark, stress test, and music player with audio capabilities.

## Development Commands

### Build and Flash
```bash
# Configure the project (if needed)
idf.py menuconfig

# Build the project
idf.py build

# Flash and monitor (replace PORT with actual serial port)
idf.py -p PORT flash monitor

# Exit monitor
# Press Ctrl-]
```

### Component Management
```bash
# Update component dependencies
idf.py update-dependencies

# Set target (if switching targets)
idf.py set-target esp32p4
```

### Configuration
```bash
# Access Board Support Package configuration
# menuconfig > Component config > Board Support Package
```

## Architecture Overview

### Hardware Platform
- **Target**: ESP32-P4 microcontroller with 360MHz CPU
- **Board**: ESP32-P4 Function Evaluation Board
- **Display**: 7-inch 1024x600 LCD via MIPI-DSI (EK79007 controller)
- **Touch**: GT911 touch controller
- **Memory**: 16MB Flash, 32MB PSRAM (200MHz)
- **Audio**: MP3 playback support via Helix decoder

### Component Architecture

The project uses ESP-IDF's component system with managed dependencies:

1. **Main Application** (`main/main.c`): Minimal entry point that initializes display and launches LVGL demo
2. **Board Support Package**: `espressif/esp32_p4_function_ev_board` provides hardware abstraction
3. **Graphics Stack**: LVGL v8.4 with ESP-IDF port for optimized rendering
4. **Display Drivers**: Multiple LCD controller support (EK79007, ILI9881C, JD9165)
5. **Audio Stack**: MP3 decoding and playback capabilities

### Key Configuration Files

- `sdkconfig.defaults`: Hardware and performance optimization settings
- `partitions.csv`: Flash memory layout (NVS, factory app, storage)
- `dependencies.lock`: Locked component versions managed by IDF Component Manager
- `main/idf_component.yml`: Main component dependencies

### LVGL Integration

The project is optimized for high-performance graphics:
- Custom memory management using PSRAM
- 15ms refresh period for smooth animation
- Performance monitoring enabled
- Fast memory attributes using IRAM
- Multiple font sizes pre-loaded (8-44px Montserrat)

### Available Demos

Switch between demos by modifying `main/main.c`:
```c
lv_demo_music();     // Music player demo (default)
lv_demo_benchmark(); // Performance benchmark
lv_demo_widgets();   // Widget showcase
```

## Hardware Setup Requirements

### JC1060P470 Board Configuration
This project has been modified for the JC1060P470 board. The following custom pin assignments are used:

- **Power Amplifier**: GPIO20 (BSP_POWER_AMP_IO)
- **LCD Backlight**: GPIO23 (BSP_LCD_BACKLIGHT) 
- **LCD Reset**: GPIO27 (BSP_LCD_RST)
- **Touch Reset**: GPIO22 (BSP_LCD_TOUCH_RST)
- **Touch Interrupt**: GPIO21 (BSP_LCD_TOUCH_INT)

### Physical Connections
1. Connect screen adapter board pins to ESP32-P4-Function-EV-Board:
   - 5V → 5V
   - GND → GND  
   - PWM → GPIO23 (backlight control)
   - LCD_RST → GPIO27
2. Connect LCD FPC cable to MIPI_DSI interface
3. Connect USB-C cable to USB-UART port
4. Power on the board

## Performance Optimization

The project includes several performance optimizations:
- Compiler optimization for performance (`CONFIG_COMPILER_OPTIMIZATION_PERF`)
- PSRAM XIP (Execute in Place) for code execution from external memory
- L2 cache configuration (256KB, 128B line)
- FreeRTOS 1000Hz tick rate for responsive UI
- LVGL-specific optimizations (circle cache, gradient cache, image cache)

## Board-Specific Modifications

### JC1060P470 Display Configuration
This project includes modifications for the JC1060P470 board with JD9165 display controller:

#### Display Timing
- **DPI Clock**: 58MHz (reduced from default to prevent white stripes)
- **Lane Bit Rate**: 550 Mbps
- **Pixel Format**: RGB565 (optimized for performance)
- **Resolution**: 1024x600

#### Touch Screen Scaling
Touch coordinates are scaled from 800x480 to 1024x600:
```c
// Applied in esp_lcd_touch_gt911.c
temp_x = (*x_coordinate) * 1024 * 10 / 800 / 10;
temp_y = (*y_coordinate) * 600 * 10 / 480 / 10;
```

#### Display Orientation
- Mirror X and Y settings are consistent across all panel configurations
- No coordinate swapping (swap_xy = false)

### Component Dependencies
The project uses a custom JD9165 component:
```bash
idf.py add-dependency "waveshare/esp_lcd_jd9165^0.1.0"
```

### I2C Driver Configuration  
Uses new I2C master driver with proper pull-up configuration:
```c
// In esp32_p4_function_ev_board.c - New I2C master driver
i2c_master_bus_config_t i2c_bus_conf = {
    .clk_source = I2C_CLK_SRC_DEFAULT,
    .sda_io_num = BSP_I2C_SDA,        // GPIO 7
    .scl_io_num = BSP_I2C_SCL,        // GPIO 8
    .i2c_port = BSP_I2C_NUM,          // I2C port 0
    .flags.enable_internal_pullup = true,
};
```

### I2C Bus Configuration
Changed to I2C port 0 to match successful test results:
```c
// In esp32_p4_function_ev_board.h
#define BSP_I2C_NUM     0  // I2C port 0 (was I2C_NUM_1)
```

### GT911 Touch Controller Configuration
Based on test results, GT911 responds at address 0x14 with INT pin HIGH during reset:
```c
// In esp_lcd_touch_gt911.h
#define ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS          (0x14)  // Primary address for JC1060P470
#define ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP   (0x5D)  // Backup address

// In esp32_p4_function_ev_board.c - Reset sequence
.levels = {
    .reset = 0,        // Active LOW reset
    .interrupt = 1,    // HIGH level during reset → selects 0x14 address
},
```

**Reset Sequence**: INT pin is set HIGH during reset to select 0x14 address, matching actual hardware behavior.

## Development Notes

- Uses ESP-IDF v5.3+ (tested with v5.4)
- Component dependencies are automatically managed via ESP-IDF Component Manager
- The project targets experimental ESP32-P4 features
- LVGL configuration emphasizes performance over memory usage
- Audio functionality requires proper audio component initialization
- Board-specific modifications have been applied for JC1060P470 compatibility
- Display timing is optimized to prevent visual artifacts (white stripes)