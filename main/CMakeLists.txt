file(GLOB FONT_SRCS "fonts/*.c")

idf_component_register(
    SRCS
        "main.c"
        "console_ota.c"
        "ota_transport.c"
        "ch422g_io.c"
        "gt911_touch.c"
        "fixture_model.c"
        "fixture_state.c"
        "fixture_fx.c"
        "scene_fade.c"
        "amaran_telink.c"
        "amaran_profile.c"
        "fixture_identity.c"
        "godox.c"
        "nanlite.c"
        "nanlite_gatt.c"
        "mesh_storage.c"
        "mesh_scan.c"
        "mesh_pairing.c"
        "mesh_restore.c"
        "mesh_receive.c"
        "mesh_send.c"
        "amaran_mesh.c"
        "ble_mock_driver.c"
        "display_lvgl.c"
        "ui_control.c"
        "ui_mixer.c"
        "ui_settings.c"
        "ui_scenes.c"
        "ui_scan.c"
        "ui_widgets.c"
        "ui_scroll.c"
        "ui_gradients.c"
        "ui_console.c"
        "debug_bridge.c"
        ${FONT_SRCS}
    INCLUDE_DIRS "."
    PRIV_INCLUDE_DIRS
        "${IDF_PATH}/components/bt/esp_ble_mesh/core/include"
        "${IDF_PATH}/components/bt/esp_ble_mesh/core"
        "${IDF_PATH}/components/bt/esp_ble_mesh/common/include"
    REQUIRES
        bt
        app_update
        bootloader_support
        esp_app_format
        esp_lcd
        esp_driver_i2c
        esp_driver_gpio
        esp_driver_usb_serial_jtag
        esp_timer
        nvs_flash
        lvgl
)

# Zero-IDF-patch status snoop hook for Telink 0x26 replies addressed to 0x0001
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=bt_mesh_generic_net_recv")

# IDF 6.1.1 exposes the scan interval/window but not the scan type.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=bt_le_scan_start")
