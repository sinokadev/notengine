include_guard(GLOBAL)

include(FetchContent)

# Dependency Options

option(
    NOTENGINE_FETCH_DEPENDENCIES
    "Fetch missing dependencies automatically"
    ON
)

## GLFW

find_package(glfw3 CONFIG QUIET)

if(NOT TARGET glfw)
    if(NOT NOTENGINE_FETCH_DEPENDENCIES)
        message(FATAL_ERROR
            "GLFW was not found and NOTENGINE_FETCH_DEPENDENCIES is OFF."
        )
    endif()

    message(STATUS "GLFW not found. Fetching GLFW...")

    ### GLFW build options
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)

    ### Linux backends
    if(UNIX AND NOT APPLE)
        find_package(X11 QUIET)

        find_library(WAYLAND_LIBRARY wayland-client)
        find_program(WAYLAND_SCANNER wayland-scanner)

        if(NOT X11_FOUND)
            set(GLFW_BUILD_X11 OFF CACHE BOOL "" FORCE)
        endif()

        if(NOT WAYLAND_LIBRARY OR NOT WAYLAND_SCANNER)
            set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "" FORCE)
        endif()
    endif()

    FetchContent_Declare(
        glfw
        GIT_REPOSITORY https://github.com/glfw/glfw.git
        GIT_TAG        3.4
        GIT_SHALLOW    TRUE
    )

    FetchContent_MakeAvailable(glfw)
endif()

## GLM

find_package(glm CONFIG QUIET)

if(NOT TARGET glm::glm)
    if(NOT NOTENGINE_FETCH_DEPENDENCIES)
        message(FATAL_ERROR
            "GLM was not found and NOTENGINE_FETCH_DEPENDENCIES is OFF."
        )
    endif()

    message(STATUS "GLM not found. Fetching GLM...")

    set(GLM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GLM_BUILD_INSTALL OFF CACHE BOOL "" FORCE)
    set(GLM_BUILD_LIBRARY OFF CACHE BOOL "" FORCE)

    FetchContent_Declare(
        glm
        GIT_REPOSITORY https://github.com/g-truc/glm.git
        GIT_TAG        1.0.3
        GIT_SHALLOW    TRUE
    )

    FetchContent_MakeAvailable(glm)
endif()

## OpenGL

find_package(OpenGL REQUIRED)

## OpenAL Soft
find_package(OpenAL QUIET)

