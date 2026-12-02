# Contributing to Not Engine

Thank you for your interest in contributing to Not Engine. This guide describes the project layout and the workflow expected for changes.

## Project layout

- `include/knot/`: public C++ headers and utility APIs.
- `src/`: engine implementation (C++17).
- `library/`: C implementations used by the engine.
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
- For a substantial feature or refactor, read the relevant documents in `todo/` first. In particular, review [`todo/2026/11/0001.md`](todo/2026/11/0001.md) for the TODO process and [`todo/2026/11/0002.md`](todo/2026/11/0002.md) for the roadmap and design philosophy.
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
- Keep public headers under `include/knot/` and implementations under `src/` where appropriate. Add or update API documentation when changing a public interface.
- Keep shader changes in `shaders/` and verify the affected rendering path in a demo when possible.
- Keep sample assets and their license/source information accurate. Avoid unrelated generated files and build outputs in a contribution.
- Update relevant README or `docs/` material when behavior, setup, or public APIs change.
- Be mindful of portability: the project supports CMake presets for Ninja, Unix Makefiles, and Visual Studio.

## AI-assisted contributions

AI tools are welcome. The contributor is responsible for every submitted change: read and understand AI-generated code, check it for correctness and project fit, then build and run relevant checks yourself. Do not submit code you cannot explain or have not reviewed.

## Commits and pull requests

There is no required commit-message convention. Write meaningful messages that explain the change; use the `todo:` prefix for commits that add or update TODO documents, as specified by the TODO process.

Open a pull request with a clear summary, motivation, and verification notes. Link related issues or TODO documents, mention any API or behavior changes, and include screenshots or a short recording for visible rendering changes when useful. Keep each pull request focused and call out known limitations.

# Not Engine 기여 가이드

Not Engine에 기여해 주셔서 감사합니다. 이 문서는 프로젝트 구조와 변경 사항을 제출할 때의 작업 방식을 안내합니다.

## 프로젝트 구조

- `include/knot/`: 공개 C++ 헤더와 유틸리티 API
- `src/`: 엔진 구현부 (C++17)
- `library/`: 엔진에서 사용하는 C 구현부
- `shaders/`: CMake 설정 중 임베드되는 GLSL 버텍스 및 프래그먼트 셰이더
- `demo/`: 예제 애플리케이션과 렌더링·에셋 확인용 프로그램
- `assets/`: 데모에서 사용하는 샘플 씬, 모델, 텍스처, 오디오
- `cmake/`, `CMakeLists.txt`, `CMakePresets.json`, `Makefile`: 의존성, 빌드, 설치 설정
- `docs/`: Doxygen 및 Sphinx 문서
- `script/`: `.seno` 씬 형식을 다루는 Blender 및 Python 도구
- `todo/`: 기능 제안과 프로젝트 계획 문서

Not Engine은 코드 중심의 엔진 라이브러리입니다. 유용한 고수준 기능을 제공하면서도 게임 개발자가 저수준 API에 접근할 수 있도록 하는 것을 목표로 합니다. 변경 사항도 이 방향을 따르고, 작고 독립적인 기능에 큰 의존성을 추가할 때는 그 이유와 장단점을 설명해 주세요.

## 작업을 시작하기 전에

- 간단한 버그 수정, 질문, 범위가 작은 작업은 GitHub 이슈를 사용해 주세요.
- 큰 기능 추가나 리팩터링은 먼저 `todo/`의 관련 문서를 읽어 주세요. TODO 작성·관리 방식은 [`todo/2026/11/0001.md`](todo/2026/11/0001.md)를, 로드맵과 설계 철학은 [`todo/2026/11/0002.md`](todo/2026/11/0002.md)를 특히 참고해 주세요.
- 큰 변경에 해당하는 TODO 문서가 없다면 구현 전에 또는 구현과 함께 제안해 주세요. `todo/2026/11/0001.md`의 형식과 절차를 따르며, TODO 문서는 번호를 부여하고 보존합니다. 삭제하거나 번호를 바꾸지 않습니다. TODO 문서를 제출하는 커밋 메시지는 `todo:`로 시작해야 합니다.
- 변경 범위를 좁게 유지해 주세요. 공개 API를 추가하거나 동작을 바꾸기 전에 기존 API와 문서를 확인해 주세요.

## 포맷, 빌드, 실행 확인

포맷과 빌드에는 저장소 루트의 Makefile을 사용합니다. 필요한 CMake, Ninja, C/C++ 컴파일러, GLFW 및 OpenAL Soft 개발 패키지는 [`README.md`](README.md)를 참고해 설치해 주세요.

모든 기여 사항에 대해 저장소 루트에서 포매터를 반드시 실행해 주세요.

```sh
make format
```

릴리스 설정으로 데모 전체를 빌드합니다.

```sh
make
```

`make`는 `cmake --build --preset ninja-release-all`을 실행합니다. 빌드 디렉터리를 아직 설정하지 않았다면 먼저 `make setting`을 실행해 주세요. Doxygen 문서는 `make docs`로 생성할 수 있습니다.

변경한 기능과 관련된 데모나 도구를 실제로 실행해 동작을 확인해 주세요. `demo/`에는 렌더링, 오디오, 씬, 에셋 로딩 등을 확인하는 프로그램이 있습니다. Blender 익스포터 테스트는 `script/blender_seno/tests/`에 있습니다. 변경 범위에 맞는 확인 방법을 선택하고, 실행하지 못한 명령이 있다면 이유와 함께 PR에 적어 주세요. 런타임 동작을 바꾼 경우 빌드 성공만으로 확인을 마치지 마세요.

## 코드와 문서

- `clang-format` 결과를 따르고 제출 전에 반드시 `make format`을 실행해 주세요.
- 공개 헤더는 적절한 경우 `include/knot/`에, 구현부는 `src/`에 둡니다. 공개 인터페이스를 바꾸면 API 문서도 갱신해 주세요.
- 셰이더 변경은 `shaders/`에 반영하고, 가능하면 관련 데모에서 렌더링 경로를 확인해 주세요.
- 샘플 에셋과 라이선스·출처 정보를 정확하게 유지해 주세요. 무관한 생성 파일이나 빌드 결과물은 기여에 포함하지 마세요.
- 동작, 설치 방법, 공개 API가 바뀌면 관련 README나 `docs/` 문서를 갱신해 주세요.
- 프로젝트는 Ninja, Unix Makefiles, Visual Studio용 CMake 프리셋을 제공하므로 이식성을 고려해 주세요.

## AI 사용

AI 도구를 사용해도 좋습니다. 제출한 변경 사항에 대한 책임은 기여자에게 있습니다. AI가 만든 코드를 직접 읽고 이해한 뒤, 정확성과 프로젝트 방향에 맞는지 확인하고 빌드 및 관련 동작을 직접 점검해 주세요. 이해하거나 검토하지 않은 코드는 제출하지 마세요.

## 커밋과 PR

커밋 메시지 형식은 정해져 있지 않습니다. 다만 무엇이 바뀌었는지 알 수 있도록 의미 있게 작성해 주세요. TODO 절차에 따라 TODO 문서를 추가하거나 수정하는 커밋에는 `todo:` 접두사를 사용해야 합니다.

PR에는 변경 내용, 이유, 확인 방법을 명확히 적어 주세요. 관련 이슈나 TODO 문서를 연결하고, 공개 API 또는 동작 변경을 알려 주세요. 렌더링 결과처럼 눈에 보이는 변경은 도움이 되는 경우 스크린샷이나 짧은 영상도 첨부해 주세요. PR 범위를 집중시키고 알려진 제한 사항도 함께 적어 주세요.
