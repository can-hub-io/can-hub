idf_component_register(
    SRCS "app_main.c"
    PRIV_REQUIRES can_hub_agent esp_event esp_netif nvs_flash protocol_examples_common
)
