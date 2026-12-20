#include <knot/resources.h>
#include <knot/camera.h>

#include <fstream>
#include <iostream>
#include <sstream>
#include <filesystem>
#include <cmath>
#include <limits>
#include <mutex>
#include <unordered_map>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "GeneratedShaders.h"

namespace knot {

unsigned int createSolidColorTexture(glm::vec3 color);

namespace {

std::string sourceRoot;
std::mutex runtimeShaderSourcesMutex;
std::unordered_map<std::string, std::string> runtimeShaderSources;

#ifdef NOTENGINE_SOURCE_ROOT
constexpr const char* kDefaultSourceRoot = NOTENGINE_SOURCE_ROOT;
#else
constexpr const char* kDefaultSourceRoot = "";
#endif

#ifdef NOTENGINE_ENGINE_ROOT
constexpr const char* kDefaultEngineRoot = NOTENGINE_ENGINE_ROOT;
#else
constexpr const char* kDefaultEngineRoot = "";
#endif

std::string normalizeRoot(const std::string& root) {
    const std::filesystem::path path = root.empty() ? std::filesystem::current_path() : std::filesystem::absolute(root);
    std::string normalized = path.lexically_normal().string();
    if (!normalized.empty() && normalized.back() != '/' && normalized.back() != '\\') {
        normalized += std::filesystem::path::preferred_separator;
    }
    return normalized;
}

std::string engineRoot = normalizeRoot(kDefaultEngineRoot);

std::string loadShaderSource(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return {};
    }
    std::ostringstream source;
    source << file.rdbuf();
    return source.str();
}

std::string normalizeShaderKey(const std::string& key) {
    std::filesystem::path normalized(key);
    if (normalized.is_absolute()) {
        const std::filesystem::path root = std::filesystem::path(getSourceRoot()).lexically_normal();
        const std::filesystem::path relative = normalized.lexically_normal().lexically_relative(root);
        if (!relative.empty() && relative.is_relative() && *relative.begin() != "..") {
            normalized = relative;
        }
    }
    return normalized.lexically_normal().generic_string();
}

unsigned int compileShader(unsigned int type, const char* source, const char* label, std::string& errorLog) {
    unsigned int shader = glCreateShader(type);
    if (shader == 0) {
        errorLog = std::string("Failed to create ") + label + " shader object";
        return 0;
    }
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);

    int success = 0;
    char log[512] = {};
    glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
    if (!success) {
        glGetShaderInfoLog(shader, 512, nullptr, log);
        errorLog = std::string("Failed to compile ") + label + " shader: " + log;
        glDeleteShader(shader);
        return 0;
    }

    return shader;
}

} // namespace

void setSourceRoot(const std::string& root) {
    sourceRoot = normalizeRoot(root.empty() ? kDefaultSourceRoot : root);
}

const std::string& getSourceRoot() {
    if (sourceRoot.empty()) {
        sourceRoot = normalizeRoot(kDefaultSourceRoot);
    }
    return sourceRoot;
}

void setEngineRoot(const std::string& root) {
    engineRoot = normalizeRoot(root.empty() ? kDefaultEngineRoot : root);
}

const std::string& getEngineRoot() {
    return engineRoot;
}

bool ShaderRegistry::registerSource(const std::string& key, const std::string& source) {
    if (key.empty() || source.empty()) {
        return false;
    }

    const std::string normalizedKey = normalizeShaderKey(key);
    if (normalizedKey.empty() || normalizedKey == "." || std::filesystem::path(normalizedKey).is_absolute()) {
        return false;
    }
    const std::string filename = std::filesystem::path(normalizedKey).filename().string();
    if (Shaders::Registry.count(filename)) {
        return false;
    }

    std::lock_guard<std::mutex> lock(runtimeShaderSourcesMutex);
    return runtimeShaderSources.emplace(normalizedKey, source).second;
}

bool ShaderRegistry::unregisterSource(const std::string& key) {
    if (key.empty()) {
        return false;
    }

    const std::string normalizedKey = normalizeShaderKey(key);
    std::lock_guard<std::mutex> lock(runtimeShaderSourcesMutex);
    return runtimeShaderSources.erase(normalizedKey) != 0;
}

bool ShaderRegistry::findSource(const std::string& key, std::string& source) {
    if (key.empty()) {
        return false;
    }

    const std::string normalizedKey = normalizeShaderKey(key);
    std::lock_guard<std::mutex> lock(runtimeShaderSourcesMutex);
    const auto found = runtimeShaderSources.find(normalizedKey);
    if (found == runtimeShaderSources.end()) {
        return false;
    }
    source = found->second;
    return true;
}

