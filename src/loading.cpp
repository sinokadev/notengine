#include <knot/loading.h>

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <stb/stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <knot/utility/debug_ui.h>

#include "loading_image.h"

namespace knot {

namespace renderer_detail {
bool isRendererContextAlive();
}

namespace {

bool hasGLContext() {
    return glfwGetCurrentContext() != nullptr || renderer_detail::isRendererContextAlive();
}

GLuint compileStage(GLenum type, const char* source) {
    const GLuint shader = glCreateShader(type);
    if (shader == 0) {
        return 0;
    }
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok != GL_TRUE) {
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint linkProgram(const char* vertSrc, const char* fragSrc) {
    const GLuint vs = compileStage(GL_VERTEX_SHADER, vertSrc);
    const GLuint fs = compileStage(GL_FRAGMENT_SHADER, fragSrc);
    if (vs == 0 || fs == 0) {
        if (vs)
            glDeleteShader(vs);
        if (fs)
            glDeleteShader(fs);
        return 0;
    }
    const GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint ok = GL_FALSE;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (ok != GL_TRUE) {
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

class CallbackLoadingScreen final : public ILoadingScreen {
public:
    explicit CallbackLoadingScreen(LoadingScreenCallback cb) : callback(std::move(cb)) {
    }

    void render(const LoadingProgress& progress, int framebufferWidth, int framebufferHeight) override {
        if (callback) {
            callback(progress, framebufferWidth, framebufferHeight);
        }
    }

private:
    LoadingScreenCallback callback;
};

} // namespace

std::unique_ptr<ILoadingScreen> makeLoadingScreen(LoadingScreenCallback callback) {
    return std::make_unique<CallbackLoadingScreen>(std::move(callback));
}

// -----------------------------------------------------------------------------
// LoadingTask
// -----------------------------------------------------------------------------

LoadingTask::LoadingTask() : startTime(std::chrono::steady_clock::now()) {
}

void LoadingTask::setStage(std::string stage) {
    std::lock_guard<std::mutex> lock(mutex);
    progressState.stage = std::move(stage);
}

void LoadingTask::setCurrentAsset(std::string asset) {
    std::lock_guard<std::mutex> lock(mutex);
    progressState.currentAsset = std::move(asset);
}

void LoadingTask::setProgress(float normalizedProgress) {
    std::lock_guard<std::mutex> lock(mutex);
    progressState.progress = std::isfinite(normalizedProgress) ? std::clamp(normalizedProgress, 0.0f, 1.0f) : 0.0f;
}

void LoadingTask::setItemCounts(int completed, int total) {
    std::lock_guard<std::mutex> lock(mutex);
    progressState.completedItems = std::max(0, completed);
    progressState.totalItems = std::max(0, total);
    if (progressState.totalItems > 0) {
        progressState.progress =
            std::clamp(static_cast<float>(progressState.completedItems) / static_cast<float>(progressState.totalItems), 0.0f, 1.0f);
    }
}

void LoadingTask::enqueueMainThread(std::function<VoidResult()> work) {
    if (!work) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex);
    mainThreadQueue.push_back(std::move(work));
}

void LoadingTask::cancel() {
    cancelled.store(true, std::memory_order_release);
}

bool LoadingTask::isCancelled() const {
    return cancelled.load(std::memory_order_acquire);
}

LoadingProgress LoadingTask::snapshotProgress() const {
    std::lock_guard<std::mutex> lock(mutex);
    LoadingProgress snap = progressState;
    snap.elapsedSeconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - startTime).count();
    return snap;
}

bool LoadingTask::hasPendingMainThreadWork() const {
    std::lock_guard<std::mutex> lock(mutex);
    return !mainThreadQueue.empty();
}

VoidResult LoadingTask::pumpMainThread(double budgetMs) {
    const auto pumpStart = std::chrono::steady_clock::now();
    const double safeBudget = std::max(0.0, budgetMs);
    bool ranAny = false;

    while (true) {
        std::function<VoidResult()> item;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (mainThreadQueue.empty()) {
                break;
            }
            item = std::move(mainThreadQueue.front());
            mainThreadQueue.pop_front();
        }

        if (item) {
            if (VoidResult res = item(); !res) {
                return res;
            }
            ranAny = true;
        }

        if (ranAny) {
            const double elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - pumpStart).count();
            if (elapsedMs >= safeBudget) {
                break;
            }
        }
    }

    return {};
}

