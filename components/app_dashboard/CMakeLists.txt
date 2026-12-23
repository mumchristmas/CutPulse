idf_component_register(SRCS "dashboard.c" "poll_editor.c" "cloud.c" "nayuki/qrcodegen.c"
    INCLUDE_DIRS "include"
    REQUIRES esp-gsp app_metrics esp_app_format)
include("${MOSAICO_UTILS_ROOT}/mosaico-tools/cmake/gsp_bundle.cmake")
mosaico_gsp_add_ui_bundle(${COMPONENT_LIB} "ui/main.json")
target_add_binary_data(${COMPONENT_LIB} "demo.bin" BINARY)