ShaderSource::ShaderSource(std::string v, std::string f) : vertexPath(v), fragmentPath(f) {
    std::string vName = std::filesystem::path(v).filename().string();
    std::string fName = std::filesystem::path(f).filename().string();

    if (Shaders::Registry.count(vName)) {
        vertexSourceCode = Shaders::Registry.at(vName);
    } else if (!ShaderRegistry::findSource(v, vertexSourceCode)) {
        vertexSourceCode = loadShaderSource(v);
    }
    if (Shaders::Registry.count(fName)) {
        fragmentSourceCode = Shaders::Registry.at(fName);
    } else if (!ShaderRegistry::findSource(f, fragmentSourceCode)) {
        fragmentSourceCode = loadShaderSource(f);
    }
    if (vertexSourceCode.empty()) {
        std::cerr << "[Error] Failed to load vertex shader source: " << v << std::endl;
    }
    if (fragmentSourceCode.empty()) {
        std::cerr << "[Error] Failed to load fragment shader source: " << f << std::endl;
    }
}
bool ShaderSource::isValid() const {
    return !vertexSourceCode.empty() && !fragmentSourceCode.empty();
}

Shader::Shader(std::shared_ptr<ShaderSource> ss, unsigned int shaderId) : id(shaderId) {
    if (!ss || !ss->isValid()) {
        return;
    }

    const char* vertexCode = ss->vertexSourceCode.c_str();
    const char* fragmentCode = ss->fragmentSourceCode.c_str();

    unsigned int vertexShader = compileShader(GL_VERTEX_SHADER, vertexCode, "vertex", errorLog);
    if (vertexShader == 0) {
        return;
    }

    unsigned int fragmentShader = compileShader(GL_FRAGMENT_SHADER, fragmentCode, "fragment", errorLog);
    if (fragmentShader == 0) {
        glDeleteShader(vertexShader);
        return;
    }

    shaderProgram = glCreateProgram();
    if (shaderProgram == 0) {
        errorLog = "Failed to create shader program object";
        glDeleteShader(vertexShader);
        glDeleteShader(fragmentShader);
        return;
    }
    glAttachShader(shaderProgram, vertexShader);
    glAttachShader(shaderProgram, fragmentShader);
    glLinkProgram(shaderProgram);

    int success = 0;
    char log[512] = {};
    glGetProgramiv(shaderProgram, GL_LINK_STATUS, &success);
    if (!success) {
        glGetProgramInfoLog(shaderProgram, 512, nullptr, log);
        errorLog = std::string("Failed to link shaders: ") + log;
        glDeleteProgram(shaderProgram);
        shaderProgram = 0;
        glDeleteShader(vertexShader);
        glDeleteShader(fragmentShader);
        return;
    }

    glDeleteShader(vertexShader);
    glDeleteShader(fragmentShader);
    valid = true;
}

Shader::~Shader() {
    if (shaderProgram != 0) {
        if (glfwGetCurrentContext() != nullptr) {
            glDeleteProgram(shaderProgram);
        }
        shaderProgram = 0;
    }
}

void Shader::use() {
    if (valid) {
        glUseProgram(shaderProgram);
    }
}

int Shader::uniformLocation(const std::string& name) const {
    auto cached = uniformLocations.find(name);
    if (cached != uniformLocations.end()) {
        return cached->second;
    }

    const int location = glGetUniformLocation(shaderProgram, name.c_str());
    uniformLocations.emplace(name, location);
    return location;
}

void Shader::set(const std::string& name, bool value) const {
    const int location = uniformLocation(name);
    if (location >= 0) {
        glUniform1i(location, static_cast<int>(value));
    }
}

void Shader::set(const std::string& name, int value) const {
    const int location = uniformLocation(name);
    if (location >= 0) {
        glUniform1i(location, value);
    }
}

void Shader::set(const std::string& name, float value) const {
    const int location = uniformLocation(name);
    if (location >= 0) {
        glUniform1f(location, value);
    }
}

void Shader::set(const std::string& name, const glm::vec2& value) const {
    const int location = uniformLocation(name);
    if (location >= 0) {
        glUniform2fv(location, 1, &value[0]);
    }
}

void Shader::set(const std::string& name, const glm::vec3& value) const {
    const int location = uniformLocation(name);
    if (location >= 0) {
        glUniform3fv(location, 1, &value[0]);
    }
}

void Shader::set(const std::string& name, const glm::mat4& value) const {
    const int location = uniformLocation(name);
    if (location >= 0) {
        glUniformMatrix4fv(location, 1, GL_FALSE, &value[0][0]);
    }
}

unsigned int Shader::getId() const {
    return id;
}

unsigned int Shader::getShaderProgram() const {
    return shaderProgram;
}

ShaderSource AlphaShader::GetSource() {
    return ShaderSource(getEngineRoot() + "shaders/alpha.vert", getEngineRoot() + "shaders/alpha.frag");
}

