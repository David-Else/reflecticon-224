# The DP/2 plugin. Hosts key saved sessions on the manufacturer and plugin codes: never change them
# once released. Rflx is shared by every reflecticon plugin (the 224 first used it).
add_machine_plugin(dp2
    PRODUCT_NAME "ReflecticonDP2"
    PLUGIN_NAME "Reflecticon DP2"
    COMPANY_NAME "joelanders"
    BUNDLE_ID "net.joelanders.reflecticon.dp2"
    MANUFACTURER_CODE Rflx
    PLUGIN_CODE Dp02
    VST3_CATEGORIES Fx Reverb
    RELEASE_ROMS "Ensoniq DP/2 v1.02: the OS EPROM U28 (32 KB) and the code EPROM U27 (256 KB)"
    # the DP/4 and DP/2 share the ES5510 core in ensoniq/
    WEB_SOURCES ../ensoniq/es5510/es5510.cpp
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/dp2_plugin.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/dp2_machine.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../ensoniq/es5510/es5510.cpp)

# check_machine ROM_DIR: programs read back from the display, an impulse through the host, the kit's
# checks, a live program change, the hardware panel and the battery RAM, and the easy controls (the
# preset menu, the units' parameter slots, bypass, the pots, a session's edits).
add_executable(dp2_check_machine tests/check_machine.cpp plugin/dp2_machine.cpp ../ensoniq/es5510/es5510.cpp)
target_compile_options(dp2_check_machine PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/O2,-O2 -g -Wall>)
