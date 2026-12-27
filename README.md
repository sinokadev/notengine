# Not Engine Beta

![GitHub commit activity](https://img.shields.io/github/commit-activity/t/sinokadev/notengine) [![GitHub Actions Workflow Status](https://github.com/sinokadev/notengine/actions/workflows/build.yml/badge.svg)](https://github.com/sinokadev/notengine/actions) [![Read the Docs](https://img.shields.io/readthedocs/notengine)](https://notengine.readthedocs.io/en/latest/) ![GitHub Downloads (all assets, all releases)](https://img.shields.io/github/downloads/sinokadev/notengine/total) [![GitHub Pull Requests](https://img.shields.io/github/issues-pr/sinokadev/notengine)](https://github.com/sinokadev/notengine/pulls) [![GitHub License](https://img.shields.io/github/license/sinokadev/notengine)](https://github.com/sinokadev/notengine/blob/main/LICENSE) 

> Everything as code!

A code-first game engine built on OpenGL, empowering you to build everything from scratch with clean, simple code.

**PRs and issues are welcome!**

2026-10-12: Anyway, it works.

<img width="1282" height="749" alt="image" src="/images/reflection_probe.png" /><br>

## Getting Started

- **Docs & Build Guide:** [Read the Docs](https://notengine.readthedocs.io/en/latest/)
- **Example Code:** Check out [`demo/demo.cpp`](https://github.com/sinokadev/notengine/blob/main/demo/demo.cpp) to see how the engine is used.

## Supported Features

### Rendering & Lighting
- Linear HDR rendering pipeline with configurable tone mapping and gamma encoding
- PBR shader with diffuse and specular Image-Based Lighting (IBL)
- Skymap and reflection probes (with HDR/EXR environment map support)
- Directional shadow maps, Cascaded Shadow Maps (CSM), point-light shadow maps, and PCSS
- Screen-Space Ambient Occlusion (SSAO)
- Screen-Space Global Illumination (SSGI)
- Screen-Space Reflections (SSR)
- Transparent objects and transmission/refraction rendering
- Distance and height fog
- GPU instancing and frustum culling

### Post-Processing & Anti-Aliasing
- Bloom
- Screen-space god rays
- Histogram auto exposure (compute shader)
- Vignette
- SMAA, FXAA, and resolution-scale SSAA

### Assets & Scene
- OBJ + MTL material import (albedo, roughness, metallic, normal maps) with submesh support
- glTF model and scene import (meshes, materials, lights, object names)
- Experimental FBX scene import (via `ufbx`)
- Custom Seno (`.seno`) scene format loading
- HDR/EXR texture loading (OpenEXR)

### Engine Systems
- Event system and timer callbacks (with cancellation)
- Camera system (perspective, orthographic, and object tracking with optional follow lag)
- Tween animations
- CPU particle system (instanced billboard rendering with velocity streaks)
- GPU compute particle simulation
- 3D positional audio with EFX reverb environments (OpenAL)
- Debug UI, font rendering, splash scenes, and PNG screenshot capture

## License

This project's source code is licensed under the [Apache License 2.0](LICENSE).

Copyright 2026 SinokaDev

Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.

### Third-Party Libraries

Third-party libraries (e.g., `include/glad`, `include/KHR`) are licensed under their own terms. Please refer to the individual file headers in their respective directories for details.

## Star History

<a href="https://www.star-history.com/?repos=sinokadev%2Fnotengine&type=date&legend=top-left">
 <picture>
   <source media="(prefers-color-scheme: dark)" srcset="https://api.star-history.com/chart?repos=sinokadev/notengine&type=date&theme=dark&legend=top-left&sealed_token=8zWNyxLJDIcZDmt26iDQup4hkwqqKFTk3B4h7SQ5zy_a2ScOp5yboWcm3Ad0ZK_6keAOYbcNYMYg6wJABSGtK7avPjye2IB7HdHTQveh29N1xXwjeZ1_BzkTUBoqN7wmTXuKy24hTpKRecVwiE2SQrLqu4RkcJM7b6GxURYu6Wjmb09hycdMUE59cKZo" />
   <source media="(prefers-color-scheme: light)" srcset="https://api.star-history.com/chart?repos=sinokadev/notengine&type=date&legend=top-left&sealed_token=8zWNyxLJDIcZDmt26iDQup4hkwqqKFTk3B4h7SQ5zy_a2ScOp5yboWcm3Ad0ZK_6keAOYbcNYMYg6wJABSGtK7avPjye2IB7HdHTQveh29N1xXwjeZ1_BzkTUBoqN7wmTXuKy24hTpKRecVwiE2SQrLqu4RkcJM7b6GxURYu6Wjmb09hycdMUE59cKZo" />
   <img alt="Star History Chart" src="https://api.star-history.com/chart?repos=sinokadev/notengine&type=date&legend=top-left&sealed_token=8zWNyxLJDIcZDmt26iDQup4hkwqqKFTk3B4h7SQ5zy_a2ScOp5yboWcm3Ad0ZK_6keAOYbcNYMYg6wJABSGtK7avPjye2IB7HdHTQveh29N1xXwjeZ1_BzkTUBoqN7wmTXuKy24hTpKRecVwiE2SQrLqu4RkcJM7b6GxURYu6Wjmb09hycdMUE59cKZo" />
 </picture>
</a>
