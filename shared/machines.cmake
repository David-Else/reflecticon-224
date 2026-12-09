# The machine list. A machine is its folder: its own CMakeLists.txt declares it with
# add_machine_plugin(...), and no file outside the folder names it.
#
#   kit_add_machines()   adds every folder at the repository root that has a CMakeLists.txt, a core/
#                        and a plugin/ (the rule shared/tests/no_rom_bytes.py uses), in name order,
#                        then writes <build>/machines.tsv
#
# machines.tsv: a comment line, then one line per machine, tab-separated, "-" for an empty field:
#   id  product  plugin_name  manufacturer_code  plugin_code  web  web_flags  web_sources  release_roms  au_type
# web is 1 or 0; web_sources are paths from the repository root; au_type is the AU's type, aufx (an
# effect) or aumf (a music effect: MIDI_INPUT). The release workflow
# (.github/workflows/plugin.yml) reads it for the targets, the AU codes and the release notes, and
# web/build.sh for the machines on the web page.
#
# The keywords add_machine_plugin takes, in both of its definitions (shared/juce/kit.cmake, and the
# JUCE-free one in the top-level CMakeLists.txt). Besides the plugin's own (see kit.cmake):
#   RELEASE_ROMS "..."   the ROMs a user needs, as the release notes' table says it (no ";" or tab)
#   WEB                  on the web page (web/): plugin/<id>_machine.cpp built as a web module
#   WEB_SOURCES ...      more sources the web module needs, from the machine's folder (implies WEB)
#   WEB_FLAGS ...        more em++ flags for it (implies WEB)
# MIDI_INPUT is the plugin's own (kit.cmake), and is listed here so both definitions take it.
# A keyword not on these lists is an error, so a misspelt one cannot end up inside another's values.
include_guard(GLOBAL)

set(KIT_MACHINE_OPTIONS WEB MIDI_INPUT)
set(KIT_MACHINE_ONE_VALUE PRODUCT_NAME PLUGIN_NAME COMPANY_NAME BUNDLE_ID MANUFACTURER_CODE PLUGIN_CODE RELEASE_ROMS)
set(KIT_MACHINE_MULTI_VALUE VST3_CATEGORIES SOURCES INCLUDE_DIRS LINK WEB_SOURCES WEB_FLAGS)
cmake_path(GET CMAKE_CURRENT_LIST_DIR PARENT_PATH KIT_REPO_ROOT)

# One machine's line in machines.tsv; called by add_machine_plugin with its own arguments. Hosts key
# saved sessions on the plugin codes, so two machines may not share a product, bundle ID or code.
function(kit_record_machine target)
    cmake_parse_arguments(A "${KIT_MACHINE_OPTIONS}" "${KIT_MACHINE_ONE_VALUE}" "${KIT_MACHINE_MULTI_VALUE}" ${ARGN})
    if(A_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "add_machine_plugin(${target}): unknown arguments ${A_UNPARSED_ARGUMENTS} "
                            "(the keywords are listed in shared/machines.cmake; RELEASE_ROMS may not hold a \";\")")
    endif()
    if(NOT A_PLUGIN_NAME)
        set(A_PLUGIN_NAME "${A_PRODUCT_NAME}")
    endif()
    foreach(key IN ITEMS PRODUCT_NAME BUNDLE_ID PLUGIN_CODE)
        get_property(owner GLOBAL PROPERTY KIT_MACHINE_${key}_${A_${key}})
        if(owner)
            message(FATAL_ERROR "add_machine_plugin(${target}): ${key} ${A_${key}} is already ${owner}'s")
        endif()
        set_property(GLOBAL PROPERTY KIT_MACHINE_${key}_${A_${key}} ${target})
    endforeach()

    set(web 0)
    if(A_WEB OR A_WEB_SOURCES OR A_WEB_FLAGS)
        set(web 1)
    endif()
    set(sources "")
    foreach(s IN LISTS A_WEB_SOURCES)
        cmake_path(ABSOLUTE_PATH s BASE_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} NORMALIZE OUTPUT_VARIABLE abs)
        cmake_path(RELATIVE_PATH abs BASE_DIRECTORY ${KIT_REPO_ROOT} OUTPUT_VARIABLE rel)
        list(APPEND sources ${rel})
    endforeach()
    set(fields ${target} "${A_PRODUCT_NAME}" "${A_PLUGIN_NAME}" ${A_MANUFACTURER_CODE} ${A_PLUGIN_CODE} ${web})
    foreach(list IN ITEMS A_WEB_FLAGS sources)
        string(JOIN " " joined ${${list}})
        list(APPEND fields "${joined}")
    endforeach()
    list(APPEND fields "${A_RELEASE_ROMS}")
    if(A_MIDI_INPUT)
        list(APPEND fields aumf)
    else()
        list(APPEND fields aufx)
    endif()
    set(row "")
    foreach(f IN LISTS fields)
        if(f STREQUAL "")
            set(f "-")
        endif()
        string(APPEND row "${f}\t")
    endforeach()
    string(REGEX REPLACE "\t$" "" row "${row}")
    set_property(GLOBAL APPEND PROPERTY KIT_MACHINE_ROWS "${row}")
endfunction()

macro(kit_add_machines)
    file(GLOB kit_root_entries LIST_DIRECTORIES true RELATIVE ${KIT_REPO_ROOT} CONFIGURE_DEPENDS ${KIT_REPO_ROOT}/*)
    foreach(kit_dir IN LISTS kit_root_entries)
        if(EXISTS ${KIT_REPO_ROOT}/${kit_dir}/CMakeLists.txt AND IS_DIRECTORY ${KIT_REPO_ROOT}/${kit_dir}/core
           AND IS_DIRECTORY ${KIT_REPO_ROOT}/${kit_dir}/plugin)
            add_subdirectory(${KIT_REPO_ROOT}/${kit_dir} ${CMAKE_BINARY_DIR}/${kit_dir})
        endif()
    endforeach()
    get_property(kit_rows GLOBAL PROPERTY KIT_MACHINE_ROWS)
    set(kit_tsv "# written by CMake (shared/machines.cmake): id, product, plugin_name, manufacturer_code, plugin_code, web, web_flags, web_sources, release_roms, au_type\n")
    foreach(kit_row IN LISTS kit_rows)
        string(APPEND kit_tsv "${kit_row}\n")
    endforeach()
    file(WRITE ${CMAKE_BINARY_DIR}/machines.tsv "${kit_tsv}")
endmacro()
