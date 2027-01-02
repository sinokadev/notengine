cmake_minimum_required(VERSION 3.25)

file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/VERSION" NOTENGINE_VERSION LIMIT_COUNT 1)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/VERSION")
if(NOT NOTENGINE_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "VERSION must use the major.minor.patch format")
endif()

project(NotEngine VERSION "${NOTENGINE_VERSION}" LANGUAGES C CXX)

include(GNUInstallDirs)

# C++ Standard configuration
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 14)
    message(FATAL_ERROR "Not Engine requires GCC 14 or newer for C++23 std::expected")
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 17)
    message(FATAL_ERROR "Not Engine requires Clang 17 or newer for C++23 std::expected")
endif()
if(MSVC AND MSVC_VERSION LESS 1937)
    message(FATAL_ERROR "Not Engine requires MSVC 19.37 or newer for C++23 std::expected")
endif()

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

if(WIN32)
    # Place fetched shared libraries (e.g., OpenAL32.dll) next to built demo/test executables.
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
endif()

# Find dependencies
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/Dependencies.cmake")

# Sources (CONFIGURE_DEPENDS 추가하여 파일 추가 감지)
file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS "src/*.cpp")
list(APPEND SOURCES "library/gl.c" "library/miniaudio.c")
if(NOT TARGET ufbx)
    list(APPEND SOURCES "${ufbx_SOURCE_DIR}/ufbx.c")
endif()

add_library(notengine STATIC ${SOURCES})
target_compile_features(notengine PUBLIC cxx_std_23)

