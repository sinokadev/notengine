#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <glad/gl.h>
#include <knot/logger.h>
#include <knot/resources.h>

namespace knot {
namespace renderer_detail {

bool isRendererContextAlive();
void setRendererContextAlive(bool alive);

inline bool hasActiveGLContext() {
    return glfwGetCurrentContext() != nullptr || isRendererContextAlive();
}

inline bool isIdentChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

inline void replaceIdentifier(std::string& text, const std::string& from, const std::string& to) {
    std::size_t pos = 0;
    while ((pos = text.find(from, pos)) != std::string::npos) {
        const bool leftOk = (pos == 0) || !isIdentChar(text[pos - 1]);
        const std::size_t end = pos + from.size();
        const bool rightOk = (end >= text.size()) || !isIdentChar(text[end]);
        if (leftOk && rightOk) {
            text.replace(pos, from.size(), to);
            pos += to.size();
        } else {
            pos += from.size();
        }
    }
}

inline std::string injectVertexDeformerGLSL(const std::string& baseVert, const std::string& deformerGlsl, bool hasTexCoords, bool hasNormal,
                                            bool hasTangent) {
    const std::size_t mainPos = baseVert.find("void main()");
    if (mainPos == std::string::npos) {
        return {};
    }
    const std::size_t bracePos = baseVert.find('{', mainPos);
    if (bracePos == std::string::npos) {
        return {};
    }

    std::string header = baseVert.substr(0, mainPos);
    std::string mainSig = baseVert.substr(mainPos, bracePos - mainPos + 1);
    std::string body = baseVert.substr(bracePos + 1);

    replaceIdentifier(body, "aPos", "knotDeformPos");
    if (hasNormal) {
        replaceIdentifier(body, "aNormal", "knotDeformNormal");
    }
    if (hasTangent) {
        const std::string token = "aTangent.xyz";
        std::size_t pos = 0;
        while ((pos = body.find(token, pos)) != std::string::npos) {
            body.replace(pos, token.size(), "knotDeformTangent");
            pos += 17;
        }
    }

    std::string preamble = "\n    vec3 knotDeformPos = aPos;\n";
    preamble += hasNormal ? "    vec3 knotDeformNormal = aNormal;\n" : "    vec3 knotDeformNormal = vec3(0.0, 1.0, 0.0);\n";
    preamble += hasTangent ? "    vec3 knotDeformTangent = aTangent.xyz;\n" : "    vec3 knotDeformTangent = vec3(1.0, 0.0, 0.0);\n";
    preamble += hasTexCoords ? "    vec2 knotDeformUV = aTexCoords;\n" : "    vec2 knotDeformUV = vec2(0.0);\n";
    preamble += "    knotDeformVertex(knotDeformPos, knotDeformNormal, knotDeformTangent, knotDeformUV, uint(gl_VertexID));\n";

    std::string out;
    out.reserve(baseVert.size() + deformerGlsl.size() + preamble.size() + 64);
    out += header;
    out += "\n// --- VertexDeformer begin ---\n";
    out += deformerGlsl;
    out += "\n// --- VertexDeformer end ---\n";
    out += mainSig;
    out += preamble;
    out += body;
    return out;
}

inline std::unordered_map<std::string, std::shared_ptr<Shader>>& getDeformedShaderCache() {
    static std::unordered_map<std::string, std::shared_ptr<Shader>> cache;
    return cache;
}

inline void clearDeformedShaderCache() {
    getDeformedShaderCache().clear();
}

inline std::shared_ptr<Shader> getOrCreateDeformedShader(const std::shared_ptr<Shader>& baseShader, const std::shared_ptr<VertexDeformer>& deformer,
                                                         const char* passName, bool hasTexCoords = true, bool hasNormal = true,
                                                         bool hasTangent = true) {
    if (!baseShader || !baseShader->isValid() || !deformer || deformer->glslSource.empty() || deformer->id.empty()) {
        return baseShader;
    }

    const auto& baseSource = baseShader->getSource();
    if (!baseSource || !baseSource->isValid()) {
        return baseShader;
    }

    const std::string key = std::to_string(baseShader->getShaderProgram()) + ":" + passName + ":" + deformer->id;
    auto& cache = getDeformedShaderCache();
    if (auto it = cache.find(key); it != cache.end()) {
        return it->second ? it->second : baseShader;
    }

    const std::string patchedVert = injectVertexDeformerGLSL(baseSource->vertexSourceCode, deformer->glslSource, hasTexCoords, hasNormal, hasTangent);
    if (patchedVert.empty()) {
        log::renderer("Deformer").error("VertexDeformer '" + deformer->id + "' (" + passName + "): could not locate void main() in vertex shader");
        cache.emplace(key, nullptr);
        return baseShader;
    }

    auto variantSource = ShaderSource::fromStrings(patchedVert, baseSource->fragmentSourceCode, baseSource->vertexPath + "#deform=" + deformer->id,
                                                   baseSource->fragmentPath);
    auto variant = std::make_shared<Shader>(variantSource, 0u);
    if (!variant->isValid()) {
        log::renderer("Deformer").error("VertexDeformer '" + deformer->id + "' (" + passName + ") compile/link failed: " + variant->getErrorLog());
        cache.emplace(key, nullptr);
        return baseShader;
    }

    cache.emplace(key, variant);
    return variant;
}

inline void setObjectLabel(GLenum identifier, GLuint name, const char* label) {
    if (glObjectLabel != nullptr && name != 0 && label != nullptr) {
        glObjectLabel(identifier, name, static_cast<GLsizei>(std::strlen(label)), label);
    }
}

class ScopedDebugGroup {
public:
    explicit ScopedDebugGroup(const char* name, GLuint id = 0)
        : active(glPushDebugGroup != nullptr && glPopDebugGroup != nullptr && name != nullptr) {
        if (active) {
            glPushDebugGroup(GL_DEBUG_SOURCE_APPLICATION, id, -1, name);
        }
    }

