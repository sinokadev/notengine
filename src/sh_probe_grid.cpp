#include <knot/sh_probe_grid.h>

#include <glad/gl.h>
#include <GLFW/glfw3.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <utility>

#include "hash_utils.h"

namespace knot {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr std::uint32_t kShPayloadVersion = 1u;
constexpr std::size_t kShPayloadHeaderSize = 48u; // LE metadata before probe array
constexpr std::size_t kShFloatsPerProbe = 28u;    // 27 SH floats + 1 validity float

// Orthonormal real L2 SH basis constants.
constexpr float kY0 = 0.28209479177387814f;  // 1 / (2 * sqrt(pi))
constexpr float kY1 = 0.4886025119029199f;   // sqrt(3 / (4 * pi))
constexpr float kY2a = 1.0925484305920792f;  // sqrt(15 / (4 * pi))
constexpr float kY2b = 0.31539156525252005f; // sqrt(5 / (16 * pi))
constexpr float kY2c = 0.5462742152960396f;  // sqrt(15 / (16 * pi))

// Normalized Lambertian cosine-lobe convolution weights (A_l / pi):
// L0: 1.0, L1: 2/3, L2: 1/4
constexpr std::array<float, 9> kLambertConvolution = {
    1.0f, 2.0f / 3.0f, 2.0f / 3.0f, 2.0f / 3.0f, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f,
};

glm::vec3 cubemapTexelDirection(int face, float u, float v) noexcept {
    // u, v in [-1, 1] matching OpenGL cubemap face conventions.
    glm::vec3 d(0.0f);
    switch (face) {
    case 0: // +X
        d = glm::vec3(1.0f, -v, -u);
        break;
    case 1: // -X
        d = glm::vec3(-1.0f, -v, u);
        break;
    case 2: // +Y
        d = glm::vec3(u, 1.0f, v);
        break;
    case 3: // -Y
        d = glm::vec3(u, -1.0f, -v);
        break;
    case 4: // +Z
        d = glm::vec3(u, -v, 1.0f);
        break;
    case 5: // -Z
    default:
        d = glm::vec3(-u, -v, -1.0f);
        break;
    }
    return glm::normalize(d);
}

void writeF32LE(std::span<std::byte> dst, std::size_t offset, float value) noexcept {
    internal::writeU32LE(dst, offset, std::bit_cast<std::uint32_t>(value));
}

float readF32LE(std::span<const std::byte> src, std::size_t offset) noexcept {
    return std::bit_cast<float>(internal::readU32LE(src, offset));
}

float computeEdgeWeight(const glm::vec3& worldPos, const glm::vec3& boundsMin, const glm::vec3& boundsMax) noexcept {
    if (worldPos.x < boundsMin.x || worldPos.y < boundsMin.y || worldPos.z < boundsMin.z || worldPos.x > boundsMax.x || worldPos.y > boundsMax.y ||
        worldPos.z > boundsMax.z) {
        return 0.0f;
    }
    const glm::vec3 size = boundsMax - boundsMin;
    const float minDim = std::min({size.x, size.y, size.z});
    const float fadeDist = std::max(minDim * 0.1f, 0.001f);
    const glm::vec3 edgeDist = glm::min(worldPos - boundsMin, boundsMax - worldPos);
    const float d = std::min({edgeDist.x, edgeDist.y, edgeDist.z});
    return std::clamp(d / fadeDist, 0.0f, 1.0f);
}

} // namespace

// ============================================================================
// ShProbeGridConfig
// ============================================================================

ShProbeGridConfig ShProbeGridConfig::fromSpacing(const glm::vec3& boundsMin, const glm::vec3& boundsMax, float spacing, int captureResolution) {
    ShProbeGridConfig cfg{};
    cfg.boundsMin = boundsMin;
    cfg.boundsMax = boundsMax;
    cfg.captureResolution = captureResolution;

    const float safeSpacing = std::max(spacing, 0.01f);
    const glm::vec3 extent = glm::max(boundsMax - boundsMin, glm::vec3(0.0f));
    cfg.dim.x = std::max(1, static_cast<int>(std::floor(extent.x / safeSpacing)) + 1);
    cfg.dim.y = std::max(1, static_cast<int>(std::floor(extent.y / safeSpacing)) + 1);
    cfg.dim.z = std::max(1, static_cast<int>(std::floor(extent.z / safeSpacing)) + 1);
    return cfg;
}

