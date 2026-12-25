================
Getting Started
================

This document provides instructions for building Not Engine, running the demos
and tests, and configuring project roots for new applications.

.. include:: _includes/wip-warning.inc

--------------------------------
Installation
--------------------------------

Not Engine does not currently provide pre-built binaries, so you must build it
from source.

Requirements
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

- A GPU and driver supporting **OpenGL 4.3 or later**
- **CMake 3.25 or later**
- **Git**
- A **C++23** compiler with ``std::expected`` support:

  - GCC 14 or newer
  - Clang 17 or newer
  - MSVC 19.37 (Visual Studio 2022 17.7) or newer

Building
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. note::

   Not Engine is primarily developed and tested on Linux.
   Operation and stability on Windows are not fully guaranteed.

Linux (Recommended)
--------------------------------

Debian/Ubuntu
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

.. code-block:: bash

   sudo apt update
   sudo apt install cmake ninja-build git build-essential

Fedora
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

.. code-block:: bash

   sudo dnf install cmake ninja-build git @development-tools

Arch Linux
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

.. code-block:: bash

   sudo pacman -Syu
   sudo pacman -S cmake ninja git base-devel

Configure, build, and install the static library using CMake presets:

.. code-block:: bash

   # Configure (Ninja Release)
   cmake --preset ninja-release

   # Build the engine static library
   cmake --build --preset ninja-release-notengine

   # Install (optional)
   sudo cmake --install build/ninja-release

To build and run the demos and tests:

.. code-block:: bash

   # Build all demos (notengine_demos) and tests (notengine_tests)
   cmake --build --preset ninja-release-all

   # Run tests (use -L cpu or -L gl to filter)
   ctest --preset ninja-release

   # Run demos
   ./build/ninja-release/demo
   ./build/ninja-release/scene_render
   ./build/ninja-release/gltf_scene

The ``<preset>-all`` build preset builds ``notengine`` automatically, so you do
not need to build or install the library first when only running demos or tests.

.. tip::

   You can also use Unix Makefiles presets (``make-debug``, ``make-release``),
   Ninja Debug (``ninja-debug``), or Ninja Multi-Config (``ninja-multi``).

.. tip::

   If the build fails on Linux, a graphics development package or X11/Wayland
   window-system dependency is likely missing. Installing ``libglfw3-dev``
   usually pulls in the packages needed to build GLFW on a typical Linux desktop.

Windows
--------------------------------

CMake 3.25+, Git, and Visual Studio 2022 (17.7+) or Visual Studio 2026 with C++
development tools are recommended.

.. code-block:: powershell

   # Configure for Visual Studio 2022 (or vs2026)
   cmake --preset vs2022

   # Build the engine static library in Release mode
   cmake --build --preset vs2022-release-notengine

   # Install (administrator privileges required, optional)
   cmake --install build/vs2022 --config Release

To build and run the demos and tests:

.. code-block:: powershell

   # Build all demos and tests
   cmake --build --preset vs2022-release-all

   # Run tests
   ctest --preset vs2022-release

   # Run demos
   .\build\vs2022\Release\demo.exe
   .\build\vs2022\Release\scene_render.exe
   .\build\vs2022\Release\gltf_model.exe
   .\build\vs2022\Release\gltf_scene.exe
   .\build\vs2022\Release\benchmark.exe

macOS
--------------------------------

.. warning::

   macOS supports OpenGL only up to version 4.1. Not Engine requires OpenGL 4.3
   or later and therefore cannot be used on macOS.

Dependency Management
--------------------------------

During configuration, CMake first attempts to find each supported third-party
dependency with ``find_package()`` (system packages, vcpkg, etc.). Missing
dependencies are downloaded and built automatically via ``FetchContent`` into
``<build-dir>/_deps/``. Git is required when fetching dependencies.

To disable automatic fetching and require pre-installed dependencies:

.. code-block:: bash

   cmake -S . -B build -DNOTENGINE_FETCH_DEPENDENCIES=OFF

CMake Presets Reference
--------------------------------

Configure Presets
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

- ``ninja-debug`` -> ``build/ninja-debug``
- ``ninja-release`` -> ``build/ninja-release``
- ``ninja-multi`` -> ``build/ninja-multi``
- ``make-debug`` -> ``build/make-debug``
- ``make-release`` -> ``build/make-release``
- ``vs2022`` -> ``build/vs2022`` (Visual Studio 2022, x64)
- ``vs2026`` -> ``build/vs2026`` (Visual Studio 2026, x64)

Build Presets
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

- ``<preset>-notengine``: Builds only the ``notengine`` static library
  (e.g., ``ninja-release-notengine``, ``vs2022-release-notengine``).
- ``<preset>-all``: Builds ``notengine_demos`` (all demos under ``demo/``) and
  ``notengine_tests`` (all CPU and GL tests).
- Multi-config presets include the configuration in the build preset name
  (e.g., ``ninja-multi-release-all``, ``vs2022-debug-notengine``).

Test Presets
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

- ``ctest --preset <preset>`` runs the configured test suite with
  ``outputOnFailure`` enabled (e.g., ``ctest --preset ninja-release``).
- Filter tests by label using ``-L cpu`` (no GL context required) or ``-L gl``
  (requires an OpenGL 4.3 context).

--------------------------------
Quick Start
--------------------------------

The easiest way to start a new project with Not Engine is to copy ``demo.cpp``,
which is released under the **Unlicense** (Public Domain) so you can use it as
a zero-boilerplate template.

.. dropdown:: View full code for demo.cpp
   :icon: code

   .. literalinclude:: ../../demo/demo.cpp
      :language: cpp
      :caption: demo/demo.cpp

Source and Engine Roots
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

``NOTENGINE_SOURCE_ROOT`` sets the default game source root (empty defaults to
the process working directory):

.. code-block:: bash

   cmake -S . -B build -DNOTENGINE_SOURCE_ROOT="/path/to/game"

When embedding Not Engine via ``add_subdirectory``, configure both roots
before adding the subdirectory:

.. code-block:: cmake

   set(NOTENGINE_SOURCE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}" CACHE PATH "Game source root")
   set(NOTENGINE_ENGINE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/external/notengine" CACHE PATH "Not Engine source root")
   add_subdirectory(external/notengine)

Both roots can also be overridden at runtime:

.. code-block:: cpp

   std::string imagePath = knot::getSourceRoot() + "assets/image.png";
   knot::setSourceRoot("/path/to/game/");
   knot::setEngineRoot("/path/to/notengine");

Passing an empty string to :cpp:func:`knot::setSourceRoot` resets to the
CMake-configured root (or the process working directory). Scene files can refer
to the source root with ``{sourceRoot}`` (the legacy ``{assetRoot}`` token is
still accepted); relative scene paths resolve from the scene file's directory.

.. note::

   :cpp:func:`knot::getSourceRoot` and :cpp:func:`knot::getEngineRoot` return
   paths with a trailing path separator (usually ``/`` on Linux).
