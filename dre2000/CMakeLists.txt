# The DRE-2000 plugin. Hosts key saved sessions on the manufacturer and plugin codes: never change them
# once released. Rflx is shared by every reflecticon plugin (the 224 first used it).
add_machine_plugin(dre2000
    PRODUCT_NAME "ReflecticonDRE2000"
    PLUGIN_NAME "Reflecticon DRE-2000"
    COMPANY_NAME "joelanders"
    BUNDLE_ID "net.joelanders.reflecticon.dre2000"
    MANUFACTURER_CODE Rflx
    PLUGIN_CODE Dr20
    VST3_CATEGORIES Fx Reverb
    RELEASE_ROMS "Sony DRE-2000 v.02: the six 2 KB EPROM images E05, E06, E08, E09, E11, E12"
    WEB
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/dre2000_plugin.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/dre2000_machine.cpp)

# check_machine ROM_DIR: the machine through the kit's generic host checks and its own (the core
# against reference numbers from the reverb-80 Python model, delays heard at the firmware's times,
# presets, live changes). JUCE-free.
add_executable(dre2000_check_machine tests/check_machine.cpp plugin/dre2000_machine.cpp)
target_compile_options(dre2000_check_machine PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/O2,-O2 -g -Wall>)
