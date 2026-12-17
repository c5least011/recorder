cmake_minimum_required(VERSION 3.21)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

project(GD-Recorder VERSION 1.0.0)

file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS src/*.cpp)
add_library(${PROJECT_NAME} SHARED ${SOURCES})

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "Unable to find Geode SDK! Please define GEODE_SDK environment variable to point to Geode")
endif()
add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)

# miniaudio (single header, mic capture) is downloaded at configure time
include(FetchContent)
FetchContent_Declare(miniaudio URL https://raw.githubusercontent.com/mackron/miniaudio/0.11.22/miniaudio.h
                     DOWNLOAD_NO_EXTRACT TRUE)
FetchContent_MakeAvailable(miniaudio)
target_include_directories(${PROJECT_NAME} PRIVATE ${miniaudio_SOURCE_DIR})
setup_geode_mod(${PROJECT_NAME})
