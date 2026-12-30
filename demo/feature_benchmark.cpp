// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <knot/camera.h>
#include <knot/manager.h>
#include <knot/particle.h>
#include <knot/renderer.h>
#include <knot/resources.h>
#include <knot/scene.h>
#include <knot/state.h>
#include <knot/texture.h>
#include <knot/utility/mesh_helper.h>

#if defined(__linux__)
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <dlfcn.h>
#endif

namespace {

using Clock = std::chrono::steady_clock;

struct BenchConfig {
    int width = 1280;
    int height = 720;
    int runs = 5;
    int warmupFrames = 15;
    int measureFrames = 60;
    int gridSize = 10; // 10x10 = 100 opaque objects + spheres + ground + translucent panels
    std::string outputPrefix = "benchmark_results";
    std::string filter;
    bool useGlfwFallback = false;
};

struct PassMetric {
    double cpuMs = 0.0;
    double gpuMs = 0.0;
};

struct RunMetric {
    double totalCpuMs = 0.0; // sum of timed pass CPU times
    double totalGpuMs = 0.0; // sum of timed pass GPU times
    double wallMs = 0.0;     // wall-clock ms/frame (including driver calls)
    std::uint32_t gpuFrames = 0;
    std::array<PassMetric, knot::Renderer::kProfilePassCount> passes{};
};

struct StatSummary {
    double avg = 0.0;
    double min = 0.0;
    double max = 0.0;
};

StatSummary summarize(const std::vector<double>& values) {
    if (values.empty()) {
        return {};
    }
    double sum = 0.0;
    double minV = std::numeric_limits<double>::max();
    double maxV = std::numeric_limits<double>::lowest();
    for (double v : values) {
        sum += v;
        minV = std::min(minV, v);
        maxV = std::max(maxV, v);
    }
    return {sum / static_cast<double>(values.size()), minV, maxV};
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
            if (eglLib != nullptr) {
                dlclose(eglLib);
                eglLib = nullptr;
            }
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
        eglQueryStringFn = reinterpret_cast<PFNEGLQUERYSTRINGPROC>(load("eglQueryString"));

        return eglGetProcAddressFn && eglGetDisplayFn && eglInitializeFn && eglChooseConfigFn && eglCreatePbufferSurfaceFn && eglBindAPIFn &&
               eglCreateContextFn && eglMakeCurrentFn && eglDestroyContextFn && eglDestroySurfaceFn && eglTerminateFn;
    }

