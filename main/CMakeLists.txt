idf_component_register(
    SRCS "glance_main.c" "glance_model.c" "glance_ble.c" "glance_ui.c"
         "glance_tools.c" "glance_tools_ble.c" "glance_chime.c"
         "../assets/fonts/glance_font.c"
         "../assets/fonts/glance_display_24.c" "../assets/fonts/glance_display_36.c"
         "../assets/images/glance_broken_link.c"
    INCLUDE_DIRS "."
    REQUIRES bsp bt esp_app_format esp_timer esp_pm nvs_flash
)
