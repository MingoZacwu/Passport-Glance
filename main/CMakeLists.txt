idf_component_register(
    SRCS "glance_main.c" "glance_model.c" "glance_ble.c" "glance_ui.c"
         "glance_tools.c" "glance_tools_ble.c" "glance_chime.c" "glance_security.c"
         "../assets/fonts/glance_font.c" "../assets/fonts/glance_hint_14.c"
         "../assets/fonts/glance_display_24.c" "../assets/fonts/glance_display_36.c"
         "../assets/images/glance_broken_link.c" "../assets/images/glance_quick_icons.c"
    INCLUDE_DIRS "."
    EMBED_FILES "../assets/music/glance_afterglow.pcm"
    REQUIRES bsp bt esp_app_format esp_timer esp_pm nvs_flash
    PRIV_REQUIRES mbedtls
)