    bool initEGL(int width, int height) {
        if (!loadEGLFunctions()) {
            return false;
        }

        // Try hardware device display first (works without X11/Wayland).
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

        if (eglDisplay == EGL_NO_DISPLAY) {
            shutdown();
            return false;
        }

        if (eglBindAPIFn(EGL_OPENGL_API) != EGL_TRUE) {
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
            // Try surfaceless config if pbuffer isn't advertised.
            const EGLint surfacelessAttribs[] = {
                EGL_RENDERABLE_TYPE,
                EGL_OPENGL_BIT,
                EGL_NONE,
            };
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

        const EGLint pbufferAttribs[] = {
            EGL_WIDTH, std::max(1, width), EGL_HEIGHT, std::max(1, height), EGL_NONE,
        };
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
    using PFNEGLQUERYSTRINGPROC = decltype(&eglQueryString);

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
    PFNEGLQUERYSTRINGPROC eglQueryStringFn = nullptr;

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
        window = glfwCreateWindow(std::max(1, width), std::max(1, height), "Knot Feature Benchmark", nullptr, nullptr);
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

struct Scenario {
    std::string name;
    std::string description;
    bool moveCamera = false;
    bool moveLights = false;
    bool updateParticles = false;
    bool pointLightsCastShadow = false;
    void (*applySettings)(knot::RuntimeSettings&) = nullptr;
};

void resetAllFeatures(knot::RuntimeSettings& rs) {
    rs.shadow = false;
    rs.csm = false;
    rs.pcss = false;
    rs.pcss_light_size = 0.005f;
    rs.pcss_blocker_samples = 16;
    rs.pcss_pcf_samples = 32;
    rs.shadow_pcf_steps = 1;
    rs.ssao = false;
    rs.ssgi = false;
    rs.ssr = false;
    rs.ssr_full_resolution = false;
    rs.refraction = false;
    rs.height_fog = false;
    rs.volumetric_fog = false;
    rs.atmospheric_scattering = false;
    rs.bloom = false;
    rs.auto_exposure = false;
    rs.color_grading = false;
    rs.ssgi_debug_view = false;
    rs.ssr_debug_view = false;
    rs.skymap = true;
    rs.profiling = true;
}

std::vector<Scenario> buildScenarios() {
    return {
        {
            "baseline",
            "Forward PBR only (no shadows, screen-space, fog, or post FX)",
            false,
            false,
            false,
            false,
            [](knot::RuntimeSettings& rs) { resetAllFeatures(rs); },
        },
        {
            "shadow_dir_static",
            "Directional CSM shadow, static camera (cache-hit path)",
            false,
            false,
            false,
            false,
            [](knot::RuntimeSettings& rs) {
                resetAllFeatures(rs);
                rs.shadow = true;
                rs.csm = true;
            },
        },
        {
            "shadow_dir_moving",
            "Directional CSM shadow, moving camera (cache-miss rebuild)",
            true,
            false,
            false,
            false,
            [](knot::RuntimeSettings& rs) {
                resetAllFeatures(rs);
                rs.shadow = true;
                rs.csm = true;
            },
        },
        {
            "shadow_dir_no_csm",
            "Single directional shadow map (no CSM), moving camera",
            true,
            false,
            false,
            false,
            [](knot::RuntimeSettings& rs) {
                resetAllFeatures(rs);
                rs.shadow = true;
                rs.csm = false;
            },
        },
        {
            "shadow_point_static",
            "Dir CSM + 4 shadow-casting point lights, static (cache-hit)",
            false,
            false,
            false,
            true,
            [](knot::RuntimeSettings& rs) {
                resetAllFeatures(rs);
                rs.shadow = true;
                rs.csm = true;
            },
        },
        {
            "shadow_point_moving",
            "Dir CSM + 4 shadow-casting moving point lights (cache-miss)",
            false,
            true,
            false,
            true,
            [](knot::RuntimeSettings& rs) {
                resetAllFeatures(rs);
                rs.shadow = true;
                rs.csm = true;
            },
        },
        {
            "pcss_16_32",
            "Dir CSM + PCSS (16 blocker / 32 PCF samples), static camera",
            false,
            false,
            false,
            false,
            [](knot::RuntimeSettings& rs) {
                resetAllFeatures(rs);
                rs.shadow = true;
                rs.csm = true;
                rs.pcss = true;
                rs.pcss_blocker_samples = 16;
                rs.pcss_pcf_samples = 32;
            },
        },
        {
            "pcss_32_64",
            "Dir CSM + PCSS (32 blocker / 64 PCF samples), static camera",
            false,
            false,
            false,
            false,
            [](knot::RuntimeSettings& rs) {
                resetAllFeatures(rs);
                rs.shadow = true;
                rs.csm = true;
                rs.pcss = true;
                rs.pcss_blocker_samples = 32;
                rs.pcss_pcf_samples = 64;
            },
        },
        {
            "ssao",
            "PrePass + SSAO",
            false,
            false,
            false,
            false,
            [](knot::RuntimeSettings& rs) {
                resetAllFeatures(rs);
                rs.ssao = true;
            },
        },
        {
            "ssr_half",
            "PrePass + SSR (half resolution)",
            false,
            false,
            false,
            false,
            [](knot::RuntimeSettings& rs) {
                resetAllFeatures(rs);
                rs.ssr = true;
                rs.ssr_full_resolution = false;
            },
        },
        {
            "ssr_full",
            "PrePass + SSR (full resolution)",
            false,
            false,
            false,
            false,
            [](knot::RuntimeSettings& rs) {
                resetAllFeatures(rs);
                rs.ssr = true;
                rs.ssr_full_resolution = true;
            },
        },
        {
            "ssgi",
            "PrePass + SSGI",
            false,
            false,
            false,
            false,
            [](knot::RuntimeSettings& rs) {
                resetAllFeatures(rs);
                rs.ssgi = true;
            },
        },
        {
            "height_fog",
            "PrePass + Height Fog",
            false,
            false,
            false,
            false,
            [](knot::RuntimeSettings& rs) {
                resetAllFeatures(rs);
                rs.height_fog = true;
            },
        },
        {
            "volumetric_fog",
            "Dir CSM + PrePass + Volumetric Fog",
            false,
            false,
            false,
            false,
            [](knot::RuntimeSettings& rs) {
                resetAllFeatures(rs);
                rs.shadow = true;
                rs.csm = true;
                rs.volumetric_fog = true;
            },
        },
        {
            "particles",
            "Forward + 2000 active CPU-simulated billboard particles",
            false,
            false,
            true,
            false,
            [](knot::RuntimeSettings& rs) { resetAllFeatures(rs); },
        },
        {
            "atmospheric_sky",
            "Procedural Rayleigh/Mie atmospheric sky",
            false,
            false,
            false,
            false,
            [](knot::RuntimeSettings& rs) {
                resetAllFeatures(rs);
                rs.atmospheric_scattering = true;
            },
        },
        {
            "all_features",
            "All modern features enabled (moving camera + particles)",
            true,
            false,
            true,
            true,
            [](knot::RuntimeSettings& rs) {
                resetAllFeatures(rs);
                rs.shadow = true;
                rs.csm = true;
                rs.pcss = true;
                rs.pcss_blocker_samples = 16;
                rs.pcss_pcf_samples = 32;
                rs.ssao = true;
                rs.ssr = true;
                rs.ssr_full_resolution = false;
                rs.refraction = true;
                rs.height_fog = true;
                rs.volumetric_fog = true;
                rs.atmospheric_scattering = true;
                rs.auto_exposure = true;
                rs.color_grading = true;
            },
        },
    };
}

std::string isoTimestampNow() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &t);
#else
    gmtime_r(&t, &utc);
#endif
    char buf[64]{};
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return buf;
}

BenchConfig parseArgs(int argc, char** argv) {
    BenchConfig cfg;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto needValue = [&](const char* flag) -> const char* {
            if (i + 1 >= argc) {
                std::cerr << "[Error] Missing value for " << flag << '\n';
                std::exit(2);
            }
            return argv[++i];
        };
        if (arg == "--width") {
            cfg.width = std::max(64, std::atoi(needValue("--width")));
        } else if (arg == "--height") {
            cfg.height = std::max(64, std::atoi(needValue("--height")));
        } else if (arg == "--runs") {
            cfg.runs = std::max(1, std::atoi(needValue("--runs")));
        } else if (arg == "--warmup") {
            cfg.warmupFrames = std::max(0, std::atoi(needValue("--warmup")));
        } else if (arg == "--frames") {
            cfg.measureFrames = std::max(4, std::atoi(needValue("--frames")));
        } else if (arg == "--grid") {
            cfg.gridSize = std::clamp(std::atoi(needValue("--grid")), 2, 32);
        } else if (arg == "--out") {
            cfg.outputPrefix = needValue("--out");
        } else if (arg == "--filter") {
            cfg.filter = needValue("--filter");
        } else if (arg == "--glfw") {
            cfg.useGlfwFallback = true;
        } else if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: feature_benchmark [options]\n"
                      << "  --width <px>     Render width (default: 1280)\n"
                      << "  --height <px>    Render height (default: 720)\n"
                      << "  --runs <n>       Measured runs per scenario (default: 5)\n"
                      << "  --warmup <n>     Warmup frames per run (default: 15)\n"
                      << "  --frames <n>     Measured frames per run (default: 60)\n"
                      << "  --grid <n>       Object grid dimension N (NxN objects, default: 10)\n"
                      << "  --out <prefix>   Output file prefix without extension (default: benchmark_results)\n"
                      << "  --filter <sub >  Run only scenarios whose name contains <sub >\n"
                      << "  --glfw           Skip EGL and use hidden GLFW context\n";
            std::exit(0);
        }
    }
    return cfg;
}

} // namespace

