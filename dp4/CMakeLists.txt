# The DP/4 plugin. Hosts key saved sessions on the manufacturer and plugin codes: never change them
# once released. Rflx is shared by every reflecticon plugin (the 224 first used it).
add_machine_plugin(dp4
    PRODUCT_NAME "ReflecticonDP4"
    PLUGIN_NAME "Reflecticon DP4"
    COMPANY_NAME "joelanders"
    BUNDLE_ID "net.joelanders.reflecticon.dp4"
    MANUFACTURER_CODE Rflx
    PLUGIN_CODE Dp04
    VST3_CATEGORIES Fx Reverb
    RELEASE_ROMS "Ensoniq DP/4 v1.15: the OS EPROM (32 KB) and the data EPROM (128 KB)"
    # the DP/4 and DP/2 share the ES5510 core in ensoniq/
    WEB_SOURCES core/dp4.cpp core/analog.cpp ../ensoniq/es5510/es5510.cpp
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/dp4_plugin.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/dp4_machine.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/core/dp4.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/core/analog.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../ensoniq/es5510/es5510.cpp)

# check_machine ROM_DIR: configurations and presets read back from the display, the four inputs and
# outputs, an impulse through the host, the kit's checks, live changes, the hardware panel, the
# battery RAM and the analog model's hook.
add_executable(dp4_check_machine tests/check_machine.cpp plugin/dp4_machine.cpp core/dp4.cpp core/analog.cpp
    ../ensoniq/es5510/es5510.cpp)
target_compile_options(dp4_check_machine PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/O2,-O2 -g -Wall>)
