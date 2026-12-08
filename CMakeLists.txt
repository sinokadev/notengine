cmake_minimum_required(VERSION 3.15)

file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/VERSION" NOTENGINE_VERSION LIMIT_COUNT 1)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/VERSION")
if(NOT NOTENGINE_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "VERSION must use the major.minor.patch format")
endif()

project(NotEngine VERSION "${NOTENGINE_VERSION}" LANGUAGES C CXX)

include(GNUInstallDirs)

# C++ Standard configuration
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(MSVC)
    add_compile_options(/utf-8)
endif()

# Version configuration
set(GAME_VERSION_MAJOR ${PROJECT_VERSION_MAJOR})
set(GAME_VERSION_MINOR ${PROJECT_VERSION_MINOR})
set(GAME_VERSION_PATCH ${PROJECT_VERSION_PATCH})

find_package(Git QUIET)

if(GIT_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
    execute_process(
        COMMAND ${GIT_EXECUTABLE} rev-parse --abbrev-ref HEAD
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        OUTPUT_VARIABLE GIT_BRANCH
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
    )

    execute_process(
        COMMAND ${GIT_EXECUTABLE} rev-parse --short HEAD
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        OUTPUT_VARIABLE GIT_COMMIT_HASH
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
    )
endif()

if(NOT GIT_BRANCH)
    set(GIT_BRANCH "unknown")
endif()

if(NOT GIT_COMMIT_HASH)
    set(GIT_COMMIT_HASH "nogit")
endif()

set(GAME_VERSION_STRING "${PROJECT_VERSION}-${GIT_BRANCH}+${GIT_COMMIT_HASH}")

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/include/knot/version.h"
    "${CMAKE_CURRENT_BINARY_DIR}/knot/version.h"
    @ONLY
)

# Find dependencies
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/Dependencies.cmake")

# Sources (CONFIGURE_DEPENDS 추가하여 파일 추가 감지)
file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS "src/*.cpp")
list(APPEND SOURCES "library/gl.c" "library/miniaudio.c")

add_library(notengine STATIC ${SOURCES})

# Shader embedding setup
set(SHADER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/shaders")
set(GENERATED_HEADER "${CMAKE_CURRENT_BINARY_DIR}/GeneratedShaders.h")
file(GLOB SHADER_FILES CONFIGURE_DEPENDS "${SHADER_DIR}/*.glsl" "${SHADER_DIR}/*.vert" "${SHADER_DIR}/*.frag")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${SHADER_FILES})

function(embed_shaders_to_header input_files output_header)
    set(header_content "#pragma once\n#include <string>\n#include <unordered_map>\n\nnamespace Shaders {\n")
    
    foreach(file ${input_files})
        get_filename_component(file_name ${file} NAME_WE)
        get_filename_component(file_ext ${file} EXT)
        set(var_name "${file_name}${file_ext}")
        string(REPLACE "." "_" var_name "${var_name}")
        
        file(READ ${file} shader_source ENCODING UTF-8)
        string(REPLACE "\\" "\\\\" shader_source "${shader_source}")
        string(REPLACE "\"" "\\\"" shader_source "${shader_source}")
        string(REPLACE "\n" "\\n\"\n\"" shader_source "${shader_source}")
        
        set(header_content "${header_content}  inline const char* ${var_name} = \n\"${shader_source}\";\n\n")
    endforeach()

    set(header_content "${header_content}  inline std::unordered_map<std::string, const char*> Registry = {\n")
    foreach(file ${input_files})
        get_filename_component(file_name ${file} NAME_WE)
        get_filename_component(file_ext ${file} EXT)
        set(var_name "${file_name}${file_ext}")
        string(REPLACE "." "_" var_name "${var_name}")
        
        set(header_content "${header_content}    {\"${file_name}${file_ext}\", ${var_name}},\n")
    endforeach()
    set(header_content "${header_content}  };\n")
    set(header_content "${header_content}}\n")
    
    file(WRITE ${output_header} "${header_content}")
endfunction()

embed_shaders_to_header("${SHADER_FILES}" "${GENERATED_HEADER}")

