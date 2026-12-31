cmake_minimum_required(VERSION 3.21)
project(FH2RealisticVehicleLights VERSION 0.7.1 LANGUAGES CXX RC)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "The shadow prototype requires Windows x64 Clang (SEH support).")
endif()

find_path(FH2_PLATFORM_INCLUDE_DIR fh2mod.h REQUIRED)
configure_file(src/version.rc.in "${CMAKE_CURRENT_BINARY_DIR}/version.rc" @ONLY)
set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/version.rc" APPEND PROPERTY OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/headlight_l.swatchbin"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/headlight_r.swatchbin")
add_library(FH2RealisticVehicleLights MODULE src/shadows.cpp "${CMAKE_CURRENT_BINARY_DIR}/version.rc")
target_include_directories(FH2RealisticVehicleLights PRIVATE "${FH2_PLATFORM_INCLUDE_DIR}")
target_compile_features(FH2RealisticVehicleLights PRIVATE cxx_std_17)
target_compile_definitions(FH2RealisticVehicleLights PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX
    RVL_VERSION="${PROJECT_VERSION}")
set_target_properties(FH2RealisticVehicleLights PROPERTIES PREFIX "")
if(MINGW)
    target_compile_options(FH2RealisticVehicleLights PRIVATE -fms-extensions)
    target_link_options(FH2RealisticVehicleLights PRIVATE -static)
endif()

option(RVL_BUILD_TESTS "Build embedded beam installation tests" OFF)
if(RVL_BUILD_TESTS)
    enable_testing()
    add_executable(embedded_beams_test tests/embedded_beams.cpp "${CMAKE_CURRENT_BINARY_DIR}/version.rc")
    target_include_directories(embedded_beams_test PRIVATE "${FH2_PLATFORM_INCLUDE_DIR}")
    target_compile_features(embedded_beams_test PRIVATE cxx_std_17)
    target_compile_definitions(embedded_beams_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX
        RVL_VERSION="${PROJECT_VERSION}" RVL_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
    if(MINGW)
        target_compile_options(embedded_beams_test PRIVATE -fms-extensions)
        target_link_options(embedded_beams_test PRIVATE -static)
    endif()
    add_test(NAME embedded_beams COMMAND embedded_beams_test)
endif()
