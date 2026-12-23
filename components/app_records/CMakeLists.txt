idf_component_register(SRCS "records.c"
    INCLUDE_DIRS "include"
    REQUIRES app_metrics
    PRIV_REQUIRES esp_http_server esp_netif esp_hw_support esp_timer cjson
    EMBED_TXTFILES "index.html" "view.css" "view.js")