VoidResult ShProbeGridConfig::validate() const {
    if (dim.x < 1 || dim.y < 1 || dim.z < 1) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "ShProbeGrid dim components must be >= 1"));
    }
    if (boundsMax.x < boundsMin.x || boundsMax.y < boundsMin.y || boundsMax.z < boundsMin.z) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "ShProbeGrid boundsMax must be >= boundsMin"));
    }
    if (captureResolution < 4 || captureResolution > 512) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "ShProbeGrid captureResolution must be in [4, 512]"));
    }
    if (deadProbeThreshold < 0.0f || deadProbeThreshold > 1.0f) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "ShProbeGrid deadProbeThreshold must be in [0, 1]"));
    }
    return {};
}

std::size_t ShProbeGridConfig::probeCount() const noexcept {
    if (dim.x < 1 || dim.y < 1 || dim.z < 1) {
        return 0;
    }
    return static_cast<std::size_t>(dim.x) * static_cast<std::size_t>(dim.y) * static_cast<std::size_t>(dim.z);
}

glm::vec3 ShProbeGridConfig::spacing() const noexcept {
    const glm::vec3 extent = boundsMax - boundsMin;
    return glm::vec3(dim.x > 1 ? extent.x / static_cast<float>(dim.x - 1) : 0.0f, dim.y > 1 ? extent.y / static_cast<float>(dim.y - 1) : 0.0f,
                     dim.z > 1 ? extent.z / static_cast<float>(dim.z - 1) : 0.0f);
}

// ============================================================================
// L2 SH math
// ============================================================================

std::array<float, 9> evaluateShBasisL2(const glm::vec3& dir) noexcept {
    const float x = dir.x;
    const float y = dir.y;
    const float z = dir.z;
    return {
        kY0, kY1 * y, kY1 * z, kY1 * x, kY2a * x * y, kY2a * y * z, kY2b * (3.0f * z * z - 1.0f), kY2a * x * z, kY2c * (x * x - y * y),
    };
}

std::array<glm::vec3, 9> projectCubemapToShL2(const std::array<std::span<const glm::vec3>, 6>& faces, int faceSize, float* outBackFaceRatio) {
    std::array<glm::vec3, 9> coeffs{};
    if (faceSize <= 0) {
        if (outBackFaceRatio) {
            *outBackFaceRatio = 1.0f;
        }
        return coeffs;
    }

    const std::size_t expectedTexels = static_cast<std::size_t>(faceSize) * static_cast<std::size_t>(faceSize);
    const float invSize = 1.0f / static_cast<float>(faceSize);
    double totalWeight = 0.0;
    std::size_t invalidCount = 0;
    std::size_t totalCount = 0;

    for (int f = 0; f < 6; ++f) {
        if (faces[static_cast<std::size_t>(f)].size() < expectedTexels) {
            continue;
        }
        const auto face = faces[static_cast<std::size_t>(f)];
        for (int y = 0; y < faceSize; ++y) {
            const float v = 2.0f * ((static_cast<float>(y) + 0.5f) * invSize) - 1.0f;
            for (int x = 0; x < faceSize; ++x) {
                const float u = 2.0f * ((static_cast<float>(x) + 0.5f) * invSize) - 1.0f;
                const glm::vec3 radiance = face[static_cast<std::size_t>(y) * static_cast<std::size_t>(faceSize) + static_cast<std::size_t>(x)];
                ++totalCount;
                if (radiance.r < 0.0f || radiance.g < 0.0f || radiance.b < 0.0f || !std::isfinite(radiance.r) || !std::isfinite(radiance.g) ||
                    !std::isfinite(radiance.b)) {
                    ++invalidCount;
                    continue;
                }

                // Differential solid angle factor for cubemap texel.
                const float tmp = 1.0f + u * u + v * v;
                const float weight = 4.0f / (std::sqrt(tmp) * tmp);
                const glm::vec3 dir = cubemapTexelDirection(f, u, v);
                const auto basis = evaluateShBasisL2(dir);

                for (std::size_t i = 0; i < 9; ++i) {
                    coeffs[i] += radiance * (basis[i] * weight);
                }
                totalWeight += static_cast<double>(weight);
            }
        }
    }

    if (outBackFaceRatio) {
        *outBackFaceRatio = (totalCount > 0) ? static_cast<float>(invalidCount) / static_cast<float>(totalCount) : 1.0f;
    }

    if (totalWeight > 0.0) {
        const float norm = static_cast<float>((4.0 * static_cast<double>(kPi)) / totalWeight);
        for (std::size_t i = 0; i < 9; ++i) {
            // Normalize projection integral and pre-multiply Lambertian cosine-lobe convolution (A_l / pi).
            coeffs[i] *= norm * kLambertConvolution[i];
        }
    }

    return coeffs;
}