# Shader embedding setup
set(SHADER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/shaders")
set(GENERATED_HEADER "${CMAKE_CURRENT_BINARY_DIR}/GeneratedShaders.h")
file(GLOB_RECURSE SHADER_FILES CONFIGURE_DEPENDS "${SHADER_DIR}/*.glsl" "${SHADER_DIR}/*.vert" "${SHADER_DIR}/*.frag" "${SHADER_DIR}/*.comp")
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
# ufbx is used only by the experimental temporary FBX loader; keep its header private.
target_include_directories(notengine PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include/miniaudio
)
if(TARGET ufbx)
    target_link_libraries(notengine PRIVATE $<BUILD_INTERFACE:ufbx>)
else()
    target_include_directories(notengine PRIVATE ${ufbx_SOURCE_DIR})
endif()

# Link dependencies
target_link_libraries(notengine PUBLIC
    $<BUILD_INTERFACE:glfw>
    $<BUILD_INTERFACE:glm::glm>
    $<BUILD_INTERFACE:OpenAL::OpenAL>
    OpenGL::GL
    ${CMAKE_DL_LIBS}
)

target_link_libraries(notengine PRIVATE
    $<BUILD_INTERFACE:OpenEXR::OpenEXR>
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
file(GLOB DEMO_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/demo/*.cpp")
set(NOTENGINE_DEMO_TARGETS "")

foreach(demo_src ${DEMO_SOURCES})
    get_filename_component(demo_name ${demo_src} NAME_WE)
    add_executable(${demo_name} EXCLUDE_FROM_ALL ${demo_src})
    target_link_libraries(${demo_name} PRIVATE notengine)
    set_target_properties(${demo_name} PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    list(APPEND NOTENGINE_DEMO_TARGETS ${demo_name})
endforeach()

add_custom_target(notengine_demos DEPENDS ${NOTENGINE_DEMO_TARGETS})

# Optional Jolt physics demo (keeps notengine core free of physics dependencies)
option(NOTENGINE_BUILD_PHYSICS_DEMO "Build optional Jolt physics demo (demo/physics/)" OFF)
if(NOTENGINE_BUILD_PHYSICS_DEMO)
    find_package(Jolt CONFIG QUIET)
    if(NOT TARGET Jolt::Jolt AND NOT TARGET Jolt)
        if(NOT NOTENGINE_FETCH_DEPENDENCIES)
            message(FATAL_ERROR "Jolt was not found and NOTENGINE_FETCH_DEPENDENCIES is OFF.")
        endif()
        message(STATUS "Jolt not found. Fetching Jolt Physics...")
        set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
        set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
        set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
        set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
        set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)
        set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(
            JoltPhysics
            GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
            GIT_TAG        v5.3.0
            GIT_SHALLOW    TRUE
            SOURCE_SUBDIR  Build
        )
        FetchContent_MakeAvailable(JoltPhysics)
    endif()

    file(GLOB PHYSICS_DEMO_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/demo/physics/*.cpp")
    set(NOTENGINE_PHYSICS_DEMO_TARGETS "")

    foreach(physics_src ${PHYSICS_DEMO_SOURCES})
        get_filename_component(physics_name ${physics_src} NAME_WE)
        add_executable(${physics_name} EXCLUDE_FROM_ALL ${physics_src})
        if(TARGET Jolt::Jolt)
            target_link_libraries(${physics_name} PRIVATE notengine Jolt::Jolt)
        else()
            target_link_libraries(${physics_name} PRIVATE notengine Jolt)
        endif()
        target_include_directories(${physics_name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/demo/physics")
        set_target_properties(${physics_name} PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
        list(APPEND NOTENGINE_PHYSICS_DEMO_TARGETS ${physics_name})
    endforeach()

    add_custom_target(notengine_physics_demos DEPENDS ${NOTENGINE_PHYSICS_DEMO_TARGETS})
endif()

# Optional Dear ImGui demo (keeps notengine core free of ImGui dependencies)
option(NOTENGINE_BUILD_GUI_DEMO "Build optional Dear ImGui demo (demo/gui/)" OFF)
if(NOTENGINE_BUILD_GUI_DEMO)
    if(NOT NOTENGINE_FETCH_DEPENDENCIES)
        message(FATAL_ERROR "Dear ImGui requires NOTENGINE_FETCH_DEPENDENCIES=ON.")
    endif()
    message(STATUS "Fetching Dear ImGui for demo/gui/...")
    FetchContent_Declare(
        imgui
        GIT_REPOSITORY https://github.com/ocornut/imgui.git
        GIT_TAG        v1.91.9
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(imgui)

    add_library(imgui_glfw_gl3 STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp
        ${imgui_SOURCE_DIR}/imgui_draw.cpp
        ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp
        ${imgui_SOURCE_DIR}/imgui_demo.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
    )
    target_include_directories(imgui_glfw_gl3 PUBLIC
        ${imgui_SOURCE_DIR}
        ${imgui_SOURCE_DIR}/backends
    )
    target_link_libraries(imgui_glfw_gl3 PUBLIC
        $<BUILD_INTERFACE:glfw>
        OpenGL::GL
    )

    file(GLOB GUI_DEMO_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/demo/gui/*.cpp")
    set(NOTENGINE_GUI_DEMO_TARGETS "")

    foreach(gui_src ${GUI_DEMO_SOURCES})
        get_filename_component(gui_name ${gui_src} NAME_WE)
        add_executable(${gui_name} EXCLUDE_FROM_ALL ${gui_src})
        target_link_libraries(${gui_name} PRIVATE notengine imgui_glfw_gl3)
        target_include_directories(${gui_name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/demo/gui")
        set_target_properties(${gui_name} PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
        list(APPEND NOTENGINE_GUI_DEMO_TARGETS ${gui_name})
    endforeach()

    add_custom_target(notengine_gui_demos DEPENDS ${NOTENGINE_GUI_DEMO_TARGETS})
endif()

# Optional CLI tools (e.g., notpack)
option(NOTENGINE_BUILD_TOOLS "Build CLI tools (script/)" ON)
if(NOTENGINE_BUILD_TOOLS)
    add_executable(notpack "${CMAKE_CURRENT_SOURCE_DIR}/script/notpack/main.cpp")
    target_link_libraries(notpack PRIVATE notengine)
    target_include_directories(notpack PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
endif()

enable_testing()
set(NOTENGINE_TEST_TARGETS "")

function(notengine_add_test test_name source_file test_label)
    add_executable(${test_name}_test "${CMAKE_CURRENT_SOURCE_DIR}/tests/${source_file}")
    target_link_libraries(${test_name}_test PRIVATE notengine)
    add_test(NAME ${test_name} COMMAND ${test_name}_test WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    set_tests_properties(${test_name} PROPERTIES LABELS "${test_label}")
    list(APPEND NOTENGINE_TEST_TARGETS ${test_name}_test)
    set(NOTENGINE_TEST_TARGETS "${NOTENGINE_TEST_TARGETS}" PARENT_SCOPE)
endfunction()

# Pure-CPU unit tests
notengine_add_test(error_contract error_contract.cpp cpu)
notengine_add_test(logger logger.cpp cpu)
notengine_add_test(timers timers.cpp cpu)
notengine_add_test(time_control time_control.cpp cpu)
notengine_add_test(async_loading async_loading.cpp cpu)
notengine_add_test(camera camera.cpp cpu)
notengine_add_test(camera_tracking camera_tracking.cpp cpu)
notengine_add_test(particle_system particle_system.cpp cpu)
notengine_add_test(gpu_particle gpu_particle.cpp cpu)
notengine_add_test(transform_and_managers transform_and_managers.cpp cpu)
notengine_add_test(state_and_input state_and_input.cpp cpu)
notengine_add_test(mesh_and_post mesh_and_post.cpp cpu)
notengine_add_test(fbx_loader fbx_loader.cpp cpu)
notengine_add_test(bounds_and_physics bounds_and_physics.cpp cpu)
notengine_add_test(vfs_and_archive vfs_and_archive.cpp cpu)
notengine_add_test(bake_cache bake_cache.cpp cpu)
notengine_add_test(sh_probe_grid sh_probe_grid.cpp cpu)

# Tests requiring an OpenGL 4.3 context
notengine_add_test(group group.cpp gl)
notengine_add_test(submesh submesh.cpp gl)
notengine_add_test(seno_gltf seno_gltf.cpp gl)
notengine_add_test(point_shadows point_shadows.cpp gl)
notengine_add_test(auto_exposure auto_exposure.cpp gl)
notengine_add_test(gpu_particle_gl gpu_particle_gl.cpp gl)
notengine_add_test(render_to_texture render_to_texture.cpp gl)

add_custom_target(notengine_tests DEPENDS ${NOTENGINE_TEST_TARGETS})

# Install configuration
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/Install.cmake")
