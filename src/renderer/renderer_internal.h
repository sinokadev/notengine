#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <memory>
#include <vector>

#include <glad/gl.h>
#include <knot/resources.h>

namespace knot {
namespace renderer_detail {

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

    std::cerr << "[GL Debug][" << severityStr << "][" << sourceStr << "][" << typeStr << " #" << id << "] " << (message ? message : "") << '\n';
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

inline bool setMaterialCullState(const std::shared_ptr<Material>& material) {
    const bool wasEnabled = glIsEnabled(GL_CULL_FACE) == GL_TRUE;
    const auto pbrMaterial = std::dynamic_pointer_cast<PbrMaterial>(material);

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