if(NOT TARGET OpenAL::OpenAL)
    if(NOT NOTENGINE_FETCH_DEPENDENCIES)
        message(FATAL_ERROR
            "OpenAL was not found and NOTENGINE_FETCH_DEPENDENCIES is OFF."
        )
    endif()

    message(STATUS "OpenAL not found. Fetching OpenAL Soft...")

    set(ALSOFT_UTILS OFF CACHE BOOL "" FORCE)
    set(ALSOFT_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(ALSOFT_TESTS OFF CACHE BOOL "" FORCE)
    set(ALSOFT_INSTALL OFF CACHE BOOL "" FORCE)
    set(ALSOFT_INSTALL_CONFIG OFF CACHE BOOL "" FORCE)
    set(ALSOFT_INSTALL_HRTF_DATA OFF CACHE BOOL "" FORCE)
    set(ALSOFT_INSTALL_AMBDEC_PRESETS OFF CACHE BOOL "" FORCE)
    set(ALSOFT_INSTALL_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(ALSOFT_INSTALL_UTILS OFF CACHE BOOL "" FORCE)
    set(ALSOFT_UPDATE_BUILD_VERSION OFF CACHE BOOL "" FORCE)

    FetchContent_Declare(
        openal
        GIT_REPOSITORY https://github.com/kcat/openal-soft.git
        GIT_TAG        1.24.3
        GIT_SHALLOW    TRUE
    )

    FetchContent_MakeAvailable(openal)
endif()

## OpenEXR
find_package(OpenEXR CONFIG QUIET)

if(NOT TARGET OpenEXR::OpenEXR)
    if(NOT NOTENGINE_FETCH_DEPENDENCIES)
        message(FATAL_ERROR
            "OpenEXR was not found and NOTENGINE_FETCH_DEPENDENCIES is OFF."
        )
    endif()

    message(STATUS "OpenEXR not found. Fetching OpenEXR...")

    set(_notengine_had_build_testing FALSE)
    if(DEFINED CACHE{BUILD_TESTING})
        set(_notengine_had_build_testing TRUE)
        set(_notengine_prev_build_testing "${BUILD_TESTING}")
    endif()
    set(_notengine_had_build_shared_libs FALSE)
    if(DEFINED CACHE{BUILD_SHARED_LIBS})
        set(_notengine_had_build_shared_libs TRUE)
        set(_notengine_prev_build_shared_libs "${BUILD_SHARED_LIBS}")
    endif()

    set(OPENEXR_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
    set(OPENEXR_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(OPENEXR_BUILD_PYTHON OFF CACHE BOOL "" FORCE)
    set(OPENEXR_INSTALL OFF CACHE BOOL "" FORCE)
    set(OPENEXR_INSTALL_PKG_CONFIG OFF CACHE BOOL "" FORCE)
    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

    FetchContent_Declare(
        OpenEXR
        GIT_REPOSITORY https://github.com/AcademySoftwareFoundation/openexr.git
        GIT_TAG        v3.3.2
        GIT_SHALLOW    TRUE
    )

    FetchContent_MakeAvailable(OpenEXR)

    if(_notengine_had_build_testing)
        set(BUILD_TESTING "${_notengine_prev_build_testing}" CACHE BOOL "" FORCE)
    else()
        unset(BUILD_TESTING CACHE)
    endif()
    if(_notengine_had_build_shared_libs)
        set(BUILD_SHARED_LIBS "${_notengine_prev_build_shared_libs}" CACHE BOOL "" FORCE)
    else()
        unset(BUILD_SHARED_LIBS CACHE)
    endif()
endif()

## Platform dependencies

if(UNIX AND NOT APPLE)
    find_package(Threads REQUIRED)
endif()

## ufbx (experimental temporary FBX scene loader)
set(NOTENGINE_UFBX_SOURCE_DIR "" CACHE PATH "Path to a local ufbx source directory containing ufbx.c and ufbx.h")
if(NOT TARGET ufbx)
    if(NOTENGINE_UFBX_SOURCE_DIR AND EXISTS "${NOTENGINE_UFBX_SOURCE_DIR}/ufbx.c" AND EXISTS "${NOTENGINE_UFBX_SOURCE_DIR}/ufbx.h")
        set(ufbx_SOURCE_DIR "${NOTENGINE_UFBX_SOURCE_DIR}")
    else()
        find_path(NOTENGINE_UFBX_FOUND_DIR NAMES ufbx.c PATH_SUFFIXES ufbx)
        if(NOTENGINE_UFBX_FOUND_DIR AND EXISTS "${NOTENGINE_UFBX_FOUND_DIR}/ufbx.h")
            set(ufbx_SOURCE_DIR "${NOTENGINE_UFBX_FOUND_DIR}")
        endif()
    endif()

    if(NOT ufbx_SOURCE_DIR)
        if(NOT NOTENGINE_FETCH_DEPENDENCIES)
            message(FATAL_ERROR
                "ufbx was not found and NOTENGINE_FETCH_DEPENDENCIES is OFF. Set NOTENGINE_UFBX_SOURCE_DIR to a directory containing ufbx.c and ufbx.h."
            )
        endif()

        message(STATUS "Fetching ufbx (experimental temporary FBX loader)...")

        FetchContent_Declare(
            ufbx
            GIT_REPOSITORY https://github.com/ufbx/ufbx.git
            GIT_TAG        v0.25.0
            GIT_SHALLOW    TRUE
        )

        FetchContent_MakeAvailable(ufbx)
    endif()
endif()
