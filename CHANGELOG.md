## 0.2.4 - 2026-12-20

### Added
- Added `include/knot/error.h` with `knot::ErrorCode`, `knot::Error`, `knot::Result<T>`, `knot::VoidResult` (including `VoidResult::exitCode()`), and `knot::make_error()`.
- Added CTest-registered CPU and OpenGL unit test suites covering error contracts, timers, cameras, tracking, CPU/GPU particles, transforms/managers, state/input, mesh/post-processing, FBX loading, point shadows, auto exposure, and glTF/Seno scenes.
- Added EXR HDR image loading support via OpenEXR (`loadHDRMap` / `DaySkyHDRI001A_4K_HDR.exr`).
- Added Cascaded Shadow Maps (CSM) with cascade interpolation and a CSM demo.
- Added Screen-Space Reflections (SSR) and an SSR showcase demo.
- Added optional distance/height fog and god rays in the post-processing pipeline.
- Added single-pass morphological SMAA anti-aliasing (enabled by default), FXAA, resolution-scale SSAA (`EngineConfig::render_scale`, `Renderer::setRenderScale()`), and configurable tone mapping options.
- Added compute-shader histogram auto exposure (`runtime_settings.auto_exposure`) and GPU compute particle simulation (`GpuParticleSystem`).
- Added an experimental temporary FBX scene loader backed by `ufbx` and an Amazon Lumberyard Bistro demo.
- Added camera tracking utilities (`cameraTracking`, `cameraObjectTracking`, `getDirectionFromAngles`) with optional follow lag and a 3rd-person camera tracking demo.
- Added timer cancellation (`cancelTimer`), engine startup callback, and a temporary Colemak mode flag.
- Added HDR map support for reflection probes and a physics demo.
- Added contributing guidelines (`CONTRIBUTING.md`, `CONTRIBUTING.ko.md`) and pre-commit formatting configuration.

### Changed
- Upgraded the C++ standard from C++17 to C++23 and enforced minimum compiler versions (GCC 14, Clang 17, MSVC 19.37) in CMake, CI, and `README.md`.
- Standardized fallible public APIs (`Engine`, `Window`, `Renderer`, `Scene`, `ObjectManager`, `LightManager`, `ShaderManager`, `Audio`, and `knot::post`) on `std::expected` (`Result<T>` / `VoidResult`) instead of `bool`, `int`, or `nullptr`, and changed `Engine::setScene()` to `void`.
- Updated `ObjectManager::registerObject()` to return `ErrorCode::AlreadyExists` for duplicate explicit IDs and `ErrorCode::InvalidArgument` for invalid negative IDs.
- Removed direct `std::cout`/`std::cerr` output from migrated library error paths and updated demos to handle returned `Error` values at the application boundary.
- Split the renderer implementation into modular translation units (`src/renderer/`) and refactored the post-processing pipeline (`post` folder separation), linear HDR bloom, and SSAO/SSGI passes.
- Switched moving camera rotation to use quaternions.
- Separated `EngineConfig` (startup/static config) from `RuntimeSettings` (mutable runtime state) and deprecated `knot::s` (scheduled for removal in 0.3.0).
- Moved engine constants and `directional_shadow_frustum_width` into `state.h` / `EngineSettings`.
- Improved generic glTF material/lighting support, CMake demo build configuration, OpenAL dependency handling, and private header organization.

### Fixed
- Fixed OBJ and glTF importers to validate vertex indices, buffers, and vertex attributes before access.
- Fixed point shadow group lifetime management and timer cancellation during callbacks.
- Fixed PBR shading, PCSS, SSGI, SSAO, SSR, reflection probe, cubemap baker, and shadow rendering issues.
- Fixed pre-release bugs including `version.h` macro substitution, installed CMake package dependency exports, SSAO/SMAA behavior under SSAA scaling, loader GPU texture ownership, DDS decoder bounds checks, tone mapping NaNs, mouse button mapping, and engine/camera/audio edge cases.

## 0.2.3 - 2026-11-20

### Added
- Added a particle system with CPU simulation and instanced billboard rendering.
- Added a rain demo and streak rendering for fast-moving particles.
- Added 3D positional audio and EFX reverb environments through OpenAL.
- Added post-processing and bloom.
- Added experimental SSGI and reflection probes.
- Added PCSS and shadow bias settings.
- Added a runtime shader registry and engine settings state.
- Added splash scenes, loading images, debug UI, and font rendering.
- Added glTF loading for lights and object names.
- Added object groups and improved model handling.
- Added a fixed frame delta setting for reproducible captures.
- Added TODO management rules and roadmap documentation.

### Changed
- Improved resource ownership and related internal structures in scenes and the renderer.
- Changed the shader manager to a singleton.
- Separated asset roots from shader source roots across demos and documentation.
- Updated key input conversion to use GLFW scan codes instead of key codes.
- Removed the unused `seno-editor`.

