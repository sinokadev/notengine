# Contributing to Not Engine

[한국어 기여 가이드](CONTRIBUTING.ko.md)

## License agreement

By submitting an issue or pull request to this project, you agree that the
content of your submission, including any contribution you provide, is
submitted under the [Apache License, Version 2.0](LICENSE).

Thank you for your interest in contributing to Not Engine. This guide describes the project layout and the workflow expected for changes.

## Project layout

- `include/knot/`: public C++ headers and utility APIs.
- `src/`: engine implementation (C++17).
- `library/`: external or internal library implementations used by the engine.
- `shaders/`: GLSL vertex and fragment shaders embedded during CMake configuration.
- `demo/`: example applications and focused rendering or asset checks.
- `assets/`: sample scenes, models, textures, and audio used by demos.
- `cmake/`, `CMakeLists.txt`, `CMakePresets.json`, and `Makefile`: dependency, build, and install configuration.
- `docs/`: Doxygen and Sphinx documentation.
- `script/`: Blender and Python tools for working with the `.seno` scene format.
- `todo/`: feature proposals and project planning documents.

Not Engine is a code-first engine library. It aims to provide useful high-level engine features while keeping lower-level APIs available to game developers. Keep changes consistent with this approach and avoid adding a large dependency for a small, self-contained feature without explaining the tradeoff.

## Before you start

- For a small bug fix, question, or similarly focused task, use a GitHub issue.
- For a substantial feature or refactor, read the relevant documents in `todo/` first. In particular, review [`todo/2026/11/0001.md`](todo/2026/11/0001.md) for the TODO process, [`todo/2026/11/0002.md`](todo/2026/11/0002.md) for the roadmap and design philosophy, and [`todo/2026/12/0005.en.md`](todo/2026/12/0005.en.md) (Korean: [`todo/2026/12/0005.md`](todo/2026/12/0005.md)) for the method return-type and error-handling conventions.
- If your substantial change has no existing TODO document, propose one before or with the implementation. Follow the format and lifecycle described in `todo/2026/11/0001.md`; TODO documents are numbered, retained, and are not deleted or renumbered. A TODO document submission commit must start with `todo:`.
- Keep the change focused. Check existing APIs and documentation before introducing a new public API or changing behavior.

## Build and check your changes

The repository's Makefile is the standard entry point for formatting and building. Install the prerequisites described in [`README.md`](README.md), including CMake, Ninja, a C/C++ toolchain, GLFW, and OpenAL Soft development files.

From the repository root, run the formatter on every contribution:

```sh
make format
```

Configure and build the release demos with:

```sh
make
```

`make` invokes `cmake --build --preset ninja-release-all`. If the build directory has not been configured yet, run `make setting` first. The Makefile also defines `make docs` for Doxygen documentation.

Run the relevant built demo or tool and exercise the behavior you changed. The `demo/` directory includes focused programs for rendering, audio, scenes, and asset loading; the repository also has Blender exporter tests under `script/blender_seno/tests/`. Choose checks that cover your change, and report commands that could not be run and why. Do not rely on a successful build alone when the change affects runtime behavior.

## Code and documentation

- Follow the formatting produced by `clang-format`; `make format` is required before submitting.
- Follow the method return-type and error-handling conventions described in [`todo/2026/12/0005.en.md`](todo/2026/12/0005.en.md) when adding or modifying APIs.
- Keep public headers under `include/knot/` and implementations under `src/` where appropriate. Add or update API documentation when changing a public interface.
- Keep shader changes in `shaders/` and verify the affected rendering path in a demo when possible.
- Reserve `shaders/post/` for effects that are currently implemented as a single post-processing pass through the public post-process API. Effects that require renderer-internal render targets, custom multi-pass pipelines, or other engine code (for example, bloom's mip chain or the renderer's height-fog pass) belong in `shaders/` alongside the other renderer shaders.
- All demos must use the Apache License, Version 2.0, except `demo/demo.cpp`. (The demo, currently under the Unlicense, will be transitioned to the Apache 2 license in the future.)
- Keep sample assets and their license/source information accurate. Avoid unrelated generated files and build outputs in a contribution.
- Update relevant README or `docs/` material when behavior, setup, or public APIs change.
- Be mindful of portability: the project supports CMake presets for Ninja, Unix Makefiles, and Visual Studio.

## AI-assisted contributions

AI tools are welcome. The contributor is responsible for every submitted change: read and understand AI-generated code, check it for correctness and project fit, then build and run relevant checks yourself. Do not submit code you cannot explain or have not reviewed.

## Commits and pull requests

Please write issues and pull requests in Korean or English.

There is no strict commit-message format. A short message that makes the gist clear, such as whether you added a feature or fixed a bug, is enough. For example, `Add texture filtering option` or `Fix audio device cleanup`. Please keep the `todo:` prefix for commits that add or update TODO documents, as specified by the TODO process.

Open a pull request with a clear summary, motivation, and verification notes. Link related issues or TODO documents, mention any API or behavior changes, and include screenshots or a short recording for visible rendering changes when useful. Keep each pull request focused and call out known limitations.
