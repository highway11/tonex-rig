# The library a new controller starts with: your own (tools/make_starter.py) if there is one,
# else the neutral example. Force one with idf.py -DSTARTER_DIR=<folder> build.
if(NOT STARTER_DIR)
    if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../library/starter.json")
        set(STARTER_DIR "${CMAKE_CURRENT_LIST_DIR}/../../library")
    else()
        set(STARTER_DIR "${CMAKE_CURRENT_LIST_DIR}/../../library/example")
    endif()
endif()
message(STATUS "Starting library: ${STARTER_DIR}")

idf_component_register(SRCS "main.c" "foot.c" "store.c" "stage.c" "ui.c" "ui_pages.c" "ui_jam.c" "ui_jam_edit.c" "ui_jam_chain.c" "ui_ctl.c" "ui_exp.c" "fx_icons.c" "note_glyphs.c" "big_font.c" "net.c" "web.c" "crash.c" "pedalfw.c"
                       PRIV_REQUIRES board openrig_link rig nvs_flash app_update esp_timer esp_wifi esp_netif esp_event esp_http_server esp_app_format
                                     bootloader_support lwip spi_flash
                       EMBED_TXTFILES "${STARTER_DIR}/starter.json"
                       EMBED_FILES "${STARTER_DIR}/starter.bin" "../../web/index.html" "../../web/editor.js" "../../web/extras.js" "../../web/dyneq.js" "../../web/desk.js" "../../web/import.js" "../../web/presets.js" "../../web/moves.js" "../../web/jam.js" "../../web/songs.js" "../../web/effects.js")
# crash.c sees a panic first, to keep what it knows over the restart
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
