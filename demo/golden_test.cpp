// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev
//
// Headless golden-image generator and regression verifier for Bistro snapshots.

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>
#include <stb/stb_image.h>
#include <stb/stb_image_write.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include <knot/camera.h>
#include <knot/manager.h>
#include <knot/post.h>
#include <knot/renderer.h>
#include <knot/resources.h>
#include <knot/scene.h>
#include <knot/sh_probe_grid.h>
#include <knot/state.h>
#include <knot/utility/bake_cache.h>
#include <knot/vfs.h>

#if defined(__linux__)
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <dlfcn.h>
#endif

namespace {

struct GoldenConfig {
    std::vector<std::string> specPaths;
    std::string goldenDir = "tests/golden";
    std::string outputDir = "temp/golden_run";
    bool updateGolden = false;
    bool saveDiff = true;
    bool useGlfwFallback = false;
    int warmupFrames = 30;
    int profileFrames = 10;
    double maxRmse = 2.0; // 0..255 scale
};

knot::ToneMapMode parseToneMapMode(const std::string& name) {
    if (name == "ACES")
        return knot::ToneMapMode::ACES;
    if (name == "AgX")
        return knot::ToneMapMode::AgX;
    if (name == "Neutral")
        return knot::ToneMapMode::Neutral;
    if (name == "Reinhard")
        return knot::ToneMapMode::Reinhard;
    if (name == "HableFilmic")
        return knot::ToneMapMode::HableFilmic;
    if (name == "Lottes")
        return knot::ToneMapMode::Lottes;
    if (name == "Uchimura")
        return knot::ToneMapMode::Uchimura;
    if (name == "Linear")
        return knot::ToneMapMode::Linear;
    if (name == "SoftLegacy")
        return knot::ToneMapMode::SoftLegacy;
    return knot::ToneMapMode::ACES;
}

class HeadlessGLContext {
public:
    ~HeadlessGLContext() {
        shutdown();
    }

    bool init(int width, int height, bool preferGlfw) {
#if defined(__linux__)
        if (!preferGlfw && initEGL(width, height)) {
            backendName = eglDeviceUsed ? "EGL (device)" : "EGL (default)";
            return true;
        }
#else
        (void)preferGlfw;
#endif
        if (initGLFW(width, height)) {
            backendName = "GLFW (hidden)";
            return true;
        }
        return false;
    }

    GLADloadfunc getProcAddress() const {
#if defined(__linux__)
        if (usingEGL && eglGetProcAddressFn != nullptr) {
            return reinterpret_cast<GLADloadfunc>(eglGetProcAddressFn);
        }
#endif
        return reinterpret_cast<GLADloadfunc>(glfwGetProcAddress);
    }

    const std::string& getBackendName() const {
        return backendName;
    }

    void shutdown() {
#if defined(__linux__)
        if (usingEGL) {
            if (eglDisplay != EGL_NO_DISPLAY) {
                eglMakeCurrentFn(eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
                if (eglContext != EGL_NO_CONTEXT) {
                    eglDestroyContextFn(eglDisplay, eglContext);
                    eglContext = EGL_NO_CONTEXT;
                }
                if (eglSurface != EGL_NO_SURFACE) {
                    eglDestroySurfaceFn(eglDisplay, eglSurface);
                    eglSurface = EGL_NO_SURFACE;
                }
                eglTerminateFn(eglDisplay);
                eglDisplay = EGL_NO_DISPLAY;
            }
            // Keep libEGL mapped until process exit so Mesa/GL static destructors stay safe.
            usingEGL = false;
        }
#endif
        if (window != nullptr) {
            glfwDestroyWindow(window);
            window = nullptr;
            glfwTerminate();
        }
    }

private:
#if defined(__linux__)
    bool loadEGLFunctions() {
        eglLib = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!eglLib) {
            return false;
        }
        auto load = [this](const char* name) -> void* { return dlsym(eglLib, name); };
        eglGetProcAddressFn = reinterpret_cast<PFNEGLGETPROCADDRESSPROC>(load("eglGetProcAddress"));
        eglGetDisplayFn = reinterpret_cast<PFNEGLGETDISPLAYPROC>(load("eglGetDisplay"));
        eglInitializeFn = reinterpret_cast<PFNEGLINITIALIZEPROC>(load("eglInitialize"));
        eglChooseConfigFn = reinterpret_cast<PFNEGLCHOOSECONFIGPROC>(load("eglChooseConfig"));
        eglCreatePbufferSurfaceFn = reinterpret_cast<PFNEGLCREATEPBUFFERSURFACEPROC>(load("eglCreatePbufferSurface"));
        eglBindAPIFn = reinterpret_cast<PFNEGLBINDAPIPROC>(load("eglBindAPI"));
        eglCreateContextFn = reinterpret_cast<PFNEGLCREATECONTEXTPROC>(load("eglCreateContext"));
        eglMakeCurrentFn = reinterpret_cast<PFNEGLMAKECURRENTPROC>(load("eglMakeCurrent"));
        eglDestroyContextFn = reinterpret_cast<PFNEGLDESTROYCONTEXTPROC>(load("eglDestroyContext"));
        eglDestroySurfaceFn = reinterpret_cast<PFNEGLDESTROYSURFACEPROC>(load("eglDestroySurface"));
        eglTerminateFn = reinterpret_cast<PFNEGLTERMINATEPROC>(load("eglTerminate"));

        return eglGetProcAddressFn && eglGetDisplayFn && eglInitializeFn && eglChooseConfigFn && eglCreatePbufferSurfaceFn && eglBindAPIFn &&
               eglCreateContextFn && eglMakeCurrentFn && eglDestroyContextFn && eglDestroySurfaceFn && eglTerminateFn;
    }

