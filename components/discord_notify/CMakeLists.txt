idf_component_register(SRCS "discord_notify.c" INCLUDE_DIRS "include" REQUIRES espressif__esp32-camera PRIV_REQUIRES secrets wifi_sta esp_http_client esp-tls esp_netif mbedtls)