// -----------------------------------------------------------------------------
// DefaultLoadingScreen
// -----------------------------------------------------------------------------

DefaultLoadingScreen::DefaultLoadingScreen(DefaultLoadingScreenOptions opts) : options(std::move(opts)) {
}

DefaultLoadingScreen::~DefaultLoadingScreen() {
    releaseResources();
}

void DefaultLoadingScreen::ensureResources() {
    if (resourcesAttempted || !hasGLContext()) {
        return;
    }
    resourcesAttempted = true;

    constexpr const char* kRectVert = R"(#version 430 core
        uniform vec4 u_Rect; // xy = center NDC, zw = half-size NDC
        out vec2 v_UV;
        void main() {
            const vec2 corners[4] = vec2[](
                vec2(-1.0, -1.0),
                vec2( 1.0, -1.0),
                vec2(-1.0,  1.0),
                vec2( 1.0,  1.0)
            );
            vec2 c = corners[gl_VertexID];
            v_UV = c * 0.5 + 0.5;
            gl_Position = vec4(u_Rect.xy + c * u_Rect.zw, 0.0, 1.0);
        }
    )";

    constexpr const char* kLogoFrag = R"(#version 430 core
        in vec2 v_UV;
        uniform sampler2D u_Logo;
        out vec4 FragColor;
        void main() {
            FragColor = texture(u_Logo, vec2(v_UV.x, 1.0 - v_UV.y));
        }
    )";

    constexpr const char* kBarFrag = R"(#version 430 core
        uniform vec4 u_Color;
        out vec4 FragColor;
        void main() {
            FragColor = u_Color;
        }
    )";

    logoProgram = linkProgram(kRectVert, kLogoFrag);
    barProgram = linkProgram(kRectVert, kBarFrag);
    glGenVertexArrays(1, &quadVao);

    if (options.showLogo && !options.customLogo) {
        const std::string pngBase64 = knot::detail::loadingPngBase64();
        std::string png;
        png.reserve((pngBase64.size() / 4) * 3);
        unsigned int accumulator = 0;
        int bits = 0;
        constexpr const char* kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (const unsigned char c : pngBase64) {
            if (c == '=') {
                break;
            }
            const char* found = std::find(kAlphabet, kAlphabet + 64, c);
            if (found == kAlphabet + 64) {
                continue;
            }
            accumulator = (accumulator << 6) | static_cast<unsigned int>(found - kAlphabet);
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                png.push_back(static_cast<char>((accumulator >> bits) & 0xff));
            }
        }

        int channels = 0;
        stbi_set_flip_vertically_on_load(false);
        unsigned char* pixels = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(png.data()), static_cast<int>(png.size()),
                                                      &embeddedLogoWidth, &embeddedLogoHeight, &channels, 4);
        if (pixels && embeddedLogoWidth > 0 && embeddedLogoHeight > 0) {
            glGenTextures(1, &embeddedLogoTex);
            glBindTexture(GL_TEXTURE_2D, embeddedLogoTex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, embeddedLogoWidth, embeddedLogoHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        if (pixels) {
            stbi_image_free(pixels);
        }
    }
}

void DefaultLoadingScreen::releaseResources() {
    const bool glAlive = hasGLContext();
    if (logoProgram != 0) {
        if (glAlive && glDeleteProgram)
            glDeleteProgram(logoProgram);
        logoProgram = 0;
    }
    if (barProgram != 0) {
        if (glAlive && glDeleteProgram)
            glDeleteProgram(barProgram);
        barProgram = 0;
    }
    if (quadVao != 0) {
        if (glAlive && glDeleteVertexArrays)
            glDeleteVertexArrays(1, &quadVao);
        quadVao = 0;
    }
    if (embeddedLogoTex != 0) {
        if (glAlive && glDeleteTextures)
            glDeleteTextures(1, &embeddedLogoTex);
        embeddedLogoTex = 0;
    }
    resourcesAttempted = false;
}

void DefaultLoadingScreen::onEnter() {
    ensureResources();
}

void DefaultLoadingScreen::onExit() {
    // Keep GPU resources cached for future transitions; destroyed in ~DefaultLoadingScreen().
}