    bool initEGL(int width, int height) {
        if (!loadEGLFunctions()) {
            return false;
        }

        auto queryDevices = reinterpret_cast<PFNEGLQUERYDEVICESEXTPROC>(eglGetProcAddressFn("eglQueryDevicesEXT"));
        auto getPlatformDisplay = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddressFn("eglGetPlatformDisplayEXT"));

        if (queryDevices && getPlatformDisplay) {
            constexpr EGLint kMaxDevices = 8;
            EGLDeviceEXT devices[kMaxDevices]{};
            EGLint numDevices = 0;
            if (queryDevices(kMaxDevices, devices, &numDevices) == EGL_TRUE && numDevices > 0) {
                for (EGLint i = 0; i < numDevices; ++i) {
                    EGLDisplay dpy = getPlatformDisplay(EGL_PLATFORM_DEVICE_EXT, devices[i], nullptr);
                    if (dpy == EGL_NO_DISPLAY) {
                        continue;
                    }
                    EGLint major = 0, minor = 0;
                    if (eglInitializeFn(dpy, &major, &minor) == EGL_TRUE) {
                        eglDisplay = dpy;
                        eglDeviceUsed = true;
                        break;
                    }
                }
            }
        }

        if (eglDisplay == EGL_NO_DISPLAY) {
            EGLDisplay dpy = eglGetDisplayFn(EGL_DEFAULT_DISPLAY);
            EGLint major = 0, minor = 0;
            if (dpy != EGL_NO_DISPLAY && eglInitializeFn(dpy, &major, &minor) == EGL_TRUE) {
                eglDisplay = dpy;
            }
        }

        if (eglDisplay == EGL_NO_DISPLAY || eglBindAPIFn(EGL_OPENGL_API) != EGL_TRUE) {
            shutdown();
            return false;
        }

        const EGLint configAttribs[] = {
            EGL_SURFACE_TYPE,
            EGL_PBUFFER_BIT,
            EGL_RENDERABLE_TYPE,
            EGL_OPENGL_BIT,
            EGL_RED_SIZE,
            8,
            EGL_GREEN_SIZE,
            8,
            EGL_BLUE_SIZE,
            8,
            EGL_ALPHA_SIZE,
            8,
            EGL_DEPTH_SIZE,
            24,
            EGL_NONE,
        };

        EGLConfig config = nullptr;
        EGLint numConfigs = 0;
        if (eglChooseConfigFn(eglDisplay, configAttribs, &config, 1, &numConfigs) != EGL_TRUE || numConfigs < 1) {
            const EGLint surfacelessAttribs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE};
            if (eglChooseConfigFn(eglDisplay, surfacelessAttribs, &config, 1, &numConfigs) != EGL_TRUE || numConfigs < 1) {
                shutdown();
                return false;
            }
        }

        const EGLint contextAttribs[] = {
            EGL_CONTEXT_MAJOR_VERSION,           4,        EGL_CONTEXT_MINOR_VERSION, 3, EGL_CONTEXT_OPENGL_PROFILE_MASK,
            EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE,
        };
        eglContext = eglCreateContextFn(eglDisplay, config, EGL_NO_CONTEXT, contextAttribs);
        if (eglContext == EGL_NO_CONTEXT) {
            shutdown();
            return false;
        }

        const EGLint pbufferAttribs[] = {EGL_WIDTH, std::max(1, width), EGL_HEIGHT, std::max(1, height), EGL_NONE};
        eglSurface = eglCreatePbufferSurfaceFn(eglDisplay, config, pbufferAttribs);
        if (eglSurface != EGL_NO_SURFACE) {
            if (eglMakeCurrentFn(eglDisplay, eglSurface, eglSurface, eglContext) != EGL_TRUE) {
                eglDestroySurfaceFn(eglDisplay, eglSurface);
                eglSurface = EGL_NO_SURFACE;
            }
        }
        if (eglSurface == EGL_NO_SURFACE) {
            if (eglMakeCurrentFn(eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, eglContext) != EGL_TRUE) {
                shutdown();
                return false;
            }
        }

