# AGENTS.md

Rules and commands for coding agents working in **Not Engine**.

## Naming & Environment

- Official name: **Not Engine** (never "Knot" or "Knot Engine" in titles, docs, logs, or new tool/format names).
- `namespace knot` and `include/knot/` exist solely because `not` is a C++ alternative keyword for `!` and cannot be used as a namespace name.
- Requires **C++23** (GCC 14+, Clang 17+, MSVC 19.37+), **CMake 3.25+**, and **OpenGL 4.3+** (macOS is unsupported).
- Primary platform is Linux; keep code portable for Windows (VS2022/VS2026 CI builds).
- Single source of truth for version: `VERSION` (do not bump unless asked).

## Read Before Working

- **`todo/2026/11/0001.md`** — TODO process: substantial features/refactors need `/todo/YYYY/MM/NNNN.md` (4-digit monotonic ID, never deleted or renumbered). Commits adding/editing TODOs must start with `todo:`.
- **`todo/2026/11/0002.md`** — Design philosophy: code-first, editorless library-style engine (high-level convenience with low-level access), Beta phase (enable integrations without forcing heavy deps into core), no scripting VM.
- **`todo/2026/12/0005.md`** — Public API return-type & error-handling contract (`std::expected`).

## Commands

Build via `Makefile` (root):

```sh
make setting          # Configure Ninja Release once (cmake --preset ninja-release)
make                  # Build notengine + all demos + all tests
```

Other targets: `make setting-physics` / `make physics`, `make setting-gui` / `make gui`, `make docs` (Doxygen XML), `make bench`, `make golden`, `make golden-update`.

### Testing (follow `.github/workflows/test.yml` & `build.yml`)

```sh
cmake --build build/ninja-release --target notengine_tests
ctest --test-dir build/ninja-release -LE gl --timeout 60 --output-on-failure

# Headless OpenGL 4.3 tests
LIBGL_ALWAYS_SOFTWARE=1 MESA_GL_VERSION_OVERRIDE=4.3 \
  env -u WAYLAND_DISPLAY xvfb-run -a -s "-screen 0 1280x720x24" \
  ctest --test-dir build/ninja-release -L gl --timeout 60 --output-on-failure
```

- For install / `find_package(notengine)` verification, follow `linux-install-verify` in `.github/workflows/build.yml`.
- For Blender exporter changes, run `script/blender_seno/tests/test_export.py`.
- For runtime/rendering changes, run the relevant demo or `make golden`; never rely on build success alone.
- Unit tests (`tests/*.cpp`) use plain `require(bool, const char*)` — no external test framework. Register with `notengine_add_test(<name> <file>.cpp cpu|gl)` in `CMakeLists.txt`.

## Architecture & Boundaries

- **Public headers**: `include/knot/` (`detail/`, `utility/`); **Implementation**: `src/`.
- **Renderer (`src/renderer/`)**: keep changes inside the matching module (`renderer.cpp`, `_init`, `_draw`, `_shadow`, `_screenspace`, `_postprocess`, `_capture`, `profiler.cpp`).
- **Settings (`include/knot/state.h`)**:
  - `EngineConfig` (`engine_config` / `getEngineConfig()`): startup-only, validated once in `Engine::init()`.
  - `RuntimeSettings` (`runtime_settings`): dynamic per-frame/event options requiring no GPU reallocation. Do not put reallocating options here.
  - Do not use deprecated aliases (`EngineSettings`, `engine_settings`, `s`, `runtime_settings.bloom*`).
- **Shaders (`shaders/`)**: auto-embedded into `GeneratedShaders.h` by basename (avoid name collisions). Reserve `shaders/post/` strictly for single-pass shaders using the public post-processing API; multi-pass / internal shaders belong in `shaders/`.
- **Resource slots**:
  - Texture units `0..4`: materials, `5..19`: engine-reserved, `20..31`: custom material overflow. Prefer `std::shared_ptr<Texture>` over raw `GLuint`.
  - SSBO `binding = 0`: point lights; `10, 11`: default `Skeleton` skinning slots.
- **Extension hooks over core bloat**: do not add heavy deps (physics, GUI, etc.) to the `notengine` static library. Use existing hooks: `IPostProcessPass` / `knot::post::enable*`, `VertexDeformer` (`knotDeformVertex`), `ILoadingScreen` / `DefaultLoadingScreen`, `PhysicsBackend`, `Engine::setRenderLoopCallback()`.
- **Asset path safety**: keep `src/scene_asset_path.h` (`resolveContained()` / `resolveSceneAssetPath()`) checks for scene/asset loading.
- **Shutdown safety**: if `Audio` is initialized standalone or in a demo, call `audio.shutdown()` explicitly before returning from `main()` (avoids OpenAL Soft / PulseAudio crash at exit).
- **SMAA** is enabled by default in `Engine::init()`; **FXAA** is opt-in (`knot::post::enableFxaa()`).

