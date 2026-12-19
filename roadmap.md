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
- [ ] 대기 산란
- [ ] Subsurface Scattering
- [ ] Volumetric 렌더링/레이마칭
- [x] Post-processing
- [x] Bloom
- [ ] Godray

### Anti-Aliasing 및 Temporal Rendering
- [ ] MSAA
- [x] FXAA
- [ ] TAA (Temporal Anti-Aliasing)
- [ ] SMAA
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
- [ ] glTF tangent handedness를 보존해 미러링 UV의 Normal Map 방향 수정
- [ ] Subsurface Scattering (Screen Space)
- [ ] Transmission / Refraction
- [ ] Emissive Materials 개선

### Environment Rendering
- [ ] Procedural Sky
- [ ] Dynamic Sky
- [ ] Atmospheric Scattering
- [ ] Volumetric Clouds
- [ ] Height Fog
- [ ] Volumetric Fog
- [ ] Water Rendering
- [ ] Ocean Simulation
- [ ] Planar Water Reflections
- [ ] Terrain Rendering
- [ ] GPU Grass Rendering
- [ ] Procedural Vegetation

### Post-processing
- [ ] Depth of Field (DOF)
- [ ] Motion Blur
- [ ] Chromatic Aberration
- [ ] Vignette
- [ ] Color Grading
- [ ] Film Grain
- [ ] Auto Exposure
- [ ] HDR Tonemapping 개선
- [ ] Lens Flare
- [ ] Screen Space God Rays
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
- [ ] GPU Particle Simulation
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
- [ ] GPU Timing Profiler
- [ ] RenderDoc 디버깅 지원

#### 투명한 물체
- [ ] 굴절되는 물체 (유리, 물 등)
- [x] 투명/반투명한 오브젝트

#### 파티클
- [x] 파티클 시스템 (CPU 시뮬레이션)
- [ ] 고도화된 파티클 시스템 (GPU 시뮬레이션 등)

#### 그래픽스 API
- [ ] sokol-gfx (https://github.com/floooh/sokol)
- [ ] Vulkan

### 기타 엔진 시스템
- [ ] EXR 확장자 지원 (TinyEXR 사용) - 12월
- [ ] GUI 시스템
- [x] 빌드시 셰이더를 소스코드에 자동으로 포함하도록 하기(Cmake)
- [x] Seno (ScEne format for NOt engine) 로딩
- [ ] 렌더 패스 커스텀 가능하게 하기

#### 카메라
- [x] 직교 투영 카메라
- [x] 오브젝트 추적 카메라 - 2026-11-0003

#### 에니메이션
- [ ] Bone
- [x] tween 에니메이션
- [ ] bone 에니메이션

### 리팩토링
- [ ] resources.h 분리
- [ ] Renderer 분리 - 12월
- [ ] 커스텀 셰이더를 더 자유롭게 만들수있도록 수정하기(제공되는 유니폼 목록 정리하고 더 다양한 셰이더를 만들수 있도록 많은 유니폼을 제공)
- [ ] Scene::loadSeno를 리팩토링하기, 하나의 함수가 너무 길어져있음 또한 버전별로 다르게 로딩하는 것 구현
- [x] Audio를 싱글톤으로 만들기
- [x] resource manager(shader manager)를 싱글톤으로 바꾸기
- [ ] API 다듬기 (리턴, 입력값 통일화, 변수 스타일 통일화 등)
- [ ] renderer init 분리
- [ ] pbr.frag 매크로 등으로 쪼개기

### 문서화
- [x] API 명세
- [ ] docs 완성
- [x] tween.h 문서화

### 라이브러리
- [x] OpenAL

### 최적화
- [ ] 트랜스폼에 더티플래그 추가해서 위치나 회전, 스케일 바뀔때만 셰도우맵 재연산하도록 하기

### 기타 아이디어
- [ ] 엔진 전체에서 하나의 내부 ID에 여러 문자열·정수 식별자를 매핑할 수 있는 통합 식별자 시스템
- [x] 하드코딩된 상수들을 하나의 상태머신 헤더로 묶어서 설정하기 편하게 하기
- [ ] Amazon Lumberyard Bistro 렌더링해보기
- [ ] V-Sync 말고 제대로된 FPS 제한 만들기
- [ ] Image/Texture 클래스 만들기, 이미지를 파일 경로로 불러오거나 GL 텍스쳐 아이디로 받는 부분들 텍스쳐 클래스 객체 포인터 받도록 수정
- [ ] 텍스쳐 생성 함수들 텍스쳐 클래스 생성자같은 곳으로 옮기기
- [ ] 텍스쳐 생성을 이미지 파일 외의 코드에서 절차적 생성하는것도 쉽도록 어떤 생성자 함수나 기타등등 만들기
- [ ] 자동노출 (화면에 따라서 앰비언트 값 자동으로 조정)

### 계획되지 않음