glm::vec3 evaluateShIrradiance(const std::array<glm::vec3, 9>& sh, const glm::vec3& normal) noexcept {
    const float len = glm::length(normal);
    const glm::vec3 n = (len > 0.0001f) ? (normal / len) : glm::vec3(0.0f, 1.0f, 0.0f);
    const auto basis = evaluateShBasisL2(n);
    glm::vec3 irradiance(0.0f);
    for (std::size_t i = 0; i < 9; ++i) {
        irradiance += sh[i] * basis[i];
    }
    return glm::max(irradiance, glm::vec3(0.0f));
}

// ============================================================================
// ShProbeGrid
// ============================================================================

ShProbeGrid::~ShProbeGrid() {
    releaseGpu();
}

ShProbeGrid::ShProbeGrid(ShProbeGrid&& other) noexcept
    : intensity(other.intensity), m_config(other.m_config), m_probes(std::move(other.m_probes)), m_gpuBuffer(std::exchange(other.m_gpuBuffer, 0u)) {
}

ShProbeGrid& ShProbeGrid::operator=(ShProbeGrid&& other) noexcept {
    if (this != &other) {
        releaseGpu();
        intensity = other.intensity;
        m_config = other.m_config;
        m_probes = std::move(other.m_probes);
        m_gpuBuffer = std::exchange(other.m_gpuBuffer, 0u);
        m_gpuBufferUsesGlfw = std::exchange(other.m_gpuBufferUsesGlfw, false);
    }
    return *this;
}

VoidResult ShProbeGrid::init(const ShProbeGridConfig& config) {
    if (const auto valid = config.validate(); !valid) {
        return valid;
    }
    releaseGpu();
    m_config = config;
    m_probes.assign(config.probeCount(), ShProbe{});
    return {};
}

std::size_t ShProbeGrid::probeIndex(int x, int y, int z) const noexcept {
    const int cx = std::clamp(x, 0, m_config.dim.x - 1);
    const int cy = std::clamp(y, 0, m_config.dim.y - 1);
    const int cz = std::clamp(z, 0, m_config.dim.z - 1);
    return (static_cast<std::size_t>(cz) * static_cast<std::size_t>(m_config.dim.y) + static_cast<std::size_t>(cy)) *
               static_cast<std::size_t>(m_config.dim.x) +
           static_cast<std::size_t>(cx);
}

glm::vec3 ShProbeGrid::probePosition(int x, int y, int z) const noexcept {
    const glm::vec3 step = m_config.spacing();
    return m_config.boundsMin + glm::vec3(static_cast<float>(x) * step.x, static_cast<float>(y) * step.y, static_cast<float>(z) * step.z);
}

std::optional<glm::ivec3> ShProbeGrid::cellIndexForPosition(const glm::vec3& worldPos) const noexcept {
    if (m_probes.empty() || worldPos.x < m_config.boundsMin.x || worldPos.y < m_config.boundsMin.y || worldPos.z < m_config.boundsMin.z ||
        worldPos.x > m_config.boundsMax.x || worldPos.y > m_config.boundsMax.y || worldPos.z > m_config.boundsMax.z) {
        return std::nullopt;
    }

    const glm::ivec3 maxCell = glm::max(m_config.dim - glm::ivec3(2), glm::ivec3(0));
    const glm::vec3 extent = glm::max(m_config.boundsMax - m_config.boundsMin, glm::vec3(0.0001f));
    const glm::vec3 uvw = glm::clamp((worldPos - m_config.boundsMin) / extent, glm::vec3(0.0f), glm::vec3(1.0f));
    const glm::vec3 cellCount(static_cast<float>(std::max(1, m_config.dim.x - 1)), static_cast<float>(std::max(1, m_config.dim.y - 1)),
                              static_cast<float>(std::max(1, m_config.dim.z - 1)));
    const glm::ivec3 cell(static_cast<int>(std::floor(uvw.x * cellCount.x)), static_cast<int>(std::floor(uvw.y * cellCount.y)),
                          static_cast<int>(std::floor(uvw.z * cellCount.z)));
    return glm::clamp(cell, glm::ivec3(0), maxCell);
}

