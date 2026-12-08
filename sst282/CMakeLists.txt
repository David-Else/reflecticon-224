# The SST-282 plugin. Hosts key saved sessions on the manufacturer and plugin codes: never change them
# once released. Rflx is shared by every reflecticon plugin (the 224 first used it).
add_machine_plugin(sst282
    PRODUCT_NAME "ReflecticonSST282"
    PLUGIN_NAME "Reflecticon SST-282"
    COMPANY_NAME "joelanders"
    BUNDLE_ID "net.joelanders.reflecticon.sst282"
    MANUFACTURER_CODE Rflx
    PLUGIN_CODE Ss28
    VST3_CATEGORIES Fx Reverb
    RELEASE_ROMS "Ursa Major SST-282 Space Station: the U35 and U19 PROM images, binary or the published text dumps"
    WEB
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/sst282_plugin.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/sst282_machine.cpp)

# check_machine ROM_DIR [RAW_IN RAW_OUT]: the core on a raw input (compare with the SST-282 project's
# cpp/run.cpp), PROM recognition (binary and text dumps), readouts, an impulse through the host, the
# kit's host checks, the panel keys, a live change, cost.
add_executable(sst282_check_machine tests/check_machine.cpp plugin/sst282_machine.cpp)
target_compile_options(sst282_check_machine PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/O2,-O2 -g -Wall>)
