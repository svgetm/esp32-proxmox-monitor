FILE(GLOB_RECURSE app_sources ${CMAKE_SOURCE_DIR}/src/*.c)

idf_component_register(SRCS ${app_sources}
                       INCLUDE_DIRS "."
                       REQUIRES esp_lcd esp_driver_spi esp_driver_ledc esp_driver_gpio esp_driver_i2c esp_timer
                                esp_wifi esp_netif esp_event nvs_flash esp_http_client esp_http_server json lvgl)