namespace {

struct DebugLineVertex {
    glm::vec3 pos;
    glm::vec4 color;
};

void appendBoxLines(std::vector<DebugLineVertex>& verts, const glm::vec3& bmin, const glm::vec3& bmax, const glm::vec4& color) {
    const glm::vec3 c[8] = {
        {bmin.x, bmin.y, bmin.z}, {bmax.x, bmin.y, bmin.z}, {bmax.x, bmax.y, bmin.z}, {bmin.x, bmax.y, bmin.z},
        {bmin.x, bmin.y, bmax.z}, {bmax.x, bmin.y, bmax.z}, {bmax.x, bmax.y, bmax.z}, {bmin.x, bmax.y, bmax.z},
    };
    constexpr int kEdges[12][2] = {
        {0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6}, {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7},
    };
    for (const auto& e : kEdges) {
        verts.push_back({c[e[0]], color});
        verts.push_back({c[e[1]], color});
    }
}

GLuint getOrCreateDebugLineProgram() {
    static GLuint sProgram = 0;
    static GLFWwindow* sContext = nullptr;
    if (glGetString == nullptr || glGetString(GL_VERSION) == nullptr) {
        return 0;
    }
    GLFWwindow* ctx = glfwGetCurrentContext();
    if (sProgram != 0 && sContext == ctx) {
        return sProgram;
    }
    sContext = ctx;

    static constexpr const char* kVertSrc = R"(
#version 430 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aColor;
uniform mat4 uViewProj;
out vec4 vColor;
void main() {
    vColor = aColor;
    gl_Position = uViewProj * vec4(aPos, 1.0);
}
)";
    static constexpr const char* kFragSrc = R"(
#version 430 core
in vec4 vColor;
out vec4 FragColor;
void main() {
    FragColor = vColor;
}
)";

    const auto compile = [](GLenum type, const char* src) -> GLuint {
        GLuint s = glCreateShader(type);
        glShaderSource(s, 1, &src, nullptr);
        glCompileShader(s);
        GLint ok = 0;
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            glDeleteShader(s);
            return 0;
        }
        return s;
    };

    const GLuint vs = compile(GL_VERTEX_SHADER, kVertSrc);
    const GLuint fs = compile(GL_FRAGMENT_SHADER, kFragSrc);
    if (!vs || !fs) {
        if (vs)
            glDeleteShader(vs);
        if (fs)
            glDeleteShader(fs);
        return 0;
    }

    sProgram = glCreateProgram();
    glAttachShader(sProgram, vs);
    glAttachShader(sProgram, fs);
    glLinkProgram(sProgram);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint linked = 0;
    glGetProgramiv(sProgram, GL_LINK_STATUS, &linked);
    if (!linked) {
        glDeleteProgram(sProgram);
        sProgram = 0;
    }
    return sProgram;
}

} // namespace