void DefaultLoadingScreen::render(const LoadingProgress& progress, int framebufferWidth, int framebufferHeight) {
    if (framebufferWidth <= 0 || framebufferHeight <= 0 || !hasGLContext()) {
        return;
    }

    ensureResources();

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, framebufferWidth, framebufferHeight);
    glClearColor(options.backgroundColor.r, options.backgroundColor.g, options.backgroundColor.b, options.backgroundColor.a);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    const GLboolean depthWasEnabled = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean cullWasEnabled = glIsEnabled(GL_CULL_FACE);
    const GLboolean blendWasEnabled = glIsEnabled(GL_BLEND);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glBindVertexArray(quadVao);

    const float fbW = static_cast<float>(framebufferWidth);
    const float fbH = static_cast<float>(framebufferHeight);

    // 1. Logo
    if (options.showLogo && logoProgram != 0) {
        GLuint logoHandle = embeddedLogoTex;
        int logoW = embeddedLogoWidth;
        int logoH = embeddedLogoHeight;
        if (options.customLogo && options.customLogo->isValid()) {
            logoHandle = options.customLogo->getNativeHandle();
            logoW = options.customLogo->getDesc().width;
            logoH = options.customLogo->getDesc().height;
        }

        if (logoHandle != 0 && logoW > 0 && logoH > 0) {
            const float targetMaxH = fbH * 0.22f;
            const float targetMaxW = fbW * 0.36f;
            const float scale = std::min(targetMaxW / static_cast<float>(logoW), targetMaxH / static_cast<float>(logoH));
            const float halfW = (static_cast<float>(logoW) * scale) / fbW;
            const float halfH = (static_cast<float>(logoH) * scale) / fbH;
            const float centerY = options.showProgressBar ? 0.12f : 0.0f;

            glUseProgram(logoProgram);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, logoHandle);
            glUniform1i(glGetUniformLocation(logoProgram, "u_Logo"), 0);
            glUniform4f(glGetUniformLocation(logoProgram, "u_Rect"), 0.0f, centerY, halfW, halfH);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
    }

    // 2. Progress bar
    const float clampedProgress = std::clamp(progress.progress, 0.0f, 1.0f);
    if (options.showProgressBar && barProgram != 0) {
        const float barWidthRatio = std::clamp(options.barWidthRatio, 0.05f, 0.95f);
        const float barHalfW = barWidthRatio; // NDC width is 2.0, so halfW = ratio * 1.0
        const float barHalfH = std::max(2.0f, options.barHeightPx) / fbH;
        const float barCenterY = -0.35f;

        glUseProgram(barProgram);
        const GLint rectLoc = glGetUniformLocation(barProgram, "u_Rect");
        const GLint colorLoc = glGetUniformLocation(barProgram, "u_Color");

        // Track background
        glUniform4f(rectLoc, 0.0f, barCenterY, barHalfW, barHalfH);
        glUniform4f(colorLoc, options.barBackgroundColor.r, options.barBackgroundColor.g, options.barBackgroundColor.b, options.barBackgroundColor.a);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

        // Filled bar (left-aligned inside track)
        if (clampedProgress > 0.0f) {
            const float fillHalfW = barHalfW * clampedProgress;
            const float fillCenterX = -barHalfW + fillHalfW;
            glUniform4f(rectLoc, fillCenterX, barCenterY, fillHalfW, barHalfH);
            glUniform4f(colorLoc, options.barFillColor.r, options.barFillColor.g, options.barFillColor.b, options.barFillColor.a);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
    }

    glBindVertexArray(0);
    glUseProgram(0);

    // 3. Stage & percentage text
    if (options.showStageText) {
        char pctBuf[32];
        std::snprintf(pctBuf, sizeof(pctBuf), "%3d%%", static_cast<int>(std::lround(clampedProgress * 100.0f)));
        std::string label = progress.stage.empty() ? std::string("Loading...") : progress.stage;
        if (!progress.currentAsset.empty()) {
            label += " - " + progress.currentAsset;
        }
        label += "  (";
        label += pctBuf;
        label += ")";

        const int textX = static_cast<int>(fbW * (0.5f - std::clamp(options.barWidthRatio, 0.05f, 0.95f) * 0.5f));
        const int textY = static_cast<int>(fbH * 0.675f) + static_cast<int>(std::max(2.0f, options.barHeightPx));
        utility::drawText(textX, textY, label);
    }

    if (depthWasEnabled)
        glEnable(GL_DEPTH_TEST);
    if (cullWasEnabled)
        glEnable(GL_CULL_FACE);
    if (!blendWasEnabled)
        glDisable(GL_BLEND);
}

} // namespace knot
