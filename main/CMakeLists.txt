idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES camera_display discord_notify frame_bus live_stream mode_button secrets settings wifi_sta mbedtls
)
