# Trimmed replacement for esp-sr 2.4.7's CMakeLists.txt (installed by tools/voice/fetch_esp_sr.py).
# Differences from upstream: ESP32-S3 only; vendored dependency names instead of component-manager names;
# only the libraries the AFE + WakeNet path needs; no build-time model packing/flashing (see tools/voice/).
if(NOT "${IDF_TARGET}" STREQUAL "esp32s3")
    idf_component_register()
    return()
endif()

idf_component_register(SRCS "src/model_path.c" "src/esp_sr_debug.c"
                       INCLUDE_DIRS "include/esp32s3" "src/include"
                       REQUIRES spiffs esp_partition esp-dsp dl_fft json
                       PRIV_REQUIRES spi_flash)

set(libdir "${CMAKE_CURRENT_SOURCE_DIR}/lib/esp32s3")
set(sr_libs esp_audio_front_end esp_audio_processor wakenet vadnet nsnet c_speech_features hufzip dl_lib)
foreach(l ${sr_libs})
    add_prebuilt_library(${l} "${libdir}/lib${l}.a" PRIV_REQUIRES ${COMPONENT_NAME})
endforeach()

idf_component_get_property(esp_dsp_lib esp-dsp COMPONENT_LIB)
idf_component_get_property(dl_fft_lib dl_fft COMPONENT_LIB)
target_link_libraries(${COMPONENT_TARGET} "-Wl,--start-group"
    ${sr_libs} $<TARGET_FILE:${esp_dsp_lib}> $<TARGET_FILE:${dl_fft_lib}>
    "-Wl,--end-group")
