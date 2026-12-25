idf_component_register(
    SRCS "app_main.c" "form.c" "settings.c" "setup_button.c" "setup_page.c" "wifi.c"
    PRIV_REQUIRES can_hub_agent dns_server esp_driver_gpio esp_event esp_http_server esp_netif esp_timer esp_wifi nvs_flash protocol_examples_common
    EMBED_FILES "setup.html"
)