## Code Style & Error Handling

- **Errors (`include/knot/error.h`)**: use `knot::Result<T>` / `knot::VoidResult` with `make_error(ErrorCode::..., "...")`. Do not introduce custom status types like `knot::State`, do not throw for recoverable runtime errors, and do not swallow errors with `std::cerr`/`std::cout` inside library code (return `Error` and log at the app/demo boundary).
  - Return `bool` only for state queries (`is*`, `has*`, `can*`); `void` for infallible idempotent ops (`clear`, `shutdown`, `stop*`); `std::optional<T>` or `T*` (`nullptr`) for normal "not found" lookups.
- **Naming**: `PascalCase` types, `camelCase` functions/vars/members, `snake_case` `EngineConfig`/`RuntimeSettings` fields, `kPascalCase` constants, prefer `enum class`. Use `#pragma once`.
- **Formatting**: **do not format manually.** `.clang-format`, `make format`, and `.pre-commit-config.yaml` handle formatting automatically.
- Keep edits minimal and preserve existing structure and tone.

## Writing Demos (`demo/`)

- **License**: every new demo **must** start with Apache-2.0:
  ```cpp
  // SPDX-License-Identifier: Apache-2.0
  // Copyright 2026 SinokaDev
  ```
  Do **not** copy `demo/demo.cpp`'s `CC0 or Unlicense` header.
- **Structure**: follow `demo/demo.cpp` (`demo/*.cpp` is auto-registered in CMake):
  1. `knot::Engine engine;` → `engine.init(1280, 720, "Not Engine | <Name>", ...)` (return `1` on failure).
  2. Window/runtime/post options (`GLFW_CURSOR_DISABLED`, `setClearColor`, `runtime_settings`, `knot::post::enable*`).
  3. `knot::Scene` → `loadHDRMap`, `ShaderManager::get().getShader("pbrShader")`, objects, lights, `MovingCamera`, `scene.setCamera(...)`.
  4. `engine.setEventCallback`: `std::unordered_map<knot::ScanCode, bool> keyStates`, `ESCAPE` cursor toggle, `MouseMoved` camera rotate, optional timers (`EventType::User`), set `event.handled = true`.
  5. `scene.setUpdateCallback`: `WASD` (+ `Q/E`) movement, animation, `audio.update()` if used.
  6. `engine.setScene(scene); const auto result = engine.run(); audio.shutdown(); /* if used */ return result.exitCode();`
- Resolve paths via `knot::getSourceRoot() + "assets/..."` and `knot::getEngineRoot() + "shaders/..."`.
- Check `Result`/`VoidResult` returns and log errors in the demo boundary.
- External-dep demos go in `demo/physics/` (Jolt) or `demo/gui/` (ImGui).

## Writing Docs (`docs/`)

- Stack: Doxygen (`docs/Doxyfile` → `docs/build/doxygen/xml`) + Sphinx/Breathe (`docs/source/`, `.rst`, **English**).
- Always write **Not Engine** for the engine name (`knot` only for C++ namespace/header paths).
- Document public APIs with Doxygen comments (`/** @brief ... */`) in `include/knot/*.h`, including error contracts for `Result`/`VoidResult` methods.
- Bind API pages in `docs/source/api/*.rst` via Breathe (`.. doxygenclass::`, `.. doxygenstruct::`, `.. doxygenfunction::`, `.. doxygenvariable::`) and register new pages in `docs/source/api/index.rst`.
- In guide pages (`docs/source/engine/*.rst`), use Sphinx `:cpp:*:` / `:doc:` roles, `.. list-table::`, and `.. code-block::`; include `wip-warning.inc` for unfinished docs.
- Keep `custom-shaders.rst` and `post-processing.rst` synced with shader uniforms/units/SSBO slots.
- Run `make docs` after changing public API comments or docs; never commit `docs/build/` or `docs/latex/`.

## Git Hygiene

- Keep commit messages short and clear (Korean or English); prefix TODO-doc commits with `todo:`.
- Do not commit `build/`, `docs/build/`, `temp/`, `imgui.ini`, or unrelated generated artifacts.
