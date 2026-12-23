idf_component_register(SRCS "capture.c" "link.c" "preferences.c" "discovery.c" "edge.c" "spectrum.c" INCLUDE_DIRS "include"
    PRIV_REQUIRES nvs_flash
    REQUIRES app_metrics cjson esp_wifi esp_event esp_netif lwip app_config esp-mosaico-bsp esp_iris esp_timer log)