void ShProbeGrid::drawDebugGridLines(const glm::mat4& viewProjection, const glm::vec3& cameraPos) const {
    if (m_probes.empty() || glGetString == nullptr || glGetString(GL_VERSION) == nullptr) {
        return;
    }

    const GLuint program = getOrCreateDebugLineProgram();
    if (program == 0) {
        return;
    }

    std::vector<DebugLineVertex> verts;
    const glm::vec4 gridColor(0.2f, 0.8f, 1.0f, 0.25f);
    const glm::vec4 boundsColor(0.2f, 0.9f, 1.0f, 0.75f);
    const glm::vec4 activeCellColor(1.0f, 0.78f, 0.1f, 1.0f);

    const glm::vec3 step = m_config.spacing();
    // Draw interior grid subdivision lines.
    for (int z = 0; z < m_config.dim.z; ++z) {
        const float pz = m_config.boundsMin.z + static_cast<float>(z) * step.z;
        for (int y = 0; y < m_config.dim.y; ++y) {
            const float py = m_config.boundsMin.y + static_cast<float>(y) * step.y;
            verts.push_back({{m_config.boundsMin.x, py, pz}, gridColor});
            verts.push_back({{m_config.boundsMax.x, py, pz}, gridColor});
        }
    }
    for (int z = 0; z < m_config.dim.z; ++z) {
        const float pz = m_config.boundsMin.z + static_cast<float>(z) * step.z;
        for (int x = 0; x < m_config.dim.x; ++x) {
            const float px = m_config.boundsMin.x + static_cast<float>(x) * step.x;
            verts.push_back({{px, m_config.boundsMin.y, pz}, gridColor});
            verts.push_back({{px, m_config.boundsMax.y, pz}, gridColor});
        }
    }
    for (int y = 0; y < m_config.dim.y; ++y) {
        const float py = m_config.boundsMin.y + static_cast<float>(y) * step.y;
        for (int x = 0; x < m_config.dim.x; ++x) {
            const float px = m_config.boundsMin.x + static_cast<float>(x) * step.x;
            verts.push_back({{px, py, m_config.boundsMin.z}, gridColor});
            verts.push_back({{px, py, m_config.boundsMax.z}, gridColor});
        }
    }

    appendBoxLines(verts, m_config.boundsMin, m_config.boundsMax, boundsColor);

    const std::optional<glm::ivec3> activeCell = cellIndexForPosition(cameraPos);
    const std::size_t baseCount = verts.size();
    if (activeCell.has_value()) {
        const glm::vec3 cMin = probePosition(activeCell->x, activeCell->y, activeCell->z);
        const glm::vec3 cMax = probePosition(std::min(activeCell->x + 1, m_config.dim.x - 1), std::min(activeCell->y + 1, m_config.dim.y - 1),
                                             std::min(activeCell->z + 1, m_config.dim.z - 1));
        appendBoxLines(verts, cMin, cMax, activeCellColor);
    }

    static GLuint sVao = 0;
    static GLuint sVbo = 0;
    static GLFWwindow* sBufContext = nullptr;
    GLFWwindow* ctx = glfwGetCurrentContext();
    if (sVao == 0 || sBufContext != ctx) {
        sBufContext = ctx;
        glGenVertexArrays(1, &sVao);
        glGenBuffers(1, &sVbo);
        glBindVertexArray(sVao);
        glBindBuffer(GL_ARRAY_BUFFER, sVbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(DebugLineVertex), reinterpret_cast<void*>(offsetof(DebugLineVertex, pos)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(DebugLineVertex), reinterpret_cast<void*>(offsetof(DebugLineVertex, color)));
    }

    GLint prevProgram = 0;
    GLint prevVao = 0;
    GLboolean prevDepthMask = GL_TRUE;
    const GLboolean prevBlend = glIsEnabled(GL_BLEND);
    const GLboolean prevDepthTest = glIsEnabled(GL_DEPTH_TEST);
    glGetIntegerv(GL_CURRENT_PROGRAM, &prevProgram);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &prevDepthMask);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);

    glUseProgram(program);
    const GLint loc = glGetUniformLocation(program, "uViewProj");
    if (loc >= 0) {
        glUniformMatrix4fv(loc, 1, GL_FALSE, &viewProjection[0][0]);
    }

    glBindVertexArray(sVao);
    glBindBuffer(GL_ARRAY_BUFFER, sVbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size() * sizeof(DebugLineVertex)), verts.data(), GL_STREAM_DRAW);

    // Draw full grid with depth testing.
    glEnable(GL_DEPTH_TEST);
    glLineWidth(1.0f);
    glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(baseCount));

    // Draw active camera cell always visible (x-ray) with thicker lines.
    if (verts.size() > baseCount) {
        glDisable(GL_DEPTH_TEST);
        glLineWidth(2.5f);
        glDrawArrays(GL_LINES, static_cast<GLint>(baseCount), static_cast<GLsizei>(verts.size() - baseCount));
    }

    glLineWidth(1.0f);
    glDepthMask(prevDepthMask);
    if (prevDepthTest)
        glEnable(GL_DEPTH_TEST);
    else
        glDisable(GL_DEPTH_TEST);
    if (prevBlend)
        glEnable(GL_BLEND);
    else
        glDisable(GL_BLEND);
    glBindVertexArray(static_cast<GLuint>(prevVao));
    glUseProgram(static_cast<GLuint>(prevProgram));
}

