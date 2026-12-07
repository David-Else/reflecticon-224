# JUCE plugins for rmx16/, dmx1580/, dn780/, sg323/, qrs/, sst282/, sp2016/ and vverb/, built on the code they share
# (shared/). See shared/README.md. The 224 plugin builds on its own from 224/juce-plugin/.
#
#   cmake -S . -B build -G Ninja -DFETCHCONTENT_SOURCE_DIR_JUCE=/path/to/JUCE
#   cmake --build build
#
# Without FETCHCONTENT_SOURCE_DIR_JUCE, JUCE 8.0.14 is fetched from GitHub.
#
# The JUCE-free part alone (every machine's check tool and the kit's own check, as the pull-request
# workflow builds them; no JUCE is fetched):
#
#   cmake -S . -B build-checks -DKIT_CHECKS_ONLY=ON && cmake --build build-checks
#   ctest --test-dir build-checks --output-on-failure     # the kit's check: needs no ROMs
# Bring your own ROMs: nothing here or in the binaries holds ROM bytes.
cmake_minimum_required(VERSION 3.22)
project(Reflecticon VERSION 0.2.0 LANGUAGES C CXX)
if(APPLE)
    enable_language(OBJC OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Hide every symbol but the plugin entry points: JUCE has inline variables and templates that are
# otherwise exported as weak symbols, and macOS coalesces those across every plugin a host loads,
# so one JUCE plugin ends up using another's (corrupted state, crashes on restore in Live).
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_OBJC_VISIBILITY_PRESET hidden)
set(CMAKE_OBJCXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
if(APPLE AND NOT CMAKE_OSX_ARCHITECTURES)
    set(CMAKE_OSX_ARCHITECTURES arm64 CACHE STRING "" FORCE)
endif()
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
# Emulators should give the same numbers in every build (plugin, command line, web): no fused
# multiply-adds, never -ffast-math.
if(MSVC)
    add_compile_options(/fp:precise /bigobj /utf-8)
    add_compile_definitions(_USE_MATH_DEFINES)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
    add_compile_options(-ffp-contract=off)
endif()

option(KIT_CHECKS_ONLY "Build only the JUCE-free check tools, not the plugins" OFF)
if(KIT_CHECKS_ONLY)
    # No JUCE: a machine's add_machine_plugin(...) gives a plain library of its JUCE-free sources
    # (everything but <name>_plugin.cpp), so the machine folders' CMake files work unchanged.
    function(add_machine_plugin target)
        cmake_parse_arguments(A "" "PRODUCT_NAME;PLUGIN_NAME;COMPANY_NAME;BUNDLE_ID;MANUFACTURER_CODE;PLUGIN_CODE"
                              "VST3_CATEGORIES;SOURCES;INCLUDE_DIRS;LINK" ${ARGN})
        list(FILTER A_SOURCES EXCLUDE REGEX "_plugin\\.cpp$")
        add_library(${target} STATIC ${A_SOURCES})
        target_include_directories(${target} PRIVATE ${A_INCLUDE_DIRS})
        target_link_libraries(${target} PRIVATE ${A_LINK})
    endfunction()
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.14
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)

    include(shared/juce/kit.cmake)
endif()

enable_testing()
add_subdirectory(shared/tests)

add_subdirectory(dn780)
add_subdirectory(rmx16)
add_subdirectory(dmx1580)
add_subdirectory(sg323)
add_subdirectory(qrs)
add_subdirectory(sst282)
add_subdirectory(sp2016)
add_subdirectory(vverb)