ShaderSource PbrShader::GetSource() {
    return ShaderSource(getEngineRoot() + "shaders/alpha.vert", getEngineRoot() + "shaders/pbr.frag");
}

ShaderSource ParticleShader::GetSource() {
    return ShaderSource(getEngineRoot() + "shaders/particle.vert", getEngineRoot() + "shaders/particle.frag");
}

Model::Model(std::shared_ptr<Mesh> mesh, std::shared_ptr<Material> material) {
    if (mesh || material) {
        subMeshes.emplace_back(std::move(mesh), std::move(material));
    }
    calculateBounds();
}

Model::Model(std::vector<SubMesh> subMeshes) : subMeshes(std::move(subMeshes)) {
    calculateBounds();
}

void Model::calculateBounds() {
    bool hasVertices = false;
    glm::vec3 minPos(std::numeric_limits<float>::max());
    glm::vec3 maxPos(std::numeric_limits<float>::lowest());

    for (const auto& subMesh : subMeshes) {
        if (!subMesh.mesh || subMesh.mesh->vertices.empty())
            continue;

        for (const auto& v : subMesh.mesh->vertices) {
            minPos = glm::min(minPos, v.Position);
            maxPos = glm::max(maxPos, v.Position);
            hasVertices = true;
        }
    }

    if (!hasVertices) {
        boundsCenter = glm::vec3(0.0f);
        boundsRadius = 0.0f;
        return;
    }

    boundsCenter = (minPos + maxPos) * 0.5f;

    float maxDistSq = 0.0f;
    for (const auto& subMesh : subMeshes) {
        if (!subMesh.mesh || subMesh.mesh->vertices.empty())
            continue;

        for (const auto& v : subMesh.mesh->vertices) {
            glm::vec3 diff = v.Position - boundsCenter;
            float distSq = glm::dot(diff, diff);
            if (distSq > maxDistSq) {
                maxDistSq = distSq;
            }
        }
    }
    boundsRadius = std::sqrt(maxDistSq);
}

glm::mat4 Transform::getWorldMatrix() const {
    glm::mat4 T = glm::translate(glm::mat4(1.0f), position);
    glm::mat4 R = glm::mat4_cast(rotation);
    glm::mat4 S = glm::scale(glm::mat4(1.0f), scale);
    glm::mat4 toPivot = glm::translate(glm::mat4(1.0f), pivot);
    glm::mat4 fromPivot = glm::translate(glm::mat4(1.0f), -pivot);

    return T * toPivot * R * S * fromPivot;
}

glm::mat4 Object::getWorldMatrix() const {
    return groupTransform * Transform::getWorldMatrix();
}

bool Object::isVisible(const Frustum& frustum) const {
    return isVisible(frustum, getWorldMatrix());
}

bool Object::isVisible(const Frustum& frustum, const glm::mat4& worldMatrix) const {
    if (!model)
        return false;

    if (model->boundsRadius <= 0.0f) {
        model->calculateBounds();
    }

    glm::vec3 center = glm::vec3(worldMatrix * glm::vec4(model->boundsCenter, 1.0f));

    // The maximum absolute row sum of A^T A bounds its largest eigenvalue.
    // Unlike decomposing TRS, this remains conservative under group-induced shear.
    const glm::mat3 linear(worldMatrix);
    const glm::mat3 gram = glm::transpose(linear) * linear;
    float maxRowSum = 0.0f;
    for (int row = 0; row < 3; ++row) {
        float rowSum = 0.0f;
        for (int col = 0; col < 3; ++col) {
            rowSum += std::abs(gram[col][row]);
        }
        maxRowSum = glm::max(maxRowSum, rowSum);
    }
    float radius = model->boundsRadius * std::sqrt(maxRowSum);

    return frustum.intersectsSphere(center, radius);
}

glm::quat lookRotation(const glm::vec3& direction) {
    const glm::vec3 front = glm::normalize(direction);
    // quatLookAt with +Y up breaks down once front is (almost) vertical. Only in that case use the
    // up a -Z facing transform ends with after pitching straight down/up, which keeps +X as right.
    // Anything less vertical keeps the old +Y up result so cameras don't change roll.
    const bool vertical = 1.0f - front.y * front.y < 1e-4f;
    const glm::vec3 up = vertical ? glm::vec3(0.0f, 0.0f, front.y > 0.0f ? 1.0f : -1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    return glm::quatLookAt(front, up);
}

glm::vec3 Transform::getFront() const {
    return glm::normalize(rotation * glm::vec3(0.0f, 0.0f, -1.0f));
}

glm::vec3 Transform::getRight() const {
    return glm::normalize(rotation * glm::vec3(1.0f, 0.0f, 0.0f));
}

glm::vec3 Transform::getUp() const {
    return glm::normalize(rotation * glm::vec3(0.0f, 1.0f, 0.0f));
}
} // namespace knot