        usingEGL = true;
        return true;
    }

    using PFNEGLGETPROCADDRESSPROC = decltype(&eglGetProcAddress);
    using PFNEGLGETDISPLAYPROC = decltype(&eglGetDisplay);
    using PFNEGLINITIALIZEPROC = decltype(&eglInitialize);
    using PFNEGLCHOOSECONFIGPROC = decltype(&eglChooseConfig);
    using PFNEGLCREATEPBUFFERSURFACEPROC = decltype(&eglCreatePbufferSurface);
    using PFNEGLBINDAPIPROC = decltype(&eglBindAPI);
    using PFNEGLCREATECONTEXTPROC = decltype(&eglCreateContext);
    using PFNEGLMAKECURRENTPROC = decltype(&eglMakeCurrent);
    using PFNEGLDESTROYCONTEXTPROC = decltype(&eglDestroyContext);
    using PFNEGLDESTROYSURFACEPROC = decltype(&eglDestroySurface);
    using PFNEGLTERMINATEPROC = decltype(&eglTerminate);

    void* eglLib = nullptr;
    PFNEGLGETPROCADDRESSPROC eglGetProcAddressFn = nullptr;
    PFNEGLGETDISPLAYPROC eglGetDisplayFn = nullptr;
    PFNEGLINITIALIZEPROC eglInitializeFn = nullptr;
    PFNEGLCHOOSECONFIGPROC eglChooseConfigFn = nullptr;
    PFNEGLCREATEPBUFFERSURFACEPROC eglCreatePbufferSurfaceFn = nullptr;
    PFNEGLBINDAPIPROC eglBindAPIFn = nullptr;
    PFNEGLCREATECONTEXTPROC eglCreateContextFn = nullptr;
    PFNEGLMAKECURRENTPROC eglMakeCurrentFn = nullptr;
    PFNEGLDESTROYCONTEXTPROC eglDestroyContextFn = nullptr;
    PFNEGLDESTROYSURFACEPROC eglDestroySurfaceFn = nullptr;
    PFNEGLTERMINATEPROC eglTerminateFn = nullptr;

    EGLDisplay eglDisplay = EGL_NO_DISPLAY;
    EGLContext eglContext = EGL_NO_CONTEXT;
    EGLSurface eglSurface = EGL_NO_SURFACE;
    bool usingEGL = false;
    bool eglDeviceUsed = false;
#endif

    bool initGLFW(int width, int height) {
        if (!glfwInit()) {
            return false;
        }
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
        glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
        window = glfwCreateWindow(std::max(1, width), std::max(1, height), "Knot Golden Test", nullptr, nullptr);
        if (!window) {
            glfwTerminate();
            return false;
        }
        glfwMakeContextCurrent(window);
        glfwSwapInterval(0);
        return true;
    }

    GLFWwindow* window = nullptr;
    std::string backendName;
};

struct OffscreenTarget {
    GLuint fbo = 0;
    GLuint colorTex = 0;
    GLuint depthRbo = 0;
    int width = 0;
    int height = 0;

    bool resize(int w, int h) {
        if (fbo != 0 && width == w && height == h) {
            return true;
        }
        destroy();
        width = w;
        height = h;

        glGenTextures(1, &colorTex);
        glBindTexture(GL_TEXTURE_2D, colorTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

        glGenRenderbuffers(1, &depthRbo);
        glBindRenderbuffer(GL_RENDERBUFFER, depthRbo);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);

        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colorTex, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depthRbo);
        const bool ok = (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return ok;
    }

    std::vector<std::uint8_t> readRGBTopDown() const {
        std::vector<std::uint8_t> bottomUp(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3u);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, width, height, GL_RGB, GL_UNSIGNED_BYTE, bottomUp.data());
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);

        std::vector<std::uint8_t> topDown(bottomUp.size());
        const std::size_t rowBytes = static_cast<std::size_t>(width) * 3u;
        for (int y = 0; y < height; ++y) {
            std::copy_n(bottomUp.data() + static_cast<std::size_t>(height - 1 - y) * rowBytes, rowBytes,
                        topDown.data() + static_cast<std::size_t>(y) * rowBytes);
        }
        return topDown;
    }

    void destroy() {
        if (fbo) {
            glDeleteFramebuffers(1, &fbo);
            fbo = 0;
        }
        if (depthRbo) {
            glDeleteRenderbuffers(1, &depthRbo);
            depthRbo = 0;
        }
        if (colorTex) {
            glDeleteTextures(1, &colorTex);
            colorTex = 0;
        }
        width = 0;
        height = 0;
    }

    ~OffscreenTarget() {
        destroy();
    }
};

struct CompareResult {
    bool sizeMismatch = false;
    double rmse = 0.0;
    double psnr = 0.0;
    int maxAbsDiff = 0;
    double changedPercent = 0.0;
    std::vector<std::uint8_t> amplifiedDiffRGB;
};

CompareResult compareRGB(const std::vector<std::uint8_t>& ref, int refW, int refH, const std::vector<std::uint8_t>& act, int actW, int actH) {
    CompareResult out;
    if (refW != actW || refH != actH || ref.size() != act.size()) {
        out.sizeMismatch = true;
        return out;
    }

    const std::size_t pixelCount = static_cast<std::size_t>(refW) * static_cast<std::size_t>(refH);
    out.amplifiedDiffRGB.resize(ref.size());

    double sqErrSum = 0.0;
    std::size_t changedPixels = 0;
    for (std::size_t p = 0; p < pixelCount; ++p) {
        const std::size_t base = p * 3u;
        int maxPixelDiff = 0;
        for (std::size_t c = 0; c < 3u; ++c) {
            const int d = std::abs(static_cast<int>(act[base + c]) - static_cast<int>(ref[base + c]));
            sqErrSum += static_cast<double>(d * d);
            maxPixelDiff = std::max(maxPixelDiff, d);
            out.maxAbsDiff = std::max(out.maxAbsDiff, d);
            out.amplifiedDiffRGB[base + c] = static_cast<std::uint8_t>(std::min(255, d * 8));
        }
        if (maxPixelDiff > 2) {
            ++changedPixels;
        }
    }

    const double mse = sqErrSum / static_cast<double>(std::max<std::size_t>(1, ref.size()));
    out.rmse = std::sqrt(mse);
    out.psnr = (mse <= 1e-12) ? 99.99 : (20.0 * std::log10(255.0 / out.rmse));
    out.changedPercent = 100.0 * static_cast<double>(changedPixels) / static_cast<double>(std::max<std::size_t>(1, pixelCount));
    return out;
}

