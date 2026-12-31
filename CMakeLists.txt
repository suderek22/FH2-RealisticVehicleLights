cmake_minimum_required(VERSION 3.21)
project(FH2RealisticVehicleLights VERSION 0.6.10 LANGUAGES CXX RC)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "The shadow prototype requires Windows x64 Clang (SEH support).")
endif()

find_path(FH2_PLATFORM_INCLUDE_DIR fh2mod.h REQUIRED)
configure_file(src/version.rc.in "${CMAKE_CURRENT_BINARY_DIR}/version.rc" @ONLY)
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
