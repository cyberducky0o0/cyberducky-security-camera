idf_component_register(
    SRCS "live_stream.c" "live_auth.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_http_server esp_hw_support frame_bus settings espressif__esp32-camera
    EMBED_FILES "web/index.html"
)
