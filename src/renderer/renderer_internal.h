#pragma once

#include <algorithm>
#include <cmath>
#include <memory>

#include <glad/gl.h>
#include <knot/resources.h>

namespace knot {
namespace renderer_detail {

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
