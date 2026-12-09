# The DVP-1 plugin. Hosts key saved sessions on the manufacturer and plugin codes: never change them
# once released. Rflx is shared by every reflecticon plugin (the 224 first used it).
add_library(dvp1_core STATIC
    core/dvp1.cpp
    core/tms32010.cpp
    core/third_party/upd7810/upd7810.cpp
    core/third_party/upd7810/upd7810_opcodes.cpp
    core/third_party/upd7810/upd7810_table.cpp)
set_target_properties(dvp1_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(dvp1_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/core)
target_compile_options(dvp1_core PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/O2,-O2>)

add_machine_plugin(dvp1
    PRODUCT_NAME "ReflecticonDVP1"
    PLUGIN_NAME "Reflecticon DVP-1"
    COMPANY_NAME "joelanders"
    BUNDLE_ID "net.joelanders.reflecticon.dvp1"
    MANUFACTURER_CODE Rflx
    PLUGIN_CODE Dvp1
    VST3_CATEGORIES Fx "Pitch Shift"
    RELEASE_ROMS "Korg DVP-1: the 32 KB program EPROM (IC6, label 850803)"
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/dvp1_plugin.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/dvp1_machine.cpp
    LINK dvp1_core
    MIDI_INPUT)

# check_machine ROM_DIR: the core, program recall and typed settings in all four modes, MIDI
# notes, the kit's host checks. JUCE-free.
add_executable(dvp1_check_machine tests/check_machine.cpp plugin/dvp1_machine.cpp)
target_link_libraries(dvp1_check_machine PRIVATE dvp1_core)
target_compile_options(dvp1_check_machine PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/O2,-O2 -g -Wall>)
