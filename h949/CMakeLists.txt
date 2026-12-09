# The H949 plugin. Hosts key saved sessions on the manufacturer and plugin codes: never change them
# once released. Rflx is shared by every reflecticon plugin (the 224 first used it). AU hosts also key them on
# the AU type: MIDI_INPUT makes it a music effect (aumf) from the first release, so that playing KEYBOARD from
# MIDI notes later keeps the same AU.
add_machine_plugin(h949
    PRODUCT_NAME "ReflecticonH949"
    PLUGIN_NAME "Reflecticon H949"
    COMPANY_NAME "joelanders"
    BUNDLE_ID "net.joelanders.reflecticon.h949"
    MANUFACTURER_CODE Rflx
    PLUGIN_CODE H949
    VST3_CATEGORIES Fx "Pitch Shift" Delay
    RELEASE_ROMS "Eventide H949 Harmonizer: the ten 32-byte PROM images IC43, IC46-IC52, IC60 and IC61, binary"
    WEB
    MIDI_INPUT
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/h949_plugin.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/h949_machine.cpp)

# check_machine ROM_DIR: the machine through the kit's generic host checks and its own (the core against
# reference numbers from the H949 project's Python model, delays and pitch ratios heard as the owner's manual
# gives them, the front panel, presets). JUCE-free.
add_executable(h949_check_machine tests/check_machine.cpp plugin/h949_machine.cpp)
target_compile_options(h949_check_machine PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/O2,-O2 -g -Wall>)