# Include directories
target_include_directories(notengine PUBLIC 
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

# miniaudio.c is used only as a file decoder; keep its header private.
target_include_directories(notengine PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include/miniaudio
)

# Link dependencies
target_link_libraries(notengine PUBLIC
    $<BUILD_INTERFACE:glfw>
    $<BUILD_INTERFACE:glm::glm>
    $<BUILD_INTERFACE:OpenAL::OpenAL>
    OpenGL::GL
    ${CMAKE_DL_LIBS}
)

if(UNIX AND NOT APPLE)
    target_link_libraries(notengine PUBLIC Threads::Threads m)
endif()

set(NOTENGINE_ENGINE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}" CACHE PATH "Path to the Not Engine source root")
set(NOTENGINE_SOURCE_ROOT "" CACHE PATH "Default game source root; empty uses the process working directory")
target_compile_definitions(notengine PRIVATE
    NOTENGINE_ENGINE_ROOT=\"${NOTENGINE_ENGINE_ROOT}\"
    NOTENGINE_SOURCE_ROOT=\"${NOTENGINE_SOURCE_ROOT}\"
)

# Demo executables
add_executable(demo EXCLUDE_FROM_ALL demo/demo.cpp)
target_link_libraries(demo PRIVATE notengine)
set_target_properties(demo PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(colemak_demo EXCLUDE_FROM_ALL demo/colemak_demo.cpp)
target_link_libraries(colemak_demo PRIVATE notengine)
set_target_properties(colemak_demo PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(spatial_audio EXCLUDE_FROM_ALL demo/spatial_audio.cpp)
target_link_libraries(spatial_audio PRIVATE notengine)
set_target_properties(spatial_audio PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(reflection_probe EXCLUDE_FROM_ALL demo/reflection_probe.cpp)
target_link_libraries(reflection_probe PRIVATE notengine)
set_target_properties(reflection_probe PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(ssgi_demo EXCLUDE_FROM_ALL demo/ssgi_demo.cpp)
target_link_libraries(ssgi_demo PRIVATE notengine)
set_target_properties(ssgi_demo PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(ssgi_comparison_demo EXCLUDE_FROM_ALL demo/ssgi_comparison_demo.cpp)
target_link_libraries(ssgi_comparison_demo PRIVATE notengine)
set_target_properties(ssgi_comparison_demo PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(bloom_demo EXCLUDE_FROM_ALL demo/bloom_demo.cpp)
target_link_libraries(bloom_demo PRIVATE notengine)
set_target_properties(bloom_demo PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(pcss_demo EXCLUDE_FROM_ALL demo/pcss_demo.cpp)
target_link_libraries(pcss_demo PRIVATE notengine)
set_target_properties(pcss_demo PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(benchmark EXCLUDE_FROM_ALL demo/benchmark.cpp)
target_link_libraries(benchmark PRIVATE notengine)
set_target_properties(benchmark PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(scene_render EXCLUDE_FROM_ALL demo/scene_render.cpp)
target_link_libraries(scene_render PRIVATE notengine)
set_target_properties(scene_render PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(ortho_test EXCLUDE_FROM_ALL demo/ortho_test.cpp)
target_link_libraries(ortho_test PRIVATE notengine)
set_target_properties(ortho_test PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(particle_rain EXCLUDE_FROM_ALL demo/particle_rain.cpp)
target_link_libraries(particle_rain PRIVATE notengine)
set_target_properties(particle_rain PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(test_submesh EXCLUDE_FROM_ALL demo/test_submesh.cpp)
target_link_libraries(test_submesh PRIVATE notengine)
set_target_properties(test_submesh PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(test_group EXCLUDE_FROM_ALL demo/test_group.cpp)
target_link_libraries(test_group PRIVATE notengine)
set_target_properties(test_group PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

foreach(gltf_demo IN ITEMS gltf_model gltf_scene test_seno_gltf)
    add_executable(${gltf_demo} EXCLUDE_FROM_ALL demo/${gltf_demo}.cpp)
    target_link_libraries(${gltf_demo} PRIVATE notengine)
    set_target_properties(${gltf_demo} PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endforeach()

# Install configuration
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/Install.cmake")
