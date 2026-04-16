# The following lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.5)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

set(EXTRA_COMPONENT_DIRS
    ../common_components
    )

add_compile_options(-Wno-format)
project(lvgl_demo_v8)

# Generate SPIFFS image with pre-loaded audio files and Korean fonts
# Files in spiffs_data/ are copied into the 'storage' partition image
spiffs_create_partition_image(storage spiffs_data FLASH_IN_PROJECT)