bool loadBistroScene(knot::Scene& scene, const std::string& fbxPath) {
    const auto loadStart = std::chrono::steady_clock::now();
    std::cout << "[Golden] Loading FBX: " << fbxPath << " ...\n";
    if (const auto res = scene.loadFBX(fbxPath); !res) {
        std::cerr << "[Error] Failed to load FBX '" << fbxPath << "': " << res.error().message << '\n';
        return false;
    }

    const std::filesystem::path exteriorPath(fbxPath);
    const std::filesystem::path interiorPath = exteriorPath.parent_path() / "BistroInterior.fbx";
    if (exteriorPath.filename() == "BistroExterior.fbx" && std::filesystem::exists(interiorPath)) {
        std::cout << "[Golden] Loading FBX: " << interiorPath.string() << " ...\n";
        if (const auto res = scene.loadFBX(interiorPath.string()); !res) {
            std::cerr << "[Warning] Failed to load interior FBX: " << res.error().message << '\n';
        }
    }

    // Match bistro_demo.cpp lighting setup 1:1.
    const glm::vec3 sunDir = glm::normalize(glm::vec3(-0.45f, -0.72f, -0.52f));
    const glm::vec3 sunBaseTint(1.0f, 2.15f / 2.4f, 1.75f / 2.4f);
    if (scene.getLightManager().getDirLights().empty()) {
        auto sunLight = std::make_shared<knot::DirLight>(sunDir, glm::vec3(0.05f), sunBaseTint, glm::vec3(1.0f));
        sunLight->intensity = 1.0f;
        (void)scene.getLightManager().registerLight(sunLight);
    } else {
        for (const auto& lightPtr : scene.getLightManager().getLights()) {
            if (auto* dl = dynamic_cast<knot::DirLight*>(lightPtr.get())) {
                dl->rotation = knot::lookRotation(sunDir);
                dl->ambient = glm::vec3(0.05f);
                dl->diffuse = sunBaseTint;
                dl->color = sunBaseTint;
                dl->intensity = 1.0f;
            }
        }
    }

    const bool hadImportedPointLights = !scene.getLightManager().getPointLights().empty();
    for (const auto& lightPtr : scene.getLightManager().getLights()) {
        if (auto* pl = dynamic_cast<knot::PbrPointLight*>(lightPtr.get())) {
            pl->intensity = std::min(pl->intensity, 10.0f);
            pl->radius = 9.0f;
            pl->castsShadow = true;
        }
    }

    int shadowCasters = hadImportedPointLights ? 4 : 0;
    for (const auto& obj : scene.getObjectManager().getObjects()) {
        if (!obj || !obj->model) {
            continue;
        }
        std::string lowerName = obj->getName();
        std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const bool isLantern = lowerName.find("lantern") != std::string::npos;
        const bool isStringLight = lowerName.find("stringlight") != std::string::npos;
        if (!isLantern && !isStringLight) {
            continue;
        }
        glm::vec3 worldCenter = glm::vec3(obj->getWorldMatrix() * glm::vec4(obj->model->boundsCenter, 1.0f));
        if (isLantern) {
            worldCenter.y -= 0.25f;
            auto pl = std::make_shared<knot::PbrPointLight>(worldCenter, glm::vec3(1.0f, 0.72f, 0.38f), 18.0f);
            pl->radius = 14.0f;
            pl->castsShadow = (shadowCasters < 4);
            if (pl->castsShadow) {
                ++shadowCasters;
            }
            (void)scene.getLightManager().registerLight(pl);
        } else {
            worldCenter.y -= 0.3f;
            auto pl = std::make_shared<knot::PbrPointLight>(worldCenter, glm::vec3(1.0f, 0.80f, 0.50f), 12.0f);
            pl->radius = 16.0f;
            pl->castsShadow = false;
            (void)scene.getLightManager().registerLight(pl);
        }
    }

    if (const auto probeRes = scene.setReflectionProbe({2.0f, 4.0f, -15.0f}, {-30.0f, -2.0f, -55.0f}, {35.0f, 22.0f, 25.0f}, 512); !probeRes) {
        std::cerr << "[Warning] Failed to configure reflection probe: " << probeRes.error().message << '\n';
    }

    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - loadStart).count();
    std::cout << "[Golden] Loaded " << scene.getObjectManager().getObjects().size() << " objects in " << std::fixed << std::setprecision(2) << sec
              << "s\n";
    return true;
}

