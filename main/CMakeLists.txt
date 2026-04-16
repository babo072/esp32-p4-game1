idf_component_register(
    SRCS main.c menu.c at_i2c_master.c village_client.c audio_download.c wav_player.c audio_ui.c korean_font.c broadcast_ui.c
    INCLUDE_DIRS .
    PRIV_REQUIRES spi_flash spiffs nvs_flash esp_partition)