std::size_t ShProbeGrid::repairDeadProbes() {
    if (m_probes.empty()) {
        return 0;
    }

    std::vector<ShProbe> repaired = m_probes;
    std::size_t fixedCount = 0;

    for (int z = 0; z < m_config.dim.z; ++z) {
        for (int y = 0; y < m_config.dim.y; ++y) {
            for (int x = 0; x < m_config.dim.x; ++x) {
                const std::size_t idx = probeIndex(x, y, z);
                if (m_probes[idx].validity > 0.0f) {
                    continue;
                }

                std::array<glm::vec3, 9> sum{};
                int validNeighbors = 0;

                for (int dz = -1; dz <= 1; ++dz) {
                    for (int dy = -1; dy <= 1; ++dy) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            if (dx == 0 && dy == 0 && dz == 0) {
                                continue;
                            }
                            const int nx = x + dx;
                            const int ny = y + dy;
                            const int nz = z + dz;
                            if (nx < 0 || ny < 0 || nz < 0 || nx >= m_config.dim.x || ny >= m_config.dim.y || nz >= m_config.dim.z) {
                                continue;
                            }
                            const ShProbe& neighbor = m_probes[probeIndex(nx, ny, nz)];
                            if (neighbor.validity > 0.0f) {
                                for (std::size_t c = 0; c < 9; ++c) {
                                    sum[c] += neighbor.sh[c];
                                }
                                ++validNeighbors;
                            }
                        }
                    }
                }

                if (validNeighbors > 0) {
                    const float inv = 1.0f / static_cast<float>(validNeighbors);
                    for (std::size_t c = 0; c < 9; ++c) {
                        repaired[idx].sh[c] = sum[c] * inv;
                    }
                    // Keep validity = 0 so trilinear interpolation still excludes dead probes when valid corners exist.
                    repaired[idx].validity = 0.0f;
                    ++fixedCount;
                }
            }
        }
    }

    m_probes = std::move(repaired);
    return fixedCount;
}

glm::vec3 ShProbeGrid::sampleDiffuseGI(const glm::vec3& worldPos, const glm::vec3& normal, float* outEdgeWeight) const noexcept {
    const float edgeWeight = computeEdgeWeight(worldPos, m_config.boundsMin, m_config.boundsMax);
    if (outEdgeWeight) {
        *outEdgeWeight = edgeWeight;
    }
    if (m_probes.empty() || edgeWeight <= 0.0f) {
        return glm::vec3(0.0f);
    }

    const glm::vec3 extent = glm::max(m_config.boundsMax - m_config.boundsMin, glm::vec3(0.0001f));
    const glm::vec3 uvw = glm::clamp((worldPos - m_config.boundsMin) / extent, glm::vec3(0.0f), glm::vec3(1.0f));
    const glm::vec3 gridPos(uvw.x * static_cast<float>(std::max(0, m_config.dim.x - 1)), uvw.y * static_cast<float>(std::max(0, m_config.dim.y - 1)),
                            uvw.z * static_cast<float>(std::max(0, m_config.dim.z - 1)));

    const glm::ivec3 p0(static_cast<int>(std::floor(gridPos.x)), static_cast<int>(std::floor(gridPos.y)), static_cast<int>(std::floor(gridPos.z)));
    const glm::ivec3 p1 = glm::min(p0 + glm::ivec3(1), m_config.dim - glm::ivec3(1));
    const glm::vec3 f = glm::fract(gridPos);

    glm::vec3 validAccum(0.0f);
    float validWeightSum = 0.0f;
    glm::vec3 fallbackAccum(0.0f);
    float fallbackWeightSum = 0.0f;

    for (int cz = 0; cz <= 1; ++cz) {
        const float wz = (cz == 0) ? (1.0f - f.z) : f.z;
        const int iz = (cz == 0) ? p0.z : p1.z;
        for (int cy = 0; cy <= 1; ++cy) {
            const float wy = (cy == 0) ? (1.0f - f.y) : f.y;
            const int iy = (cy == 0) ? p0.y : p1.y;
            for (int cx = 0; cx <= 1; ++cx) {
                const float wx = (cx == 0) ? (1.0f - f.x) : f.x;
                const int ix = (cx == 0) ? p0.x : p1.x;

                const float trilinearW = wx * wy * wz;
                const ShProbe& probe = m_probes[probeIndex(ix, iy, iz)];
                const glm::vec3 irr = evaluateShIrradiance(probe.sh, normal);

                fallbackAccum += irr * trilinearW;
                fallbackWeightSum += trilinearW;

                if (probe.validity > 0.0f) {
                    const float w = trilinearW * probe.validity;
                    validAccum += irr * w;
                    validWeightSum += w;
                }
            }
        }
    }

    if (validWeightSum > 0.0001f) {
        return validAccum / validWeightSum;
    }
    return fallbackWeightSum > 0.0001f ? (fallbackAccum / fallbackWeightSum) : glm::vec3(0.0f);
}

