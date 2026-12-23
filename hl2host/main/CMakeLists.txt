if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/wifi_secrets.h")
    message(FATAL_ERROR "hl2host/main/wifi_secrets.h is missing: copy wifi_secrets.example.h to it and fill in your network")
endif()

idf_component_register(
    SRCS "main.c" "wifi.c" "hl2_discovery.c" "hl2_proto.c" "hl2_stream.c" "ui.c" "tuning.c" "encoder.c" "fir_design.c" "ssb_rx.c" "agc.c" "resamp.c" "audio_out.c" "ftx_rx.c" "ftx_demod.c" "ftx_osd.c" "ftx_subtract.c" "ftx_slot.c" "ftx_task.c" "timesync.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_wifi esp_netif esp_event esp_timer nvs_flash lwip log esp_driver_spi esp_lcd esp_driver_pcnt esp_driver_gpio esp_driver_i2s ft8_lib
)
