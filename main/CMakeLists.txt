# 台灣電台 (Taiwan internet radio) app.
# The baseline demo_*.c / ui_pixel*.c files stay in this folder as upstream
# reference and for the upstream host tests, but are not built into this app.
idf_component_register(
    SRCS "main.c"
         "radio_logic.c"
         "stations.c"
         "stream_fmt.c"
         "form.c"
         "settings.c"
         "net.c"
         "portal.c"
         "player.c"
         "ui.c"
    INCLUDE_DIRS "."
    REQUIRES bsp esp_event esp_http_client esp_http_server esp_hw_support esp_netif esp_timer
             esp_wifi lwip nvs_flash
    EMBED_TXTFILES "portal.html"
)

# Generated fonts (passport-tw-radio/tools/gen_fonts.mjs, jf open huninn, OFL 1.1).
target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/tw_font_16.c"
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/tw_font_20.c"
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/tw_font_28.c"
)

# Build variants: -D TW_RADIO_PREVIEW=1 (fake screens for simulator screenshots)
# and -D TW_RADIO_SIM=1 (join the simulator's virtual Wi-Fi). Never flash either.
if(TW_RADIO_PREVIEW)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE TW_RADIO_PREVIEW=1)
endif()
if(TW_RADIO_SIM)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE TW_RADIO_SIM=1)
endif()