void applySnapshotSettings(knot::Scene& scene, const nlohmann::json& spec, std::string& loadedHdrPath) {
    // Sky HDR
    if (spec.contains("sky") && spec["sky"].contains("hdr_path")) {
        const std::string hdrPath = spec["sky"]["hdr_path"].get<std::string>();
        if (hdrPath != loadedHdrPath && std::filesystem::exists(hdrPath)) {
            if (const auto res = scene.loadHDRMap(hdrPath); res) {
                loadedHdrPath = hdrPath;
            } else {
                std::cerr << "[Warning] Failed to load HDR '" << hdrPath << "': " << res.error().message << '\n';
            }
        }
    }

    // Sun directional light
    if (spec.contains("sun")) {
        const auto& sun = spec["sun"];
        const float elevRad = glm::radians(sun.value("elevation_deg", 46.0f));
        const float azimRad = glm::radians(sun.value("azimuth_deg", -139.0f));
        const float sunIntensity = sun.value("intensity", 1.0f);
        const glm::vec3 toSun(std::cos(elevRad) * std::cos(azimRad), std::sin(elevRad), std::cos(elevRad) * std::sin(azimRad));
        const glm::vec3 lightDir = glm::normalize(-toSun);
        const glm::vec3 sunBaseTint(1.0f, 2.15f / 2.4f, 1.75f / 2.4f);
        const glm::vec3 scaledDiffuse = sunBaseTint * sunIntensity;
        for (const auto& lightPtr : scene.getLightManager().getLights()) {
            if (auto* dl = dynamic_cast<knot::DirLight*>(lightPtr.get())) {
                dl->rotation = knot::lookRotation(lightDir);
                dl->intensity = sunIntensity;
                dl->diffuse = scaledDiffuse;
                dl->color = scaledDiffuse;
            }
        }
    }

    // Camera
    const auto& camJson = spec.at("camera");
    const auto pos = camJson.at("position");
    const float fov = camJson.value("fov", 55.0f);
    const float nearPlane = camJson.value("near", 0.1f);
    const float farPlane = camJson.value("far", 500.0f);
    auto camera =
        std::make_shared<knot::PerspectiveCamera>(glm::vec3(pos[0].get<float>(), pos[1].get<float>(), pos[2].get<float>()), fov, nearPlane, farPlane);
    if (camJson.contains("rotation_wxyz")) {
        const auto q = camJson.at("rotation_wxyz");
        camera->rotation = glm::normalize(glm::quat(q[0].get<float>(), q[1].get<float>(), q[2].get<float>(), q[3].get<float>()));
    } else if (camJson.contains("front")) {
        const auto f = camJson.at("front");
        camera->lookAtTarget(camera->position + glm::vec3(f[0].get<float>(), f[1].get<float>(), f[2].get<float>()));
    }
    scene.setCamera(camera);

    // Runtime settings
    if (spec.contains("runtime_settings")) {
        const auto& j = spec["runtime_settings"];
        auto& rs = knot::runtime_settings;
        rs.shadow = j.value("shadow", rs.shadow);
        rs.csm = j.value("csm", rs.csm);
        rs.pcss = j.value("pcss", rs.pcss);
        rs.pcss_light_size = j.value("pcss_light_size", rs.pcss_light_size);
        rs.pcss_blocker_samples = j.value("pcss_blocker_samples", rs.pcss_blocker_samples);
        rs.pcss_pcf_samples = j.value("pcss_pcf_samples", rs.pcss_pcf_samples);
        rs.shadow_pcf_steps = j.value("shadow_pcf_steps", rs.shadow_pcf_steps);
        rs.ssao = j.value("ssao", rs.ssao);
        rs.ssgi = j.value("ssgi", rs.ssgi);
        rs.ssr = j.value("ssr", rs.ssr);
        rs.ssr_full_resolution = j.value("ssr_full_resolution", rs.ssr_full_resolution);
        rs.refraction = j.value("refraction", rs.refraction);
        rs.height_fog = j.value("height_fog", rs.height_fog);
        rs.volumetric_fog = j.value("volumetric_fog", rs.volumetric_fog);
        rs.volumetric_fog_density = j.value("volumetric_fog_density", rs.volumetric_fog_density);
        rs.volumetric_fog_anisotropy = j.value("volumetric_fog_anisotropy", rs.volumetric_fog_anisotropy);
        rs.volumetric_fog_max_distance = j.value("volumetric_fog_max_distance", rs.volumetric_fog_max_distance);
        rs.volumetric_fog_steps = j.value("volumetric_fog_steps", rs.volumetric_fog_steps);
        rs.atmospheric_scattering = j.value("atmospheric_scattering", rs.atmospheric_scattering);
        rs.skymap = j.value("skymap", rs.skymap);
        rs.reflection_probe = j.value("reflection_probe", rs.reflection_probe);
        rs.reflection_probe_intensity = j.value("reflection_probe_intensity", rs.reflection_probe_intensity);
        rs.sh_probe_grid = j.value("sh_probe_grid", rs.sh_probe_grid);
        rs.sh_probe_grid_intensity = j.value("sh_probe_grid_intensity", rs.sh_probe_grid_intensity);
        rs.sky_ibl_intensity = j.value("sky_ibl_intensity", rs.sky_ibl_intensity);
        rs.ambient = j.value("ambient", rs.ambient);
        rs.auto_exposure = j.value("auto_exposure", rs.auto_exposure);
        rs.exposure = j.value("exposure", rs.exposure);
        rs.exposure_compensation = j.value("exposure_compensation", rs.exposure_compensation);
        rs.tonemap_mode = parseToneMapMode(j.value("tonemap_mode", std::string("ACES")));
        rs.color_grading = j.value("color_grading", rs.color_grading);
        rs.color_grading_contrast = j.value("color_grading_contrast", rs.color_grading_contrast);
        rs.color_grading_temperature = j.value("color_grading_temperature", rs.color_grading_temperature);
        rs.color_grading_saturation = j.value("color_grading_saturation", rs.color_grading_saturation);
        rs.profiling = true;
    }

    // Post-processing passes
    (void)knot::post::disableBloom();
    (void)knot::post::disableGodRays();
    (void)knot::post::disableFxaa();
    (void)knot::post::disableSmaa();
    (void)knot::post::disableVignette();
    (void)knot::post::disableDepthOfField();
    (void)knot::post::disableMotionBlur();
    (void)knot::post::disableLensFlare();

    if (spec.contains("post")) {
        const auto& p = spec["post"];
        if (p.value("bloom", false)) {
            knot::post::BloomOptions opt;
            opt.threshold = p.value("bloom_threshold", 1.8f);
            opt.knee = p.value("bloom_knee", 0.35f);
            opt.intensity = p.value("bloom_intensity", 0.025f);
            opt.filterRadius = p.value("bloom_filter_radius", 0.0025f);
            (void)knot::post::enableBloom(opt);
        }
        if (p.value("god_rays", false))
            (void)knot::post::enableGodRays();
        if (p.value("fxaa", false))
            (void)knot::post::enableFxaa();
        if (p.value("smaa", false))
            (void)knot::post::enableSmaa();
        if (p.value("vignette", false))
            (void)knot::post::enableVignette();
        if (p.value("dof", false)) {
            knot::post::DepthOfFieldOptions opt;
            opt.autoFocus = p.value("dof_auto_focus", true);
            opt.maxBlur = p.value("dof_max_blur", 2.0f);
            opt.focusRange = p.value("dof_focus_range", 12.0f);
            (void)knot::post::enableDepthOfField(opt);
        }
        if (p.value("motion_blur", false))
            (void)knot::post::enableMotionBlur();
        if (p.value("lens_flare", false))
            (void)knot::post::enableLensFlare();
    }
}

