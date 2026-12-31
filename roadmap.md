## Todo

### Versioning
2026-12-08: 버저닝 규칙을 변경합니다. 이젠 릴리즈 이후에 버전을 1버전 올립니다. 릴리즈 직후 커밋부터 모두 다음 버전의 커밋입니다. 또한 패치가 급한 변경사항이 생겼다면 일정을 당겨서 조기 릴리즈 합니다. 이 규칙은 베타에서, 또는 버저닝 규칙이 완벽히 체계화 되기 전까지만 사용합니다.

### Alpha
- [x] 마우스 입력
- [x] 이벤트 시스템
- [x] 씬 만들기
- [x] 포메터 셋팅
- [x] 네이밍 케이스 정리
- [x] OBJ 임포트
- [x] MTL 머티리얼 임포트
- [x] GLTF 임포트 (https://github.com/jkuhlmann/cgltf)
- [x] camera.hpp를 구현과 헤더로 나누기
- [x] 오디오엔진
- [x] 인스턴싱
- [x] 타이머 (특정 시간이나 특정 주기마다 이벤트 자동실행)

### 그래픽스
- [x] 퐁 셰이더 만들기
- [x] 라이트(light) 오브젝트
- [x] PBR 셰이더 만들기
- [x] 스카이박스 구현하기
- [x] IBL Diffuse
- [x] IBL Specular
- [x] Dir Shadow Map
- [x] Point Shadow Map
- [x] Cascaded Shadow Maps - 12월
- [x] PCSS
- [x] Cascaded PCSS
- [x] SSAO
- [ ] 다이나믹 큐브맵
- [x] SSGI
- [x] Reflection Probe
- [ ] Ray Tracing
- [x] Fog - 12월
- [x] 대기 산란 (실험적 기능)
- [ ] Subsurface Scattering
- [x] Volumetric 렌더링/레이마칭 (실험적 기능)
- [x] Post-processing
- [x] Bloom
- [x] Godray

### Anti-Aliasing 및 Temporal Rendering
- [ ] MSAA
- [x] FXAA
- [ ] TAA (Temporal Anti-Aliasing)
- [x] SMAA
- [ ] Motion Vector Buffer
- [ ] Temporal Reprojection
- [ ] Temporal Upscaling
- [ ] FSR Upscaling

### Reflection 및 Lighting
- [x] Screen Space Reflections (SSR)
- [ ] Planar Reflections
- [ ] Area Lights
- [ ] Spot Lights
- [ ] Rectangular Lights
- [ ] Contact Shadows
- [ ] Light Cookies
- [ ] Light Shafts
- [ ] Light Probe Blending
- [ ] Local Volumetric Lighting
- [ ] HDR Rendering Pipeline 개선
- [x] Linear HDR를 투명도 합성과 후처리까지 유지한 뒤 최종 출력에서 톤매핑·감마 인코딩 (Bloom 포함)

### Shadow 기술
- [ ] Variance Shadow Mapping (VSM)
- [ ] Exponential Shadow Mapping (ESM)
- [ ] Contact Hardening Shadows
- [ ] Shadow Cascade Blending
- [ ] Shadow Filtering 개선
- [ ] PCF 최적화
- [ ] GPU 기반 Shadow Culling
- [ ] Virtual Shadow Maps

### Advanced Materials
- [ ] Clearcoat BRDF
- [ ] Sheen BRDF
- [ ] Anisotropic BRDF
- [ ] Thin-Film Iridescence
- [ ] Parallax Mapping
- [ ] Parallax Occlusion Mapping
- [ ] Height Mapping
- [ ] Displacement Mapping
- [ ] Detail Normal Mapping
- [x] glTF tangent handedness를 보존해 미러링 UV의 Normal Map 방향 수정
- [ ] Subsurface Scattering (Screen Space)
- [x] Transmission / Refraction
- [ ] Emissive Materials 개선

### Environment Rendering
- [x] Procedural Sky (실험적 기능)
- [x] Dynamic Sky (실험적 기능)
- [x] Atmospheric Scattering (실험적 기능)
- [ ] Volumetric Clouds
- [x] Height Fog
- [x] Volumetric Fog (실험적 기능)
- [ ] Water Rendering
- [ ] Ocean Simulation
- [ ] Planar Water Reflections
- [ ] Terrain Rendering
- [ ] GPU Grass Rendering
- [ ] Procedural Vegetation

### Post-processing
- [x] Depth of Field (DOF) (실험적 기능)
- [x] Motion Blur (실험적 기능)
- [ ] Chromatic Aberration
- [x] Vignette
- [x] Color Grading (실험적 기능)
- [ ] Film Grain
- [x] Auto Exposure
- [x] HDR Tonemapping 개선
- [x] Lens Flare (실험적 기능)
- [x] Screen Space God Rays
- [ ] Sharpening Filter
- [ ] Depth-based Outline

### Geometry 및 Rendering Optimization
- [ ] GPU Instancing 개선
- [ ] Frustum Culling 개선
- [ ] Occlusion Culling
- [ ] Hierarchical Z-Buffer (Hi-Z)
- [ ] GPU Driven Rendering
- [ ] Indirect Drawing
- [ ] Mesh LOD
- [ ] HLOD
- [ ] Geometry Streaming
- [ ] Meshlet Rendering
- [ ] Virtual Geometry
- [ ] Bindless Textures
- [x] GPU Particle Simulation
- [ ] Compute Shader 기반 렌더링

### Advanced Rendering
- [ ] Deferred Rendering
- [ ] Forward+ Rendering
- [ ] Clustered Shading
- [ ] Tile-based Lighting
- [ ] Depth Prepass 최적화
- [ ] GBuffer 시스템
- [ ] Ray Traced Shadows
- [ ] Ray Traced Reflections
- [ ] Ray Traced Global Illumination
- [ ] Denoising
- [ ] ReSTIR Direct Lighting
- [ ] ReSTIR Global Illumination

### Debugging 및 Graphics Tools
- [ ] Wireframe Rendering
- [ ] Normal Visualization
- [ ] Depth Visualization
- [ ] Roughness Visualization
- [ ] Metallic Visualization
- [ ] Overdraw Visualization
- [ ] Light Complexity Visualization
- [ ] Shadow Map Debugger
- [x] GPU Timing Profiler
- [x] RenderDoc 디버깅 지원

#### 투명한 물체
- [x] 굴절되는 물체 (유리, 물 등)
- [x] 투명/반투명한 오브젝트

#### 파티클
- [x] 파티클 시스템 (CPU 시뮬레이션)
- [x] 고도화된 파티클 시스템 (GPU 시뮬레이션 등)

#### 그래픽스 API
- [ ] sokol-gfx (https://github.com/floooh/sokol)
- [ ] Vulkan

### 기타 엔진 시스템
- [x] EXR 확장자 지원 (TinyEXR 사용) - 12월
- [ ] GUI 시스템
- [x] 빌드시 셰이더를 소스코드에 자동으로 포함하도록 하기(Cmake)
- [x] Seno (ScEne format for NOt engine) 로딩
- [x] 렌더 패스 커스텀 가능하게 하기 (후처리 커스텀 패스 `addPostProcessPass`)
- [ ] 입력 액션 매핑 (Input Action System)
- [ ] 게임패드 / 컨트롤러 지원
- [ ] 입력 상태 구분 (Pressed / Held(방금 누르고 나서 다음 프레임에도 계속 지속중) / Released) (지금 있는 REPEAT은 Held랑 다른 기능)
- [x] Fixed Timestep (`fixedUpdate`)
- [x] Time Scale / 일시정지
- [x] 씬 전환 (Scene Transition) 및 비동기 로딩
- [x] 오브젝트 계층 구조 (단방향 Parent-Child Transform) / 프리팹 (Prefab) (프리팹 미구현)
- [ ] 씬 직렬화 / 역직렬화 (`saveSeno`)
- [ ] 셰이더 핫 리로딩 (및 데이터/리소스 핫 리로딩 내장 검토)
- [ ] 리소스 캐싱 및 참조 카운팅 (정식 `Texture` 클래스 등 소유권 통합)
- [ ] 가상 파일 시스템 (VFS) / 에셋 아카이브 패키징
- [ ] 로깅 시스템 (레벨별 출력, 파일 저장 등)
- [ ] 개발자 콘솔 / 커맨드 시스템 (TCP 등 포트 열어서 외부 입력으로 수신)
- [x] 런타임 메시/버텍스 변형

#### 카메라
- [x] 직교 투영 카메라
- [x] 오브젝트 추적 카메라 - 2026-11-0003

#### 에니메이션
- [x] Bone
- [x] tween 에니메이션
- [x] bone 에니메이션

### 리팩토링
- [ ] resources.h 분리
- [x] Renderer 분리 - 12월
- [ ] 커스텀 셰이더를 더 자유롭게 만들수있도록 수정하기(제공되는 유니폼 목록 정리하고 더 다양한 셰이더를 만들수 있도록 많은 유니폼을 제공)
- [ ] Scene::loadSeno를 리팩토링하기, 하나의 함수가 너무 길어져있음 또한 버전별로 다르게 로딩하는 것 구현
- [x] Audio를 싱글톤으로 만들기
- [x] resource manager(shader manager)를 싱글톤으로 바꾸기
- [ ] API 다듬기 (리턴, 입력값 통일화, 변수 스타일 통일화 등)
- [x] renderer init 분리
- [ ] pbr.frag 매크로 등으로 쪼개기

### 문서화
- [x] API 명세
- [ ] docs 완성
- [x] tween.h 문서화

### 라이브러리
- [x] OpenAL

### 최적화
- [ ] 트랜스폼에 더티플래그 추가해서 위치나 회전, 스케일 바뀔때만 셰도우맵 재연산하도록 하기
- [ ] 정적 셰도우, 동적 셰도우 분리

### 기타 아이디어
- [ ] 엔진 전체에서 하나의 내부 ID에 여러 문자열·정수 식별자를 매핑할 수 있는 통합 식별자 시스템
- [x] 하드코딩된 상수들을 하나의 상태머신 헤더로 묶어서 설정하기 편하게 하기
- [x] Amazon Lumberyard Bistro 렌더링해보기
- [ ] V-Sync 말고 제대로된 FPS 제한 만들기
- [x] Image/Texture 클래스 만들기, 이미지를 파일 경로로 불러오거나 GL 텍스쳐 아이디로 받는 부분들 텍스쳐 클래스 객체 포인터 받도록 수정
- [x] 텍스쳐 생성 함수들 텍스쳐 클래스 생성자같은 곳으로 옮기기
- [x] 텍스쳐 생성을 이미지 파일 외의 코드에서 절차적 생성하는것도 쉽도록 어떤 생성자 함수나 기타등등 만들기
- [x] 자동노출 (화면에 따라서 앰비언트 값 자동으로 조정)

### 0.2.4 릴리즈 점검 후속 과제

#### 임시 수정 / 추후 정식 리팩토링
- [ ] GL 리소스 소유 클래스(`Mesh`, `TextureMaterial`, `AlphaMaterial`, `PbrMaterial`, `Scene`, `Window`, `Engine`)의 정식 Rule of 5(이동 생성자·이동 대입 연산자 및 복사 정책) 구현 (0.2.4에서는 `Mesh`/`TextureMaterial`/`PbrMaterial`/`Scene` 복사 삭제 임시 방어만 적용)
- [x] 모델/씬 로더(OBJ+MTL, glTF, FBX)의 GPU 텍스처 소유권 관리를 `PbrMaterial::setTextureOwners()` 임시 RAII 토큰에서 전용 `Texture` 리소스 클래스로 통합 대체
- [ ] `Renderer::activeScene` raw 포인터 수명 관리 개선 (`Scene::~Scene()`에서 `clearActiveScene()` 호출 임시 방어 → `std::weak_ptr<Scene>` 또는 스크린샷 API에 명시적 `Scene&` 전달로 리팩토링)
- [x] `Window` / `Engine` 복사 방지(`= delete`) 및 `Window::init()` 재호출 시 기존 `GLFWwindow*` 정리 처리
- [ ] `Shaders::Registry` / `embed_shaders_to_header()`가 파일명(basename)만 키로 사용해 사용자 셰이더와 이름 충돌할 수 있는 구조 개선(상대 경로 키 또는 네임스페이스 분리)
- [x] CI 워크플로우에 `cmake --install` + 외부 프로젝트 `find_package(notengine)` 링크 검증 잡 추가

#### Low 우선순위 버그 및 정리 항목
- [x] `smaa.frag`의 `u_MaxSearchSteps` 상한(`16`)과 `SmaaOptions::maxSearchSteps` C++ 문서·클램프(`[1, 32]`) 불일치 통일
- [x] 포인트 라이트 그림자 `farPlane` 최소값 불일치(`renderer_shadow.cpp` vs `pbr.frag`의 `0.2`) 정리 및 `renderer_draw.cpp` `std::sqrt(light->intensity)` 음수 방어
- [x] `Renderer::renderPointShadow()` 용량 2배 확장 시 `GL_MAX_ARRAY_TEXTURE_LAYERS` 초과 방지 클램프 추가
- [x] `Renderer::renderShadowObjects()`에서 `PbrMaterial::doubleSided` 컬링 상태 반영
- [x] CSM 텍셀 스냅(`renderer_shadow.cpp`)을 이동하는 프러스텀 중심 기준이 아닌 월드 공간 기준으로 안정화(카메라 이동 시 그림자 경계 떨림 완화)
- [x] `Renderer::renderPrePass()`에서 albedo 텍스처를 바인딩하지 않는 일반 `Material` 렌더 시 `GL_TEXTURE0` 이전 바인딩 잔류 방지
- [x] 직교 투영(`orthographicProjection`) 시 `ssr.frag`(입사 뷰 벡터 `I`) 및 `height_fog.frag`(배경 레이 방향) 계산 보정
- [x] `PbrMaterial` 생성자 멤버 초기화 순서 경고(`-Wreorder`) 수정 및 `set*Map(0)` 호출 시 fallback 복구 / 자기 대입(`setAlbedoMap(albedoMap)`) 방어
- [x] `loadModelOBJ()`에서 빈 OBJ 파일일 때 `vao == 0` 미준비 `Mesh` 대신 `nullptr` 반환하도록 통일
- [x] `fbx_loader.cpp`의 `fs::exists(filePath)` no-throw 오버로드 사용 및 `!node->visible` 숨김 노드 처리 검토
- [x] `loadEXRTexture()`에서 `width <= 0 || height <= 0` 검증 및 `dw.min.y * width` 64-bit 오프셋 연산 적용
- [x] `Shader::uniformLocation()`에서 무효 셰이더(`!valid || shaderProgram == 0`) 조기 반환 처리
- [x] `ObjectManager::registerObject()`에 동일 `std::shared_ptr<Object>` 중복 자동-ID 등록 방지

### 2027-01 코드베이스 정밀 점검 후속 과제
> 출처: [todo/2027/01/0015.md](todo/2027/01/0015.md)

#### P0 — 크래시 · UB · 보안
- [x] `[P0]` `src/texture.cpp:983-996`: EXR `dataWindow` 64-bit 폭/높이 오버플로 및 최대 크기 상한 검증 추가 ([0015](todo/2027/01/0015.md))
- [x] `[P0]` `src/resources.cpp:40,66-86`: 셰이더 `#include` 경로 탈출(`resolveContained`) 차단 및 `fs::exists`/`current_path`/`absolute` no-throw 전환 ([0015](todo/2027/01/0015.md))
- [ ] `[P0]` `src/bone_tween.cpp:22-43,463`: `readContainedBoneGLTFFile()`의 `resolveContained()` 통합 및 `loadSkinnedFBX()` `fs::exists(path, ec)` no-throw 전환 ([0015](todo/2027/01/0015.md))
- [ ] `[P0]` `src/engine.cpp:427-445,477-482`: `Engine::loadSceneAsync()`의 `targetScene` raw `Scene*` 수명 안전성 강화 (`weak_ptr` 또는 소멸 취소 훅 검토) ([0015](todo/2027/01/0015.md))
- [ ] `[P0]` `src/renderer/renderer_internal.h:112-116`: 변형 셰이더 캐시 키에서 `GLuint` 재사용 버그 방지(단조 증가 고유 ID 또는 `weak_ptr<ShaderSource>`) ([0015](todo/2027/01/0015.md))

#### P1 — 구조 · 유지보수 · 리소스 수명 · 테스트
- [ ] `[P1]` `src/audio.cpp:124-126,235-245`: EFX 리버브 적용 대상을 3D(`spatialized`) 사운드로 제한하거나 2D 적용 옵션 분리 ([0015](todo/2027/01/0015.md))
- [ ] `[P1]` `src/audio.cpp:427-458`: `Audio::load()` 이중 버퍼(스테레오+모노) 메모리 절감 옵션 및 추후 스트리밍 검토 ([0015](todo/2027/01/0015.md))
- [ ] `[P1]` `src/window.cpp:16-18,57-60,74-77`: `Window::init()` 해상도 검증, `loop()` 널 가드, 전역 `glfwTerminate()` 참조 카운트 검토 ([0015](todo/2027/01/0015.md))
- [ ] `[P1]` `src/engine.cpp:114,154-160`: `Engine::init()`에서 사전 설정된 `runtime_settings.frame_rate_mode` 덮어쓰기 수정 ([0015](todo/2027/01/0015.md))
- [ ] `[P1]` `src/loading.cpp:239-243,320-355`: `DefaultLoadingScreen`의 `GL_UNPACK_ALIGNMENT` 및 `glBlendFunc`/`glActiveTexture`/`glClearColor`/`glViewport` 상태 복원 ([0015](todo/2027/01/0015.md))
- [ ] `[P1]` `src/scene.cpp:80-90`, `src/renderer/renderer_capture.cpp:530-535`: `Scene::ReflectionProbe` raw `GLuint`를 `std::shared_ptr<Texture>` 소유권으로 전환 ([0015](todo/2027/01/0015.md))
- [ ] `[P1]` `cmake/Install.cmake:19-23`, `include/sokol/`: 미사용 `include/sokol/` 정리 및 설치 시 비공개 서드파티 헤더 제외 규칙 정비 ([0015](todo/2027/01/0015.md))
- [ ] `[P1]` `src/resources.cpp:23-25,239-251`: `sourceRoot`/`engineRoot` 전역 문자열 스레드 안전성 보호(`shared_mutex` 또는 불변 계약) ([0015](todo/2027/01/0015.md))
- [ ] `[P1]` `tests/`: `Audio` 런타임 기능, `Texture` EXR 경계값, 셰이더 `#include` 탈출 차단, `Window`, `bone_tween` 단위 테스트 추가 ([0015](todo/2027/01/0015.md))
- [ ] `[P1]` (기존 항목 연계) 라이브러리 내부 `std::cerr`/`std::cout` 출력 정리 → 위 `로깅 시스템` 도입 시 일괄 교체 ([0015](todo/2027/01/0015.md))
- [ ] `[P1]` (기존 항목 연계) `src/scene_seno.cpp:35-118,610-614`: `loadSeno()` 내부 `throw` 제어 흐름 제거 → 위 `Scene::loadSeno 리팩토링` 시 `VoidResult` 헬퍼로 전환 ([0015](todo/2027/01/0015.md))

#### P2 — 정리 · 정합성 · 저비용 개선
- [ ] `[P2]` `roadmap.md:177`: EXR 지원 표기를 `TinyEXR`에서 실제 사용 중인 `OpenEXR` v3.3.2로 정정 ([0015](todo/2027/01/0015.md))
- [ ] `[P2]` `src/mesh_helper.cpp:624-636`, `src/fbx_loader.cpp:518-523`: 중복된 경로 포함 검증 로직을 `resolveContained()`로 통합 ([0015](todo/2027/01/0015.md))
- [ ] `[P2]` `src/audio.cpp:544-550`: `Audio::setSourcePosition()`의 미존재 그룹/이름 반환 정책(`{}` vs `NotFound`) 정리 ([0015](todo/2027/01/0015.md))
- [ ] `[P2]` `src/resources.cpp:253`: `ShaderRegistry::registerSource()` 리턴 타입(`bool` → `VoidResult`) 검토 ([0015](todo/2027/01/0015.md))
- [ ] `[P2]` `include/knot/state.h:467,474`: Deprecated 별칭(`EngineSettings`, `engine_settings`) 제거 시점 확정 ([0015](todo/2027/01/0015.md))
- [ ] `[P2]` `src/texture.cpp:956`: `Texture::fromFile()` 실패 시 오류 계약 개선 검토 ([0015](todo/2027/01/0015.md))
- [ ] `[P2]` `src/audio.cpp:335`: 로거 도입 후 `TODO` 주석 제거 ([0015](todo/2027/01/0015.md))
- [ ] `[P2]` `CMakeLists.txt:150-163`, `cmake/Install.cmake:78-84`: 정적 라이브러리용 `OpenEXR::OpenEXR` `INTERFACE` 재노출 의도 주석화 ([0015](todo/2027/01/0015.md))
- [ ] `[P2]` `src/renderer/renderer_internal.h:47-88`: `injectVertexDeformerGLSL()`의 주석/문자열 내 오치환 및 `void main(void)` 미지원 개선 ([0015](todo/2027/01/0015.md))
