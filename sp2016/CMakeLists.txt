# The SP2016 plugin. Hosts key saved sessions on the manufacturer and plugin codes: never change them
# once released. Rflx is shared by every reflecticon plugin (the 224 first used it).
add_machine_plugin(sp2016
    PRODUCT_NAME "ReflecticonSP2016"
    PLUGIN_NAME "Reflecticon SP2016"
    COMPANY_NAME "joelanders"
    BUNDLE_ID "net.joelanders.reflecticon.sp2016"
    MANUFACTURER_CODE Rflx
    PLUGIN_CODE Sp16
    VST3_CATEGORIES Fx Reverb
    RELEASE_ROMS "Eventide SP2016: the seven program ROMs (Room/Plate, Hi Density Plate, Stereo Room, Gated Reverb, RMX Simulation +, Multi Tap Delay, Generic Reverb), 4 KB binary"
    # the core runs the ROM's handlers in a small VM that throws on a bad step and catches it
    WEB_SOURCES core/sp2016.cpp
    WEB_FLAGS -fexceptions
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/sp2016_plugin.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/sp2016_machine.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/core/sp2016.cpp)

# check_machine ROM_DIR: the plugin's path against the core's own, readouts, an impulse through the
# host in every program, the kit's checks, live knob changes, cost.
add_executable(sp2016_check_machine tests/check_machine.cpp plugin/sp2016_machine.cpp core/sp2016.cpp)
target_compile_options(sp2016_check_machine PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/O2,-O2 -g -Wall>)