// ============================================================================
// Serialization & BakeCache
// ============================================================================

std::vector<std::byte> ShProbeGrid::serialize() const {
    const std::size_t probeBytes = m_probes.size() * kShFloatsPerProbe * sizeof(float);
    std::vector<std::byte> out(kShPayloadHeaderSize + probeBytes, std::byte{0});

    internal::writeU32LE(out, 0, kShPayloadVersion);
    internal::writeU32LE(out, 4, static_cast<std::uint32_t>(m_config.dim.x));
    internal::writeU32LE(out, 8, static_cast<std::uint32_t>(m_config.dim.y));
    internal::writeU32LE(out, 12, static_cast<std::uint32_t>(m_config.dim.z));
    writeF32LE(out, 16, m_config.boundsMin.x);
    writeF32LE(out, 20, m_config.boundsMin.y);
    writeF32LE(out, 24, m_config.boundsMin.z);
    writeF32LE(out, 28, m_config.boundsMax.x);
    writeF32LE(out, 32, m_config.boundsMax.y);
    writeF32LE(out, 36, m_config.boundsMax.z);
    internal::writeU32LE(out, 40, static_cast<std::uint32_t>(m_config.captureResolution));
    writeF32LE(out, 44, m_config.deadProbeThreshold);

    std::size_t cursor = kShPayloadHeaderSize;
    for (const auto& probe : m_probes) {
        for (std::size_t i = 0; i < 9; ++i) {
            writeF32LE(out, cursor + 0, probe.sh[i].x);
            writeF32LE(out, cursor + 4, probe.sh[i].y);
            writeF32LE(out, cursor + 8, probe.sh[i].z);
            cursor += 12;
        }
        writeF32LE(out, cursor, probe.validity);
        cursor += 4;
    }

    return out;
}

Result<std::shared_ptr<ShProbeGrid>> ShProbeGrid::deserialize(std::span<const std::byte> bytes) {
    if (bytes.size() < kShPayloadHeaderSize) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "SH probe grid payload is truncated"));
    }
    const std::uint32_t version = internal::readU32LE(bytes, 0);
    if (version != kShPayloadVersion) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Unsupported SH probe grid payload version"));
    }

    ShProbeGridConfig cfg{};
    cfg.dim.x = static_cast<int>(internal::readU32LE(bytes, 4));
    cfg.dim.y = static_cast<int>(internal::readU32LE(bytes, 8));
    cfg.dim.z = static_cast<int>(internal::readU32LE(bytes, 12));
    cfg.boundsMin.x = readF32LE(bytes, 16);
    cfg.boundsMin.y = readF32LE(bytes, 20);
    cfg.boundsMin.z = readF32LE(bytes, 24);
    cfg.boundsMax.x = readF32LE(bytes, 28);
    cfg.boundsMax.y = readF32LE(bytes, 32);
    cfg.boundsMax.z = readF32LE(bytes, 36);
    cfg.captureResolution = static_cast<int>(internal::readU32LE(bytes, 40));
    cfg.deadProbeThreshold = readF32LE(bytes, 44);

    if (const auto valid = cfg.validate(); !valid) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "Invalid SH probe grid metadata: " + valid.error().message));
    }

    const std::size_t count = cfg.probeCount();
    const std::size_t expectedSize = kShPayloadHeaderSize + count * kShFloatsPerProbe * sizeof(float);
    if (bytes.size() != expectedSize) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, "SH probe grid payload size mismatch"));
    }

    auto grid = std::make_shared<ShProbeGrid>();
    grid->m_config = cfg;
    grid->m_probes.resize(count);

    std::size_t cursor = kShPayloadHeaderSize;
    for (auto& probe : grid->m_probes) {
        for (std::size_t i = 0; i < 9; ++i) {
            probe.sh[i].x = readF32LE(bytes, cursor + 0);
            probe.sh[i].y = readF32LE(bytes, cursor + 4);
            probe.sh[i].z = readF32LE(bytes, cursor + 8);
            cursor += 12;
        }
        probe.validity = readF32LE(bytes, cursor);
        cursor += 4;
    }

    return grid;
}

