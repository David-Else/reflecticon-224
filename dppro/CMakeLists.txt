# The DP Pro plugin. Hosts key saved sessions on the manufacturer and plugin codes: never change them
# once released. Rflx is shared by every reflecticon plugin (the 224 first used it).

# The emulation core: Musashi (core/musashi, MIT; its CPU state per thread, core/SOURCE.md) running the unit's OS,
# the MC68340's on-chip modules, the two ESP2s and the front panel. m68kmake writes Musashi's opcode tables from
# m68k_in.c at build time.
add_executable(dppro_m68kmake core/musashi/m68kmake.c)
set_target_properties(dppro_m68kmake PROPERTIES C_VISIBILITY_PRESET default)
set(DPPRO_GEN ${CMAKE_CURRENT_BINARY_DIR}/musashi)
add_custom_command(
    OUTPUT ${DPPRO_GEN}/m68kops.c ${DPPRO_GEN}/m68kops.h
    COMMAND ${CMAKE_COMMAND} -E make_directory ${DPPRO_GEN}
    COMMAND dppro_m68kmake ${DPPRO_GEN} ${CMAKE_CURRENT_SOURCE_DIR}/core/musashi/m68k_in.c
    DEPENDS dppro_m68kmake ${CMAKE_CURRENT_SOURCE_DIR}/core/musashi/m68k_in.c
    COMMENT "Musashi: generating the 680x0 opcode tables")
set(DPPRO_C_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/core/musashi/m68kcpu.c
    ${DPPRO_GEN}/m68kops.c
    ${CMAKE_CURRENT_SOURCE_DIR}/core/musashi/softfloat/softfloat.c)
add_library(dppro_core STATIC ${DPPRO_C_SOURCES}
    ${CMAKE_CURRENT_SOURCE_DIR}/core/unit.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/core/esp2/esp2.cpp)
target_include_directories(dppro_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/core ${CMAKE_CURRENT_SOURCE_DIR}/core/musashi ${DPPRO_GEN})
target_compile_definitions(dppro_core PUBLIC MUSASHI_CNF="m68kconf_dppro.h")
# Musashi and SoftFloat as their authors wrote them (their warnings are theirs)
# -fno-common: Musashi's large tentative definitions (the opcode table) go to .bss, not the common section, whose
# size-derived alignment the macOS linker warns about
set_source_files_properties(${DPPRO_C_SOURCES} PROPERTIES COMPILE_OPTIONS "$<IF:$<C_COMPILER_ID:MSVC>,/w,-w;-fno-common>")
set_target_properties(dppro_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_machine_plugin(dppro
    PRODUCT_NAME "ReflecticonDPPro"
    PLUGIN_NAME "Reflecticon DP Pro"
    COMPANY_NAME "joelanders"
    BUNDLE_ID "net.joelanders.reflecticon.dppro"
    MANUFACTURER_CODE Rflx
    PLUGIN_CODE Dppr
    VST3_CATEGORIES Fx Reverb
    RELEASE_ROMS "Ensoniq DP/Pro v1.10: the high and low EPROMs (27C040, 512 KB each)"
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/dppro_plugin.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/dppro_machine.cpp
    LINK dppro_core)

# check_machine ROM_DIR: effects recalled and read back, an impulse through the host, the kit's checks, the
# edits (algorithm, variation, parameters, Set Tweak, modulation, LFOs) through the OS and offered back, the
# hardware panel, the RAM across a session.
add_executable(dppro_check_machine tests/check_machine.cpp plugin/dppro_machine.cpp)
target_link_libraries(dppro_check_machine PRIVATE dppro_core)
target_compile_options(dppro_check_machine PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/O2,-O2 -g -Wall>)