### Fixed
- Fixed particle streaks to follow world velocity instead of the camera.
- Fixed shadow sampler, PCF, and PCSS rendering issues.
- Fixed out-of-range mesh indices and scene state handling in the Seno and glTF loaders.
- Fixed `lookAt` rotations for straight up and down directions.
- Fixed material texture fallbacks, text rendering, and screenshot key behavior.
- Fixed documentation builds and demo help text.

## 0.2.2 - 2026-10-23

### Added
- Added depth-prepass SSAO with blur and an O-key toggle in the scene renderer.
- Added PCF point-light shadows and improved shadow quality while keeping point-shadow maps at 512 for performance.
- Added a PNG screenshot capture API.
- Added glTF model and scene support, sample assets, group-level transforms, and transparent-material rendering.

### Changed
- Improved PBR shading, roughness-map LOD handling, and renderer performance.
- Simplified build configuration and centralized the version in a single `VERSION` file.

## 0.2.1 - 2026-09-27

### Added
- Added tween animation.

### Changed
- Separated CMake deps file from `CMakeLists.txt` by @choonarine in https://github.com/sinokadev/notengine/pull/5
- Improved overall performance.

### New Contributors
- @choonarine made their first contribution in https://github.com/sinokadev/notengine/pull/5

## 0.2.0 - 2026-09-02
*Not Engine Beta release*

### Added
- Implemented a completely new camera system.

## 0.1.12 - 2026-09-01

### Added
- Added `CMakePresets.json` by @watta0 in https://github.com/sinokadev/notengine/pull/2
- Implemented `audio.h` by @watta0 in https://github.com/sinokadev/notengine/pull/3

### New Contributors
- @watta0 made their first contribution in https://github.com/sinokadev/notengine/pull/2

## 0.1.11 - 2026-08-29

### Added
- Added directional shadow map.

## 0.1.10 - 2026-08-23

### Added
- Added a directional shadow map and scene-camera documentation.
- Added Doxygen documentation and Read the Docs build support.
- Added a Seno hot-reloader and `.mtl` material loading for OBJ models.
- Added a Python USD-to-Seno conversion script.
- Added scene initialization logging and domain information.

### Changed
- Added Seno format versions 3 and 4 with backward compatibility.
- Adjusted render exposure and lighting behavior.
- Updated demo code and removed obsolete test files.

### Fixed
- Fixed the benchmark demo and renderer instance handling.
- Fixed VSync documentation and configuration values.
- Fixed Read the Docs configuration and Doxygen setup.

## 0.1.8.1 - 2026-08-20 (Hotfix)

### Fixed
- Fixed Seno loading so it uses the current format.
- Fixed the benchmark demo.
- Fixed compatibility with Seno format versions.

## 0.1.8 - 2026-08-20

### Added
- Developed scene format and created scene loader.

### Changed
- Applied optimization to disable instancing for single objects.

### Fixed
- Fixed a structural issue arising from Lights and Cameras inheriting from Object.

## 0.1.7.1 - 2026-08-18 (Hotfix)

### Fixed
- Fixed scene camera copying.
- Fixed README documentation.

## 0.1.7 - 2026-08-18

### Added
- Added the `quit` function, an event-based timer, and an option to disable VSync.
- Added a benchmark demo and a timer test demo.

### Changed
- Changed delta time to use `double` and clarified scene camera handling.

### Fixed
- Fixed delta time not being converted to milliseconds.
- Fixed `quit` not terminating the engine and resources not being automatically released on shutdown.

## 0.1.6 - 2026-08-17

### Added
- Added a model structure, instanced rendering, and frustum culling.

### Fixed
- Fixed rendering objects without a model component.

## Alpha 1.5

### Added
- Added SSBO support, skybox rendering, and diffuse image-based lighting (IBL).
- Added render-loop callbacks and user-defined events.
- Added the bread demo, build scripts, installation instructions, and Sphinx/Read the Docs documentation.

### Changed
- Refactored the renderer and embedded shaders into the build with CMake.
- Applied gamma correction and improved skybox/environment rendering.
- Removed the obsolete toolkit demo.
- Added debug assertions for objects missing a material or valid shader.

## Alpha 1.4 - 2026-06-26

### Added
- Added OBJ model loading and sample models.
- Added Phong and PBR shaders, with support for multiple lights.
- Added the event system and a Pong demo.

### Fixed
- Fixed window sizing on scaled displays.

## Alpha 1.3 - 2026-06-18

### Added
- Added a `Scene` type to own scene objects and related state.
- Added the engine's first scene-based demo flow.

### Changed
- Updated the project license and public headers.

## Alpha 1.2 - 2026-06-17

### Added
- Added mouse input and a toolkit demo.

### Changed
- Split the camera declaration and implementation into separate files.
- Added formatter configuration and standardized naming.

## Alpha 1.1 - 2026-06-14

### Added
- Added texture loading and keyboard input helpers based on GLFW scan codes.
- Added the project license and expanded the engine API.

## Alpha 1.0 - 2026-06-11

### Added
- Established the CMake-based C++/OpenGL engine, including its engine, window, renderer, resource, and shader foundations.
- Added basic camera-driven mesh rendering and a rotating-box demo.