int main(int argc, char** argv) {
    const BenchConfig cfg = parseArgs(argc, argv);

    HeadlessGLContext ctx;
    if (!ctx.init(cfg.width, cfg.height, cfg.useGlfwFallback)) {
        std::cerr << "[Error] Failed to create a headless OpenGL 4.3 Core context (tried EGL and hidden GLFW).\n";
        return 1;
    }

    auto& renderer = knot::Renderer::get();
    if (auto initRes = renderer.init(ctx.getProcAddress()); !initRes) {
        std::cerr << "[Error] Renderer::init failed: " << initRes.error().message << '\n';
        return 1;
    }
    if (auto shaderRes = knot::ShaderManager::get().init(); !shaderRes) {
        std::cerr << "[Error] ShaderManager::init failed: " << shaderRes.error().message << '\n';
        return 1;
    }

    renderer.setProfileAutoLog(false);

    const char* glRenderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const char* glVersion = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    const std::string glRendererStr = glRenderer ? glRenderer : "Unknown";
    const std::string glVersionStr = glVersion ? glVersion : "Unknown";

    // Create an offscreen target FBO so we never touch a missing default framebuffer.
    GLuint outputColorTex = 0;
    GLuint outputDepthRbo = 0;
    GLuint outputFBO = 0;
    glGenTextures(1, &outputColorTex);
    glBindTexture(GL_TEXTURE_2D, outputColorTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, cfg.width, cfg.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glGenRenderbuffers(1, &outputDepthRbo);
    glBindRenderbuffer(GL_RENDERBUFFER, outputDepthRbo);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, cfg.width, cfg.height);

    glGenFramebuffers(1, &outputFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, outputFBO);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, outputColorTex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, outputDepthRbo);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        std::cerr << "[Error] Benchmark output FBO is incomplete.\n";
        return 1;
    }

    // Build a procedural modern PBR test scene with zero external asset dependency.
    knot::Scene scene;
    auto pbrShader = knot::ShaderManager::get().getShader("pbrShader");
    auto cubeMesh = knot::createCube();
    auto sphereMesh = knot::createSphere(24, 16);
    auto groundMesh = knot::createPlane(120.0f, 120.0f);

    // Distinct materials per bucket to avoid unrealistically trivial batching while remaining realistic.
    std::vector<std::shared_ptr<knot::Model>> cubeModels;
    std::vector<std::shared_ptr<knot::Model>> sphereModels;
    for (int m = 0; m < 8; ++m) {
        const float t = static_cast<float>(m) / 7.0f;
        const glm::vec3 color(0.25f + 0.65f * t, 0.35f + 0.45f * (1.0f - t), 0.30f + 0.55f * std::sin(t * 3.14159f));
        auto mat = std::make_shared<knot::PbrMaterial>(pbrShader, color, 0.15f + 0.75f * t, (m % 2 == 0) ? 0.85f : 0.05f, 1.0f);
        cubeModels.push_back(std::make_shared<knot::Model>(cubeMesh, mat));
        sphereModels.push_back(std::make_shared<knot::Model>(sphereMesh, mat));
    }

    auto groundMat = std::make_shared<knot::PbrMaterial>(pbrShader, glm::vec3(0.45f, 0.46f, 0.48f), 0.8f, 0.0f, 1.0f);
    groundMat->doubleSided = true;
    auto groundObj = std::make_shared<knot::Object>(std::make_shared<knot::Model>(groundMesh, groundMat));
    groundObj->position = glm::vec3(0.0f, 0.0f, 0.0f);
    groundObj->rotation = glm::angleAxis(glm::radians(-90.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    scene.getObjectManager().registerObject(groundObj);

    const float spacing = 2.6f;
    const float halfSpan = static_cast<float>(cfg.gridSize - 1) * spacing * 0.5f;
    for (int z = 0; z < cfg.gridSize; ++z) {
        for (int x = 0; x < cfg.gridSize; ++x) {
            const int idx = z * cfg.gridSize + x;
            const auto& model = (idx % 3 == 0) ? sphereModels[idx % sphereModels.size()] : cubeModels[idx % cubeModels.size()];
            auto obj = std::make_shared<knot::Object>(model);
            const float h = 1.0f + static_cast<float>((idx * 7) % 5) * 0.65f;
            obj->position = glm::vec3(x * spacing - halfSpan, h * 0.5f, z * spacing - halfSpan);
            obj->scale = glm::vec3(1.0f, (idx % 3 == 0) ? 1.2f : h, 1.0f);
            scene.getObjectManager().registerObject(obj);
        }
    }

    // Translucent glass panels to exercise alpha pass / refraction.
    auto glassMat = std::make_shared<knot::PbrMaterial>(pbrShader, glm::vec3(0.7f, 0.85f, 0.95f), 0.08f, 0.0f, 1.0f);
    glassMat->opacity = 0.35f;
    glassMat->doubleSided = true;
    auto glassModel = std::make_shared<knot::Model>(cubeMesh, glassMat);
    for (int i = 0; i < 6; ++i) {
        auto obj = std::make_shared<knot::Object>(glassModel);
        obj->position = glm::vec3(-8.0f + i * 3.2f, 2.0f, 4.0f);
        obj->scale = glm::vec3(2.2f, 3.5f, 0.15f);
        scene.getObjectManager().registerObject(obj);
    }

    // Lights.
    auto dirLight = std::make_shared<knot::DirLight>(glm::vec3(-0.35f, -1.0f, -0.45f), glm::vec3(0.08f), glm::vec3(2.2f, 2.1f, 1.95f),
                                                     glm::vec3(2.2f, 2.1f, 1.95f));
    dirLight->intensity = 2.2f;
    scene.getLightManager().registerLight(dirLight);

    std::vector<std::shared_ptr<knot::PbrPointLight>> pointLights;
    std::vector<glm::vec3> baseLightPositions = {
        {-7.0f, 4.0f, -7.0f},
        {7.0f, 4.0f, -7.0f},
        {-7.0f, 4.0f, 7.0f},
        {7.0f, 4.0f, 7.0f},
    };
    const std::array<glm::vec3, 4> lightColors = {{
        {1.0f, 0.65f, 0.45f},
        {0.55f, 0.78f, 1.0f},
        {0.75f, 1.0f, 0.65f},
        {1.0f, 0.85f, 0.55f},
    }};
    for (std::size_t i = 0; i < baseLightPositions.size(); ++i) {
        auto pl = std::make_shared<knot::PbrPointLight>(baseLightPositions[i], lightColors[i], 14.0f);
        pl->radius = 22.0f;
        pl->castsShadow = false;
        scene.getLightManager().registerLight(pl);
        pointLights.push_back(pl);
    }

    // Particle system (enabled only for particle scenarios).
    knot::ParticleSystemSettings particleSettings;
    particleSettings.maxParticles = 2000;
    particleSettings.emissionRate = 900.0f;
    particleSettings.spawnHalfExtents = glm::vec3(14.0f, 1.0f, 14.0f);
    particleSettings.lifetimeRange = glm::vec2(1.5f, 2.5f);
    particleSettings.speedRange = glm::vec2(2.5f, 5.0f);
    particleSettings.direction = glm::vec3(0.0f, -1.0f, 0.0f);
    particleSettings.directionJitter = 0.25f;
    particleSettings.gravity = glm::vec3(0.0f, -2.0f, 0.0f);
    particleSettings.sizeRange = glm::vec2(0.08f, 0.16f);
    particleSettings.color = glm::vec4(0.85f, 0.92f, 1.0f, 0.55f);
    auto particles = std::make_shared<knot::ParticleSystem>(particleSettings);
    particles->setOrigin(glm::vec3(0.0f, 8.0f, 0.0f));
    scene.addParticleSystem(particles);

    auto camera = std::make_shared<knot::PerspectiveCamera>(glm::vec3(0.0f, 10.5f, 22.0f));
    camera->farPlane = 120.0f;
    camera->lookAtTarget(glm::vec3(0.0f, 1.5f, 0.0f));
    scene.setCamera(camera);

    const float aspectRatio = static_cast<float>(cfg.width) / static_cast<float>(cfg.height);

    std::cout << "=== Knot Headless Feature Benchmark ===\n"
              << "Backend   : " << ctx.getBackendName() << '\n'
              << "GPU       : " << glRendererStr << " (" << glVersionStr << ")\n"
              << "Resolution: " << cfg.width << "x" << cfg.height << '\n'
              << "Objects   : " << scene.getObjectManager().getObjects().size() << " (grid " << cfg.gridSize << "x" << cfg.gridSize << ")\n"
              << "Runs      : " << cfg.runs << " (warmup=" << cfg.warmupFrames << ", frames=" << cfg.measureFrames << ")\n\n";

    std::cout << std::left << std::setw(22) << "Scenario" << std::right << std::setw(11) << "CPU avg" << std::setw(11) << "GPU avg" << std::setw(11)
              << "Wall avg" << std::setw(11) << "Shadow C/G" << std::setw(11) << "Fwd C/G" << '\n'
              << std::string(77, '-') << '\n';

    nlohmann::json root;
    root["timestamp"] = isoTimestampNow();
    root["backend"] = ctx.getBackendName();
    root["gpu_renderer"] = glRendererStr;
    root["gl_version"] = glVersionStr;
    root["width"] = cfg.width;
    root["height"] = cfg.height;
    root["runs"] = cfg.runs;
    root["warmup_frames"] = cfg.warmupFrames;
    root["measure_frames"] = cfg.measureFrames;
    root["object_count"] = scene.getObjectManager().getObjects().size();
    root["scenarios"] = nlohmann::json::array();

    const std::string csvPath = cfg.outputPrefix + ".csv";
    const std::string jsonPath = cfg.outputPrefix + ".json";
    std::ofstream csv(csvPath);
    csv << "scenario,pass,cpu_avg_ms,cpu_min_ms,cpu_max_ms,gpu_avg_ms,gpu_min_ms,gpu_max_ms\n";

    const auto scenarios = buildScenarios();
    for (const auto& sc : scenarios) {
        if (!cfg.filter.empty() && sc.name.find(cfg.filter) == std::string::npos) {
            continue;
        }

        if (sc.applySettings) {
            sc.applySettings(knot::runtime_settings);
        }
        for (auto& pl : pointLights) {
            pl->castsShadow = sc.pointLightsCastShadow;
        }
        particles->clear();
        if (sc.updateParticles) {
            // Pre-warm particles so frame 0 already has active billboards.
            for (int i = 0; i < 120; ++i) {
                particles->update(0.016f);
            }
        }

        std::vector<RunMetric> runResults;
        runResults.reserve(static_cast<std::size_t>(cfg.runs));

        for (int run = 0; run < cfg.runs; ++run) {
            auto setDynamicState = [&](int frameIdx) {
                const float angle = sc.moveCamera ? (static_cast<float>(frameIdx) * 0.03f + static_cast<float>(run) * 0.7f) : 0.0f;
                const float radius = 22.0f;
                camera->position = glm::vec3(std::sin(angle) * radius, 10.5f, std::cos(angle) * radius);
                camera->lookAtTarget(glm::vec3(0.0f, 1.5f, 0.0f));

                for (std::size_t i = 0; i < pointLights.size(); ++i) {
                    if (sc.moveLights) {
                        const float t = static_cast<float>(frameIdx) * 0.08f + static_cast<float>(i) * 1.57f;
                        pointLights[i]->position = baseLightPositions[i] + glm::vec3(std::cos(t) * 2.5f, 0.0f, std::sin(t) * 2.5f);
                    } else {
                        pointLights[i]->position = baseLightPositions[i];
                    }
                }

                if (sc.updateParticles) {
                    particles->update(0.016f);
                }
            };

            glBindFramebuffer(GL_FRAMEBUFFER, outputFBO);
            glViewport(0, 0, cfg.width, cfg.height);

            // Warmup frames (not measured).
            for (int f = 0; f < cfg.warmupFrames; ++f) {
                setDynamicState(f);
                renderer.beginFrame(cfg.width, cfg.height, 0.016f);
                (void)renderer.renderScene(scene, aspectRatio);
            }
            glFinish();
            renderer.resetProfileStats();

            // Measured frames.
            const auto wallStart = Clock::now();
            for (int f = 0; f < cfg.measureFrames; ++f) {
                setDynamicState(cfg.warmupFrames + f);
                renderer.beginFrame(cfg.width, cfg.height, 0.016f);
                (void)renderer.renderScene(scene, aspectRatio);
            }
            const auto wallEnd = Clock::now();

            // Drain GPU timer query latency ring buffer (kProfileQueryLatencyFrames = 3).
            glFinish();
            for (int d = 0; d < 2; ++d) {
                setDynamicState(cfg.warmupFrames + cfg.measureFrames + d);
                renderer.beginFrame(cfg.width, cfg.height, 0.016f);
                (void)renderer.renderScene(scene, aspectRatio);
            }
            glFinish();

            const auto snap = renderer.getProfileSnapshot();
            RunMetric metric;
            metric.wallMs = std::chrono::duration<double, std::milli>(wallEnd - wallStart).count() / static_cast<double>(cfg.measureFrames);
            metric.gpuFrames = snap.frames;

            for (std::size_t i = 0; i < knot::Renderer::kProfilePassCount; ++i) {
                metric.passes[i].cpuMs = snap.passes[i].cpuMs;
                metric.passes[i].gpuMs = snap.passes[i].gpuMs;
                metric.totalCpuMs += snap.passes[i].cpuMs;
                metric.totalGpuMs += snap.passes[i].gpuMs;
            }
            runResults.push_back(metric);
        }

        // Aggregate across runs.
        std::vector<double> totalCpuVec, totalGpuVec, wallVec;
        for (const auto& r : runResults) {
            totalCpuVec.push_back(r.totalCpuMs);
            totalGpuVec.push_back(r.totalGpuMs);
            wallVec.push_back(r.wallMs);
        }
        const StatSummary totalCpu = summarize(totalCpuVec);
        const StatSummary totalGpu = summarize(totalGpuVec);
        const StatSummary wall = summarize(wallVec);

        nlohmann::json scJson;
        scJson["name"] = sc.name;
        scJson["description"] = sc.description;
        scJson["total_cpu_ms"] = {{"avg", totalCpu.avg}, {"min", totalCpu.min}, {"max", totalCpu.max}};
        scJson["total_gpu_ms"] = {{"avg", totalGpu.avg}, {"min", totalGpu.min}, {"max", totalGpu.max}};
        scJson["wall_ms"] = {{"avg", wall.avg}, {"min", wall.min}, {"max", wall.max}};
        scJson["runs"] = nlohmann::json::array();
        for (const auto& r : runResults) {
            scJson["runs"].push_back(
                {{"total_cpu_ms", r.totalCpuMs}, {"total_gpu_ms", r.totalGpuMs}, {"wall_ms", r.wallMs}, {"gpu_frames", r.gpuFrames}});
        }

        scJson["passes"] = nlohmann::json::object();
        const auto dummySnap = renderer.getProfileSnapshot();
        double shadowCpuAvg = 0.0, shadowGpuAvg = 0.0;
        double fwdCpuAvg = 0.0, fwdGpuAvg = 0.0;

        for (std::size_t i = 0; i < knot::Renderer::kProfilePassCount; ++i) {
            std::vector<double> pCpu, pGpu;
            for (const auto& r : runResults) {
                pCpu.push_back(r.passes[i].cpuMs);
                pGpu.push_back(r.passes[i].gpuMs);
            }
            const StatSummary cSum = summarize(pCpu);
            const StatSummary gSum = summarize(pGpu);
            const std::string passName = dummySnap.passes[i].name ? dummySnap.passes[i].name : "Unknown";

            if (passName == "Shadow") {
                shadowCpuAvg = cSum.avg;
                shadowGpuAvg = gSum.avg;
            } else if (passName == "Forward") {
                fwdCpuAvg = cSum.avg;
                fwdGpuAvg = gSum.avg;
            }

            if (cSum.max > 0.0 || gSum.max > 0.0) {
                scJson["passes"][passName] = {
                    {"cpu_ms", {{"avg", cSum.avg}, {"min", cSum.min}, {"max", cSum.max}}},
                    {"gpu_ms", {{"avg", gSum.avg}, {"min", gSum.min}, {"max", gSum.max}}},
                };
                csv << sc.name << ',' << passName << ',' << std::fixed << std::setprecision(4) << cSum.avg << ',' << cSum.min << ',' << cSum.max
                    << ',' << gSum.avg << ',' << gSum.min << ',' << gSum.max << '\n';
            }
        }

        csv << sc.name << ",TOTAL," << std::fixed << std::setprecision(4) << totalCpu.avg << ',' << totalCpu.min << ',' << totalCpu.max << ','
            << totalGpu.avg << ',' << totalGpu.min << ',' << totalGpu.max << '\n';

        root["scenarios"].push_back(std::move(scJson));

        std::ostringstream shadowStr, fwdStr;
        shadowStr << std::fixed << std::setprecision(2) << shadowCpuAvg << "/" << shadowGpuAvg;
        fwdStr << std::fixed << std::setprecision(2) << fwdCpuAvg << "/" << fwdGpuAvg;

        std::cout << std::left << std::setw(22) << sc.name << std::right << std::fixed << std::setprecision(2) << std::setw(9) << totalCpu.avg << "ms"
                  << std::setw(9) << totalGpu.avg << "ms" << std::setw(9) << wall.avg << "ms" << std::setw(11) << shadowStr.str() << std::setw(11)
                  << fwdStr.str() << '\n';
    }

    csv.close();
    std::ofstream jsonOut(jsonPath);
    jsonOut << std::setw(2) << root << '\n';
    jsonOut.close();

    glDeleteFramebuffers(1, &outputFBO);
    glDeleteRenderbuffers(1, &outputDepthRbo);
    glDeleteTextures(1, &outputColorTex);

    renderer.shutdown();
    ctx.shutdown();

    std::cout << "\nSaved results to:\n"
              << "  JSON: " << jsonPath << '\n'
              << "  CSV : " << csvPath << '\n';
    return 0;
}