GoldenConfig parseArgs(int argc, char** argv) {
    GoldenConfig cfg;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto needValue = [&](const char* flag) -> const char* {
            if (i + 1 >= argc) {
                std::cerr << "[Error] Missing value for " << flag << '\n';
                std::exit(2);
            }
            return argv[++i];
        };
        if (arg == "--spec") {
            cfg.specPaths.emplace_back(needValue("--spec"));
        } else if (arg == "--golden-dir") {
            cfg.goldenDir = needValue("--golden-dir");
        } else if (arg == "--out-dir") {
            cfg.outputDir = needValue("--out-dir");
        } else if (arg == "--update" || arg == "--generate") {
            cfg.updateGolden = true;
        } else if (arg == "--no-diff") {
            cfg.saveDiff = false;
        } else if (arg == "--warmup") {
            cfg.warmupFrames = std::max(1, std::atoi(needValue("--warmup")));
        } else if (arg == "--profile-frames") {
            cfg.profileFrames = std::max(4, std::atoi(needValue("--profile-frames")));
        } else if (arg == "--max-rmse") {
            cfg.maxRmse = std::max(0.0, std::atof(needValue("--max-rmse")));
        } else if (arg == "--glfw") {
            cfg.useGlfwFallback = true;
        } else if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: golden_test [options]\n"
                      << "  --spec <file.json>     Snapshot JSON to render (repeatable; defaults to all *.json in --golden-dir)\n"
                      << "  --golden-dir <dir>     Directory for golden PNGs/specs (default: tests/golden)\n"
                      << "  --out-dir <dir>        Directory for actual/diff PNGs (default: temp/golden_run)\n"
                      << "  --update | --generate  Write rendered image as the golden reference PNG\n"
                      << "  --warmup <n>           Warmup frames before capture (default: 30)\n"
                      << "  --profile-frames <n>   Frames averaged for per-pass CPU/GPU report (default: 10)\n"
                      << "  --max-rmse <val>       Maximum allowed RMSE in [0..255] (default: 2.0)\n"
                      << "  --no-diff              Skip writing *_actual.png and *_diff.png on pass\n"
                      << "  --glfw                 Skip EGL and use hidden GLFW context\n";
            std::exit(0);
        }
    }

    if (cfg.specPaths.empty() && std::filesystem::exists(cfg.goldenDir)) {
        for (const auto& entry : std::filesystem::directory_iterator(cfg.goldenDir)) {
            if (entry.is_regular_file() && entry.path().extension() == ".json") {
                cfg.specPaths.push_back(entry.path().string());
            }
        }
        std::sort(cfg.specPaths.begin(), cfg.specPaths.end());
    }
    return cfg;
}

} // namespace

