# JUCE plugins for every machine folder (one with core/, plugin/ and a CMakeLists.txt; shared/machines.cmake
# finds them and writes build/machines.tsv), built on the code they share (shared/). See shared/README.md.
# The 224 plugin builds on its own from 224/juce-plugin/.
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
#
# Every check tool under the sanitizers (KIT_SANITIZE below), each machine's with its ROMs:
#
#   sh shared/tests/sanitize.sh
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

# KIT_SANITIZE: every target built with clang's (or gcc's) sanitizers, for the check tools: "address,undefined"
# (out-of-bounds and use-after-free, and undefined behaviour such as signed overflow and bad shifts) or "thread"
# (data races between the audio thread, the Host's worker and the message thread); the two cannot share a build.
# shared/tests/sanitize.sh builds both and runs every machine's check tool under them.
set(KIT_SANITIZE "" CACHE STRING "Sanitizers for every target (-fsanitize=...): address,undefined or thread")
if(KIT_SANITIZE)
    if(MSVC)
        message(FATAL_ERROR "KIT_SANITIZE: clang or gcc only")
    endif()
    add_compile_options(-fsanitize=${KIT_SANITIZE} -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=${KIT_SANITIZE})
endif()

option(KIT_CHECKS_ONLY "Build only the JUCE-free check tools, not the plugins" OFF)
include(shared/machines.cmake)
if(KIT_CHECKS_ONLY)
    # No JUCE: a machine's add_machine_plugin(...) gives a plain library of its JUCE-free sources
    # (everything but <name>_plugin.cpp), so the machine folders' CMake files work unchanged.
    function(add_machine_plugin target)
        cmake_parse_arguments(A "${KIT_MACHINE_OPTIONS}" "${KIT_MACHINE_ONE_VALUE}" "${KIT_MACHINE_MULTI_VALUE}" ${ARGN})
        list(FILTER A_SOURCES EXCLUDE REGEX "_plugin\\.cpp$")
        add_library(${target} STATIC ${A_SOURCES})
        target_include_directories(${target} PRIVATE ${A_INCLUDE_DIRS})
        target_link_libraries(${target} PRIVATE ${A_LINK})
        kit_record_machine(${target} ${ARGN})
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

# Every machine folder, found by its own CMakeLists.txt (shared/machines.cmake): nothing here lists them.
kit_add_machines()