BakeKey ShProbeGrid::computeCacheKey(const ShProbeGridConfig& config, const std::function<void(BakeKeyBuilder&)>& extraInputs) {
    BakeKeyBuilder builder;
    builder.addUint64("algoVersion", config.algoVersion);
    builder.addFloat("minX", config.boundsMin.x)
        .addFloat("minY", config.boundsMin.y)
        .addFloat("minZ", config.boundsMin.z)
        .addFloat("maxX", config.boundsMax.x)
        .addFloat("maxY", config.boundsMax.y)
        .addFloat("maxZ", config.boundsMax.z)
        .addUint64("dimX", static_cast<std::uint64_t>(std::max(0, config.dim.x)))
        .addUint64("dimY", static_cast<std::uint64_t>(std::max(0, config.dim.y)))
        .addUint64("dimZ", static_cast<std::uint64_t>(std::max(0, config.dim.z)))
        .addUint64("captureRes", static_cast<std::uint64_t>(std::max(0, config.captureResolution)))
        .addFloat("deadThreshold", config.deadProbeThreshold);
    if (extraInputs) {
        extraInputs(builder);
    }
    return builder.finish();
}

VoidResult ShProbeGrid::saveToCache(BakeCache& cache, std::string_view label, const BakeKey& key) const {
    const auto payload = serialize();
    return cache.save(BakeKind::SHProbeGrid, label, key, m_config.algoVersion, payload);
}

Result<std::shared_ptr<ShProbeGrid>> ShProbeGrid::loadFromCache(const BakeCache& cache, std::string_view label, const BakeKey& key,
                                                                std::uint32_t algoVersion) {
    const auto loaded = cache.load(BakeKind::SHProbeGrid, label, key, algoVersion);
    if (!loaded) {
        return std::unexpected(loaded.error());
    }
    auto grid = deserialize(loaded->data);
    if (grid) {
        (*grid)->m_config.algoVersion = algoVersion;
    }
    return grid;
}

// ============================================================================
// GPU SSBO upload
// ============================================================================

VoidResult ShProbeGrid::uploadToGpu() {
    if (glGetString == nullptr || glGetString(GL_VERSION) == nullptr) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "No active OpenGL context for ShProbeGrid upload"));
    }
    if (m_probes.empty()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "ShProbeGrid has no probes to upload"));
    }

    // Pack 9 vec4s per probe (sh[0..8].xyz; validity stored in sh[0].w).
    std::vector<float> packed;
    packed.reserve(m_probes.size() * 9u * 4u);
    for (const auto& probe : m_probes) {
        for (std::size_t i = 0; i < 9; ++i) {
            packed.push_back(probe.sh[i].x);
            packed.push_back(probe.sh[i].y);
            packed.push_back(probe.sh[i].z);
            packed.push_back(i == 0 ? probe.validity : 0.0f);
        }
    }

    if (m_gpuBuffer == 0u) {
        glGenBuffers(1, &m_gpuBuffer);
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_gpuBuffer);
    glBufferData(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(packed.size() * sizeof(float)), packed.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    m_gpuBufferUsesGlfw = (glfwGetCurrentContext() != nullptr);
    return {};
}

void ShProbeGrid::releaseGpu() noexcept {
    if (m_gpuBuffer != 0u) {
        // Guard against calling GL functions after glfwTerminate() tears down the driver.
        const bool canDelete =
            m_gpuBufferUsesGlfw ? (glfwGetCurrentContext() != nullptr) : (glGetString != nullptr && glGetString(GL_VERSION) != nullptr);
        if (canDelete) {
            glDeleteBuffers(1, &m_gpuBuffer);
        }
    }
    m_gpuBuffer = 0u;
    m_gpuBufferUsesGlfw = false;
}

} // namespace knot