    ~ScopedDebugGroup() {
        if (active) {
            glPopDebugGroup();
        }
    }

    ScopedDebugGroup(const ScopedDebugGroup&) = delete;
    ScopedDebugGroup& operator=(const ScopedDebugGroup&) = delete;

private:
    bool active = false;
};

inline void APIENTRY glDebugCallback(GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei /*length*/, const GLchar* message,
                                     const void* /*userParam*/) {
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION) {
        return;
    }

    const char* sourceStr = "Other";
    switch (source) {
    case GL_DEBUG_SOURCE_API:
        sourceStr = "API";
        break;
    case GL_DEBUG_SOURCE_WINDOW_SYSTEM:
        sourceStr = "Window";
        break;
    case GL_DEBUG_SOURCE_SHADER_COMPILER:
        sourceStr = "Shader";
        break;
    case GL_DEBUG_SOURCE_THIRD_PARTY:
        sourceStr = "ThirdParty";
        break;
    case GL_DEBUG_SOURCE_APPLICATION:
        sourceStr = "App";
        break;
    default:
        break;
    }

    const char* typeStr = "Other";
    switch (type) {
    case GL_DEBUG_TYPE_ERROR:
        typeStr = "Error";
        break;
    case GL_DEBUG_TYPE_DEPRECATED_BEHAVIOR:
        typeStr = "Deprecated";
        break;
    case GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR:
        typeStr = "Undefined";
        break;
    case GL_DEBUG_TYPE_PORTABILITY:
        typeStr = "Portability";
        break;
    case GL_DEBUG_TYPE_PERFORMANCE:
        typeStr = "Performance";
        break;
    case GL_DEBUG_TYPE_MARKER:
        typeStr = "Marker";
        break;
    default:
        break;
    }

    const char* severityStr = "Low";
    switch (severity) {
    case GL_DEBUG_SEVERITY_HIGH:
        severityStr = "High";
        break;
    case GL_DEBUG_SEVERITY_MEDIUM:
        severityStr = "Medium";
        break;
    default:
        break;
    }

    const std::string formatted =
        std::string("[") + severityStr + "][" + sourceStr + "][" + typeStr + " #" + std::to_string(id) + "] " + (message ? message : "");
    if (severity == GL_DEBUG_SEVERITY_HIGH) {
        log::renderer("OpenGL").error(formatted);
    } else if (severity == GL_DEBUG_SEVERITY_MEDIUM) {
        log::renderer("OpenGL").warn(formatted);
    } else {
        log::renderer("OpenGL").debug(formatted);
    }
}

inline const DirLight* selectActiveDirLight(const std::vector<const DirLight*>& dirLights) {
    const DirLight* active = nullptr;
    for (const auto* dirLight : dirLights) {
        if (dirLight && dirLight->intensity > 0.0f && glm::length(dirLight->diffuse) > 0.0001f && glm::length(dirLight->getDirection()) > 0.0001f) {
            active = dirLight;
        }
    }
    return active;
}

inline float sanitizeNonNegative(float value, float fallback = 0.0f) {
    return std::isfinite(value) ? std::max(0.0f, value) : fallback;
}

inline float sanitizeAtLeast(float value, float minimum, float fallback) {
    return std::isfinite(value) ? std::max(minimum, value) : fallback;
}

inline bool isMaterialDoubleSided(const std::shared_ptr<Material>& material) {
    const auto* pbrMaterial = dynamic_cast<const PbrMaterial*>(material.get());
    return pbrMaterial && pbrMaterial->doubleSided;
}

inline void setCullFaceTracked(bool doubleSided, bool& currentCullEnabled) {
    const bool wantEnabled = !doubleSided;
    if (wantEnabled == currentCullEnabled) {
        return;
    }
    if (wantEnabled) {
        glEnable(GL_CULL_FACE);
    } else {
        glDisable(GL_CULL_FACE);
    }
    currentCullEnabled = wantEnabled;
}

inline void restoreCullFaceTracked(bool& currentCullEnabled, bool targetEnabled) {
    if (currentCullEnabled == targetEnabled) {
        return;
    }
    if (targetEnabled) {
        glEnable(GL_CULL_FACE);
    } else {
        glDisable(GL_CULL_FACE);
    }
    currentCullEnabled = targetEnabled;
}

inline bool setMaterialCullState(const std::shared_ptr<Material>& material) {
    const bool wasEnabled = glIsEnabled(GL_CULL_FACE) == GL_TRUE;
    const auto* pbrMaterial = dynamic_cast<const PbrMaterial*>(material.get());

    if (pbrMaterial && pbrMaterial->doubleSided) {
        glDisable(GL_CULL_FACE);
    } else {
        glEnable(GL_CULL_FACE);
    }

    return wasEnabled;
}

inline void restoreCullState(bool wasEnabled) {
    if (wasEnabled) {
        glEnable(GL_CULL_FACE);
    } else {
        glDisable(GL_CULL_FACE);
    }
}

} // namespace renderer_detail
} // namespace knot
