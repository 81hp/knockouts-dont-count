cmake_minimum_required(VERSION 3.24)
project(KnockoutsDontCount VERSION 1.0.0 LANGUAGES CXX)

# VISE SDK headers (sdk/include of a VISE source checkout at tag v0.8.0, ABI 1.8).
# A plugin built against a newer ABI is refused by an older VISE, so building
# against 0.8.0 keeps the widest range (VISE 0.7.0 and newer within ABI 1.x).
set(VISE_SDK_INCLUDE_DIR "" CACHE PATH "Path to VISE's sdk/include (tag v0.8.0)")
if(NOT EXISTS "${VISE_SDK_INCLUDE_DIR}/vise.hpp")
    message(FATAL_ERROR "VISE SDK headers not found. Configure with "
                        "-DVISE_SDK_INCLUDE_DIR=<VISE checkout>/sdk/include")
endif()

add_library(knockouts_dont_count MODULE src/plugin.cpp)
target_include_directories(knockouts_dont_count PRIVATE "${VISE_SDK_INCLUDE_DIR}")
target_compile_features(knockouts_dont_count PRIVATE cxx_std_20)
set_target_properties(knockouts_dont_count PROPERTIES
    OUTPUT_NAME "knockouts-dont-count"
    CXX_EXTENSIONS OFF
    PREFIX ""
    SUFFIX ".asi"
    MSVC_RUNTIME_LIBRARY "MultiThreaded"
)
if(MSVC)
    target_compile_options(knockouts_dont_count PRIVATE /W4 /WX /permissive- /utf-8 /EHsc /Brepro)
    # No PDB path or build machine details in the released .asi.
    target_link_options(knockouts_dont_count PRIVATE /DEBUG:NONE /Brepro)
endif()

# Offline tests (not shipped): the pure rules, and the real .asi in a fake VISE host.
add_executable(kdc_rules_tests tests/rules_tests.cpp)
target_compile_features(kdc_rules_tests PRIVATE cxx_std_20)
add_executable(kdc_harness tests/harness.cpp)
target_include_directories(kdc_harness PRIVATE "${VISE_SDK_INCLUDE_DIR}")
target_compile_features(kdc_harness PRIVATE cxx_std_20)
add_dependencies(kdc_harness knockouts_dont_count)
if(MSVC)
    target_compile_options(kdc_rules_tests PRIVATE /W4 /WX /permissive- /utf-8)
    target_compile_options(kdc_harness PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
endif()