int main(int argc, char** argv) {
    const GoldenConfig cfg = parseArgs(argc, argv);
    if (cfg.specPaths.empty()) {
        std::cerr << "[Error] No golden spec JSON files found.\n";
        return 2;
    }

    HeadlessGLContext ctx;
    if (!ctx.init(1920, 1080, cfg.useGlfwFallback)) {
        std::cerr << "[Error] Failed to create headless OpenGL 4.3 Core context.\n";
        return 1;
    }

    auto& renderer = knot::Renderer::get();
    if (auto res = renderer.init(ctx.getProcAddress()); !res) {
        std::cerr << "[Error] Renderer::init failed: " << res.error().message << '\n';
        return 1;
    }
    if (auto res = knot::ShaderManager::get().init(); !res) {
        std::cerr << "[Error] ShaderManager::init failed: " << res.error().message << '\n';
        return 1;
    }
    renderer.setProfileAutoLog(false);

    const char* glRenderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    std::cout << "=== Knot Headless Golden Image Test ===\n"
              << "Backend: " << ctx.getBackendName() << '\n'
              << "GPU    : " << (glRenderer ? glRenderer : "Unknown") << '\n'
              << "Mode   : " << (cfg.updateGolden ? "GENERATE / UPDATE" : "VERIFY") << '\n';

    std::filesystem::create_directories(cfg.goldenDir);
    std::filesystem::create_directories(cfg.outputDir);

    int failures = 0;

    {
        knot::Scene scene;
        std::string loadedFbxPath;
        std::string loadedHdrPath;
        bool probeCaptured = false;
        OffscreenTarget target;

        for (const std::string& specPath : cfg.specPaths) {
            std::ifstream in(specPath);
            if (!in) {
                std::cerr << "[Error] Cannot open spec: " << specPath << '\n';
                ++failures;
                continue;
            }
            nlohmann::json spec;
            in >> spec;

            const std::string caseName = std::filesystem::path(specPath).stem().string();
            const std::string fbxPath = spec.value("fbx_path", knot::getSourceRoot() + "assets/Bistro_v5_2/BistroExterior.fbx");
            if (fbxPath != loadedFbxPath) {
                if (!loadBistroScene(scene, fbxPath)) {
                    ++failures;
                    continue;
                }
                loadedFbxPath = fbxPath;
                probeCaptured = false;
            }

            const int width = spec.contains("resolution") ? spec["resolution"].value("width", 1280) : 1280;
            const int height = spec.contains("resolution") ? spec["resolution"].value("height", 720) : 720;
            const float renderScale = spec.contains("resolution") ? spec["resolution"].value("render_scale", 1.0f) : 1.0f;

            if (!target.resize(width, height)) {
                std::cerr << "[Error] Failed to create offscreen target " << width << "x" << height << '\n';
                ++failures;
                continue;
            }

            applySnapshotSettings(scene, spec, loadedHdrPath);
            if (const auto scaleRes = renderer.setRenderScale(renderScale); !scaleRes) {
                std::cerr << "[Warning] Failed to apply render_scale=" << renderScale << ": " << scaleRes.error().message << '\n';
            }

            if (!probeCaptured) {
                if (const auto capRes = renderer.captureReflectionProbe(scene); !capRes) {
                    std::cerr << "[Warning] Reflection probe capture failed: " << capRes.error().message << '\n';
                }
                if (knot::runtime_settings.sh_probe_grid) {
                    auto& vfs = knot::Vfs::get();
                    (void)vfs.mountLocalDir("/cache", knot::getSourceRoot() + ".notengine_cache", knot::VfsAccess::ReadWrite, 100);
                    knot::BakeCache cache(vfs, "/cache");

                    glm::vec3 sceneMin(std::numeric_limits<float>::max());
                    glm::vec3 sceneMax(std::numeric_limits<float>::lowest());
                    bool hasBounds = false;
                    for (const auto& obj : scene.getObjectManager().getObjects()) {
                        if (!obj || !obj->model || obj->model->subMeshes.empty()) {
                            continue;
                        }
                        const glm::mat4 world = obj->getWorldMatrix();
                        const glm::vec3 localMin = obj->model->boundsCenter - glm::vec3(obj->model->boundsRadius);
                        const glm::vec3 localMax = obj->model->boundsCenter + glm::vec3(obj->model->boundsRadius);
                        for (int corner = 0; corner < 8; ++corner) {
                            const glm::vec3 p((corner & 1) ? localMax.x : localMin.x, (corner & 2) ? localMax.y : localMin.y,
                                              (corner & 4) ? localMax.z : localMin.z);
                            const glm::vec3 wp = glm::vec3(world * glm::vec4(p, 1.0f));
                            sceneMin = glm::min(sceneMin, wp);
                            sceneMax = glm::max(sceneMax, wp);
                            hasBounds = true;
                        }
                    }
                    if (!hasBounds) {
                        sceneMin = glm::vec3(-35.0f, -1.0f, -35.0f);
                        sceneMax = glm::vec3(35.0f, 16.0f, 35.0f);
                    } else {
                        sceneMin -= glm::vec3(1.0f);
                        sceneMax += glm::vec3(1.0f);
                    }

                    knot::ShProbeGridConfig shCfg{};
                    shCfg.boundsMin = sceneMin;
                    shCfg.boundsMax = sceneMax;
                    shCfg.dim = glm::ivec3(8, 4, 8);
                    shCfg.captureResolution = 16;
                    shCfg.deadProbeThreshold = 0.25f;
                    shCfg.algoVersion = 1;

                    const knot::BakeKey key = knot::ShProbeGrid::computeCacheKey(shCfg, [&](knot::BakeKeyBuilder& b) {
                        if (spec.contains("sky")) {
                            b.addString("sky", spec["sky"].value("use_day_sky", false) ? "day" : "dusk");
                        }
                        if (spec.contains("sun")) {
                            b.addFloat("sunElev", spec["sun"].value("elevation_deg", 0.0f))
                                .addFloat("sunAzim", spec["sun"].value("azimuth_deg", 0.0f))
                                .addFloat("sunIntensity", spec["sun"].value("intensity", 1.0f));
                        }
                    });

                    bool loaded = false;
                    if (auto cached = knot::ShProbeGrid::loadFromCache(cache, "golden_bistro", key, shCfg.algoVersion)) {
                        if ((*cached)->uploadToGpu()) {
                            scene.setShProbeGrid(*cached);
                            loaded = true;
                            std::cout << "  [SH] Loaded 3D SH probe grid from BakeCache\n";
                        }
                    }
                    if (!loaded) {
                        auto grid = std::make_shared<knot::ShProbeGrid>();
                        if (const auto initRes = grid->init(shCfg); !initRes) {
                            std::cerr << "[Warning] SH probe grid init failed: " << initRes.error().message << '\n';
                        } else if (const auto bakeRes = renderer.bakeShProbeGrid(scene, *grid); !bakeRes) {
                            std::cerr << "[Warning] SH probe grid bake failed: " << bakeRes.error().message << '\n';
                        } else {
                            scene.setShProbeGrid(grid);
                            (void)grid->saveToCache(cache, "golden_bistro", key);
                            std::cout << "  [SH] Baked and cached 3D SH probe grid (" << grid->probes().size() << " probes)\n";
                        }
                    }
                }
                probeCaptured = true;
            }

            const float aspect = static_cast<float>(width) / static_cast<float>(height);
            glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
            glViewport(0, 0, width, height);
            glClearColor(0.06f, 0.08f, 0.12f, 1.0f);

            // Warmup frames (settles auto-exposure, SSR history, shaders, shadow caches).
            for (int f = 0; f < cfg.warmupFrames; ++f) {
                renderer.beginFrame(width, height, 0.016f);
                (void)renderer.renderScene(scene, aspect);
            }
            glFinish();

            // Measure per-pass CPU/GPU stats over profileFrames.
            renderer.resetProfileStats();
            for (int f = 0; f < cfg.profileFrames; ++f) {
                renderer.beginFrame(width, height, 0.016f);
                (void)renderer.renderScene(scene, aspect);
            }
            glFinish();
            for (int d = 0; d < 2; ++d) {
                renderer.beginFrame(width, height, 0.016f);
                (void)renderer.renderScene(scene, aspect);
            }
            glFinish();

            const auto snap = renderer.getProfileSnapshot();
            double totalCpu = 0.0;
            double totalGpu = 0.0;
            std::cout << "\n[" << caseName << "] " << width << "x" << height << " (scale=" << renderScale << "x)\n  Profile:";
            for (const auto& p : snap.passes) {
                if (p.samples > 0 || p.gpuMs > 0.0) {
                    std::cout << " " << p.name << "=" << std::fixed << std::setprecision(2) << p.cpuMs << "/" << p.gpuMs << "ms";
                    totalCpu += p.cpuMs;
                    totalGpu += p.gpuMs;
                }
            }
            std::cout << " | TOTAL cpu=" << totalCpu << "ms gpu=" << totalGpu << "ms\n";

            const std::vector<std::uint8_t> actualRGB = target.readRGBTopDown();
            const std::filesystem::path goldenPngPath = std::filesystem::path(cfg.goldenDir) / (caseName + ".png");

            if (cfg.updateGolden) {
                if (!stbi_write_png(goldenPngPath.string().c_str(), width, height, 3, actualRGB.data(), width * 3)) {
                    std::cerr << "  [FAIL] Failed to write golden PNG: " << goldenPngPath.string() << '\n';
                    ++failures;
                } else {
                    std::cout << "  [UPDATED] Saved golden PNG: " << goldenPngPath.string() << '\n';
                }
                continue;
            }

            if (!std::filesystem::exists(goldenPngPath)) {
                std::cerr << "  [FAIL] Golden PNG not found: " << goldenPngPath.string() << " (run with --update first)\n";
                ++failures;
                continue;
            }

            int refW = 0, refH = 0, refComp = 0;
            unsigned char* refData = stbi_load(goldenPngPath.string().c_str(), &refW, &refH, &refComp, 3);
            if (!refData) {
                std::cerr << "  [FAIL] Failed to load golden PNG: " << goldenPngPath.string() << '\n';
                ++failures;
                continue;
            }
            std::vector<std::uint8_t> refRGB(refData, refData + static_cast<std::size_t>(refW) * static_cast<std::size_t>(refH) * 3u);
            stbi_image_free(refData);

            const CompareResult cmp = compareRGB(refRGB, refW, refH, actualRGB, width, height);
            const bool passed = !cmp.sizeMismatch && (cmp.rmse <= cfg.maxRmse);

            if (cmp.sizeMismatch) {
                std::cerr << "  [FAIL] Resolution mismatch: golden=" << refW << "x" << refH << " actual=" << width << "x" << height << '\n';
                ++failures;
            } else {
                std::cout << "  [" << (passed ? "PASS" : "FAIL") << "] RMSE=" << std::fixed << std::setprecision(4) << cmp.rmse
                          << " (max=" << cfg.maxRmse << "), PSNR=" << std::setprecision(2) << cmp.psnr << " dB"
                          << ", MaxDiff=" << cmp.maxAbsDiff << "/255, Changed(>2)=" << std::setprecision(3) << cmp.changedPercent << "%\n";
                if (!passed) {
                    ++failures;
                }
            }

            if (!passed || cfg.saveDiff) {
                const std::filesystem::path actualPath = std::filesystem::path(cfg.outputDir) / (caseName + "_actual.png");
                stbi_write_png(actualPath.string().c_str(), width, height, 3, actualRGB.data(), width * 3);
                if (!cmp.sizeMismatch) {
                    const std::filesystem::path diffPath = std::filesystem::path(cfg.outputDir) / (caseName + "_diff.png");
                    stbi_write_png(diffPath.string().c_str(), width, height, 3, cmp.amplifiedDiffRGB.data(), width * 3);
                }
            }
        }

        target.destroy();
    } // Destroy scene/models/textures while the GL context is still current.

    knot::TextureManager::get().shutdown();
    knot::ShaderManager::get().shutdown();
    renderer.shutdown();
    ctx.shutdown();

    return failures == 0 ? 0 : 1;
}
