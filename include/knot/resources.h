#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#include <glad/gl.h>
#include <GLFW/glfw3.h>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <knot/utility.h>
#include <knot/mesh.h>
#include <knot/texture.h>

namespace knot {

struct Frustum;

/** @brief Sets the game source root used to resolve game-owned files.
 *  An empty path resets to the CMake-configured default, or the current working
 *  directory if unset. */
void setSourceRoot(const std::string& root);
/** @brief Returns the game source root, defaulting to the CMake-configured path
 *  or current working directory. */
const std::string& getSourceRoot();
/** @brief Sets the Not Engine source root used for engine-owned resources.
 *  An empty path resets it to the CMake-configured default. */
void setEngineRoot(const std::string& root);
/** @brief Returns the Not Engine source root configured by CMake or set by the application. */
const std::string& getEngineRoot();

/** @brief Registers game-owned shader source code under a SourceRoot-relative key. */
class ShaderRegistry {
public:
    /** @brief Registers a runtime shader source.
     *
     * Keys are paths relative to SourceRoot, such as "shaders/effect.frag".
     * Registration fails for empty input, duplicate keys, or keys whose filename
     * already exists in the built-in shader registry.
     */
    static bool registerSource(const std::string& key, const std::string& source);
    /** @brief Removes a runtime shader source by key. */
    static bool unregisterSource(const std::string& key);

private:
    static bool findSource(const std::string& key, std::string& source);
    friend class ShaderSource;
};

/** @brief Loads vertex and fragment shader source files. */
class ShaderSource {
public:
    /** @brief Path used to load the vertex shader source. */
    std::string vertexPath;
    /** @brief Path used to load the fragment shader source. */
    std::string fragmentPath;
    /** @brief Loaded vertex shader source text. */
    std::string vertexSourceCode;
    /** @brief Loaded fragment shader source text. */
    std::string fragmentSourceCode;

    /** @brief Loads each shader from the built-in registry, runtime registry, then file path. */
    ShaderSource(std::string v, std::string f);
    /** @brief Creates a ShaderSource directly from in-memory GLSL strings. */
    static std::shared_ptr<ShaderSource> fromStrings(std::string vSrc, std::string fSrc, std::string vLabel = "", std::string fLabel = "");
    /** @brief Reports whether both shader source strings were loaded. */
    bool isValid() const;

private:
    ShaderSource() = default;
};

/** @brief Compiled OpenGL shader program with cached uniform locations. */
class Shader {
public:
    /** @brief Compiles and links sources into a program associated with @p id. */
    Shader(std::shared_ptr<ShaderSource> ss, unsigned int id);
    /** @brief Deletes the OpenGL program when a context is current. */
    ~Shader();

    Shader(const Shader&) = delete;
    Shader& operator=(const Shader&) = delete;

    /** @brief Reports whether shader compilation and linking succeeded. */
    bool isValid() const {
        return valid;
    }

    /** @brief Returns the compiler or linker log recorded on failure, if any. */
    const std::string& getErrorLog() const {
        return errorLog;
    }

    /** @brief Binds this program for subsequent draw calls. */
    void use();
    /** @name Uniform setters
     *  @brief Set a uniform in the currently linked program by name. */
    ///@{
    /** @brief Sets a boolean uniform. */
    void set(const std::string& name, bool value) const;
    /** @brief Sets an integer uniform. */
    void set(const std::string& name, int value) const;
    /** @brief Sets an unsigned integer uniform. */
    void set(const std::string& name, unsigned int value) const;
    /** @brief Sets a floating-point uniform. */
    void set(const std::string& name, float value) const;
    /** @brief Sets a two-component vector uniform. */
    void set(const std::string& name, const glm::vec2& value) const;
    /** @brief Sets a three-component vector uniform. */
    void set(const std::string& name, const glm::vec3& value) const;
    /** @brief Sets a four-component vector uniform. */
    void set(const std::string& name, const glm::vec4& value) const;
    /** @brief Sets a two-component integer vector uniform. */
    void set(const std::string& name, const glm::ivec2& value) const;
    /** @brief Sets a three-component integer vector uniform. */
    void set(const std::string& name, const glm::ivec3& value) const;
    /** @brief Sets a four-component integer vector uniform. */
    void set(const std::string& name, const glm::ivec4& value) const;
    /** @brief Sets a 3x3 matrix uniform. */
    void set(const std::string& name, const glm::mat3& value) const;
    /** @brief Sets a 4x4 matrix uniform. */
    void set(const std::string& name, const glm::mat4& value) const;
    ///@}
    /** @brief Reports whether the linked program exposes an active uniform named @p name. */
    bool hasUniform(const std::string& name) const;
    /** @brief Returns the cached OpenGL uniform location for @p name, or -1 if inactive/missing. */
    int getUniformLocation(const std::string& name) const {
        return uniformLocation(name);
    }
    /** @brief Returns the resource-manager ID assigned to this shader. */
    unsigned int getId() const;
    /** @brief Returns the underlying OpenGL program ID. */
    unsigned int getShaderProgram() const;
    /** @brief Returns the ShaderSource used to build this program, if retained. */
    const std::shared_ptr<ShaderSource>& getSource() const {
        return source;
    }

private:
    int uniformLocation(const std::string& name) const;

    bool valid = false;
    unsigned int shaderProgram = 0;
    unsigned int id = 0;
    std::shared_ptr<ShaderSource> source;
    std::string errorLog;
    mutable std::unordered_map<std::string, int> uniformLocations;
};

/** @brief Factory for the engine's built-in PBR shader sources. */
class PbrShader {
public:
    /** @brief Returns paths for the built-in PBR vertex and fragment shaders. */
    static ShaderSource GetSource();
};

/** @brief Factory for the engine's built-in alpha shader sources. */
class AlphaShader {
public:
    /** @brief Returns paths for the built-in alpha vertex and fragment shaders. */
    static ShaderSource GetSource();
};

/** @brief Factory for the engine's built-in particle billboard shader sources. */
class ParticleShader {
public:
    /** @brief Returns paths for the built-in particle vertex and fragment shaders. */
    static ShaderSource GetSource();
};

/** @brief Extensible GPU vertex deformation hook injected into forward, shadow, and pre-pass shaders.
 *
 * Supply a GLSL snippet defining:
 * @code
 * void knotDeformVertex(inout vec3 position, inout vec3 normal, inout vec3 tangent, vec2 texCoords, uint vertexId)
 * @endcode
 * Because @c vertexId (@c gl_VertexID) is provided, bone skinning, morph targets, and procedural
 * deformations can all be implemented via SSBOs/UBOs/textures without modifying @ref knot::Vertex.
 */
struct VertexDeformer {
    /** @brief Unique cache key identifying this deformation snippet. */
    std::string id;
    /** @brief GLSL snippet defining @c knotDeformVertex(...) (may declare uniforms, UBOs, SSBOs, helpers). */
    std::string glslSource;
    /** @brief Optional callback invoked right before each deformed draw to bind uniforms/SSBOs/textures. */
    std::function<void(Shader&)> bind;
    /** @brief Hint indicating whether the deformation changes over time (invalidates static point shadow cache). */
    bool dynamic = true;
};

/** @brief Base material that binds an associated shader program and optional custom uniforms/textures. */
class Material {
public:
    /** @brief Value types accepted by Material::setUniform(). */
    using UniformValue =
        std::variant<bool, int, unsigned int, float, glm::vec2, glm::vec3, glm::vec4, glm::ivec2, glm::ivec3, glm::ivec4, glm::mat3, glm::mat4>;

    /** @brief Optional callback invoked with the bound shader during bind(). */
    using UniformCallback = std::function<void(Shader&)>;

    /** @brief Texture binding entry applied during bind(). */
    struct TextureBinding {
        std::shared_ptr<Texture> texture;
        int preferredUnit = -1;
    };

    /** @brief Creates a material using @p shader. */
    explicit Material(std::shared_ptr<Shader> shader) : shader(std::move(shader)) {
    }

    virtual ~Material() = default;

    /** @brief Binds the material's shader program and applies custom uniforms/textures when available. */
    virtual void bind() {
        if (shader) {
            shader->use();
            applyCustomUniforms();
        }
    }

    /** @brief Returns the shader used by this material. */
    std::shared_ptr<Shader> getShader() const {
        return shader;
    }

    /** @brief Stores a custom uniform value to upload whenever this material is bound. */
    void setUniform(const std::string& name, UniformValue value) {
        customUniforms[name] = std::move(value);
    }

    /** @brief Removes a stored custom uniform by name. */
    void removeUniform(const std::string& name) {
        customUniforms.erase(name);
    }

    /** @brief Removes all stored custom uniforms. */
    void clearUniforms() {
        customUniforms.clear();
    }

    /** @brief Reports whether a custom uniform named @p name is stored on this material. */
    bool hasUniform(const std::string& name) const {
        return customUniforms.find(name) != customUniforms.end();
    }

    /** @brief Returns the number of stored custom uniforms. */
    std::size_t getUniformCount() const {
        return customUniforms.size();
    }

    /** @brief Reports whether any custom uniforms, custom textures, or uniform callbacks are attached. */
    bool hasCustomBindings() const {
        return !customUniforms.empty() || !customTextures.empty() || static_cast<bool>(uniformCallback);
    }

    /** @brief Stores a custom texture binding (sampler uniform, Texture object, and optional preferred unit).
     *  @details When @p preferredUnit is negative, TextureManager assigns a collision-free slot automatically. */
    void setTexture(const std::string& name, std::shared_ptr<Texture> texture, int preferredUnit = -1) {
        customTextures[name] = TextureBinding{std::move(texture), preferredUnit};
    }

    /** @brief Removes a stored custom texture binding by name. */
    void removeTexture(const std::string& name) {
        customTextures.erase(name);
    }

    /** @brief Removes all stored custom texture bindings. */
    void clearTextures() {
        customTextures.clear();
    }

    /** @brief Sets an optional callback run every time this material is bound (e.g., for per-frame uniforms). */
    void setUniformCallback(UniformCallback callback) {
        uniformCallback = std::move(callback);
    }

    /** @brief Attaches an optional GPU vertex deformer hook used across forward, shadow, and pre-pass rendering. */
    void setVertexDeformer(std::shared_ptr<VertexDeformer> deformer) {
        vertexDeformer = std::move(deformer);
    }

    /** @brief Returns the attached GPU vertex deformer, or nullptr if none is set. */
    const std::shared_ptr<VertexDeformer>& getVertexDeformer() const {
        return vertexDeformer;
    }

    /** @brief Temporarily binds this material using @p overrideShader (used for deformed shader variants). */
    void bindWithShader(std::shared_ptr<Shader> overrideShader) {
        std::shared_ptr<Shader> original = std::move(shader);
        shader = std::move(overrideShader);
        bind();
        shader = std::move(original);
    }

    /** @brief Applies stored custom uniforms, textures, and the optional callback to the bound shader. */
    void applyCustomUniforms() const {
        applyCustomUniforms(true);
    }

protected:
    /** @brief Applies stored custom uniforms, textures, and callback, optionally resetting material slot tracking. */
    void applyCustomUniforms(bool resetSlots) const {
        if (!shader || !shader->isValid()) {
            return;
        }

        auto& textureManager = TextureManager::get();
        if (resetSlots) {
            textureManager.beginMaterialBindings();
        }

        for (const auto& [name, binding] : customTextures) {
            if (!binding.texture || !binding.texture->isValid()) {
                continue;
            }
            textureManager.bindTexture(*shader, name, binding.texture, binding.preferredUnit);
        }

        for (const auto& [name, value] : customUniforms) {
            std::visit([this, &name](const auto& v) { shader->set(name, v); }, value);
        }

        if (uniformCallback) {
            uniformCallback(*shader);
        }
    }

protected:
    /** @brief Shader program used when binding this material. */
    std::shared_ptr<Shader> shader;

private:
    std::unordered_map<std::string, UniformValue> customUniforms;
    std::unordered_map<std::string, TextureBinding> customTextures;
    UniformCallback uniformCallback;
    std::shared_ptr<VertexDeformer> vertexDeformer;
};

/** @brief Diffuse texture material for the built-in alpha shader. */
class TextureMaterial : public Material {
public:
    /** @brief Creates a material using a Texture object.
     *  @param s Shader to use.
     *  @param texture Texture object to bind on unit 0. */
    TextureMaterial(std::shared_ptr<Shader> s, std::shared_ptr<Texture> texture) : Material(std::move(s)), texture(std::move(texture)) {
    }

    /** @brief Returns the diffuse texture assigned to this material. */
    std::shared_ptr<Texture> getTexture() const {
        return texture;
    }

    /** @brief Replaces the diffuse texture assigned to this material. */
    void setDiffuseTexture(std::shared_ptr<Texture> newTexture) {
        texture = std::move(newTexture);
    }

    /** @brief Binds the texture through TextureManager and sets material.diffuse. */
    void bind() override {
        if (!shader)
            return;

        shader->use();
        auto& textureManager = TextureManager::get();
        textureManager.beginMaterialBindings();
        textureManager.bindTexture(*shader, "material.diffuse", texture, 0);
        applyCustomUniforms(false);
    }

private:
    std::shared_ptr<Texture> texture;
};

/** @brief Solid-color texture material backed by a 1x1 Texture object. */
class AlphaMaterial : public TextureMaterial {
public:
    /** @brief Creates a material backed by an owned 1x1 Texture of @p color. */
    AlphaMaterial(std::shared_ptr<Shader> s, glm::vec3 color) : TextureMaterial(std::move(s), Texture::solidColor(color)), color(color) {
    }

private:
    glm::vec3 color;
};

/** @brief Material for the built-in physically based renderer. */
class PbrMaterial : public Material {
public:
    /** @brief Creates a PBR material, generating 1x1 fallback Textures for null maps.
     *  @param s Shader to bind.
     *  @param albedoColor Fallback base color.
     *  @param metallicFactor Fallback metallic value.
     *  @param roughnessFactor Fallback roughness value.
     *  @param aoFactor Fallback ambient-occlusion value.
     *  @param albedoM Optional albedo Texture.
     *  @param metallicM Optional metallic Texture.
     *  @param roughnessM Optional roughness Texture.
     *  @param aoM Optional ambient-occlusion Texture.
     *  @param normalM Optional normal Texture. */
    PbrMaterial(std::shared_ptr<Shader> s, glm::vec3 albedoColor = glm::vec3(1.0f), float metallicFactor = 0.0f, float roughnessFactor = 0.5f,
                float aoFactor = 1.0f, std::shared_ptr<Texture> albedoM = nullptr, std::shared_ptr<Texture> metallicM = nullptr,
                std::shared_ptr<Texture> roughnessM = nullptr, std::shared_ptr<Texture> aoM = nullptr, std::shared_ptr<Texture> normalM = nullptr,
                float opacity = 1.0f, float aoStrength = 1.0f, bool doubleSided = false)
        : Material(std::move(s)), albedoMap(std::move(albedoM)), metallicMap(std::move(metallicM)), roughnessMap(std::move(roughnessM)),
          aoMap(std::move(aoM)), normalMap(std::move(normalM)), baseAlbedo(albedoColor), baseMetallic(metallicFactor), baseRoughness(roughnessFactor),
          baseAo(aoFactor), opacity(glm::clamp(opacity, 0.0f, 1.0f)), aoStrength(glm::clamp(aoStrength, 0.0f, 1.0f)), doubleSided(doubleSided) {
        if (!albedoMap) {
            albedoMap = Texture::solidColor(baseAlbedo);
        }
        if (!metallicMap) {
            metallicMap = Texture::solidColor(glm::vec3(baseMetallic));
        }
        if (!roughnessMap) {
            roughnessMap = Texture::solidColor(glm::vec3(baseRoughness));
        }
        if (!aoMap) {
            aoMap = Texture::solidColor(glm::vec3(baseAo));
        }
        if (!normalMap) {
            normalMap = Texture::solidColor(glm::vec3(0.5f, 0.5f, 1.0f));
        }
    }

    /** @brief Replaces the albedo map; passing nullptr restores the 1x1 fallback color texture. */
    void setAlbedoMap(std::shared_ptr<Texture> tex) {
        albedoMap = tex ? std::move(tex) : Texture::solidColor(baseAlbedo);
    }

    /** @brief Replaces the metallic map; passing nullptr restores the 1x1 fallback texture. */
    void setMetallicMap(std::shared_ptr<Texture> tex) {
        metallicMap = tex ? std::move(tex) : Texture::solidColor(glm::vec3(baseMetallic));
    }

    /** @brief Replaces the roughness map; passing nullptr restores the 1x1 fallback texture. */
    void setRoughnessMap(std::shared_ptr<Texture> tex) {
        roughnessMap = tex ? std::move(tex) : Texture::solidColor(glm::vec3(baseRoughness));
    }

    /** @brief Replaces the ambient-occlusion map; passing nullptr restores the 1x1 fallback texture. */
    void setAoMap(std::shared_ptr<Texture> tex) {
        aoMap = tex ? std::move(tex) : Texture::solidColor(glm::vec3(baseAo));
    }

    /** @brief Replaces the normal map; passing nullptr restores the flat tangent-space normal fallback. */
    void setNormalMap(std::shared_ptr<Texture> tex) {
        normalMap = tex ? std::move(tex) : Texture::solidColor(glm::vec3(0.5f, 0.5f, 1.0f));
    }

    /** @brief Sets the fallback albedo base color. Has no visible effect while an albedo map is set. */
    void setAlbedoColor(const glm::vec3& color) {
        baseAlbedo = color;
        if (albedoMap && albedoMap->isFallback()) {
            albedoMap->updateSolidColor(baseAlbedo);
        }
    }

    /** @brief Sets the fallback metallic factor. Has no visible effect while a metallic map is set. */
    void setMetallic(float metallic) {
        baseMetallic = metallic;
        if (metallicMap && metallicMap->isFallback()) {
            metallicMap->updateSolidColor(glm::vec3(baseMetallic));
        }
    }

    /** @brief Sets the fallback roughness factor. Has no visible effect while a roughness map is set. */
    void setRoughness(float roughness) {
        baseRoughness = roughness;
        if (roughnessMap && roughnessMap->isFallback()) {
            roughnessMap->updateSolidColor(glm::vec3(baseRoughness));
        }
    }

    /** @brief Sets the fallback ambient-occlusion factor. Has no visible effect while an AO map is set. */
    void setAo(float ao) {
        baseAo = ao;
        if (aoMap && aoMap->isFallback()) {
            aoMap->updateSolidColor(glm::vec3(baseAo));
        }
    }

    /** @brief Returns the material opacity used for opaque/translucent classification. */
    float getOpacity() const {
        return opacity;
    }

    /** @brief Returns whether a roughness texture was supplied instead of the scalar fallback. */
    bool hasRoughnessMap() const {
        return roughnessMap && roughnessMap->isValid() && !roughnessMap->isFallback();
    }

    /** @brief Returns whether the bound albedo map uses linear color values (fallback texture). */
    bool isAlbedoMapLinear() const {
        return albedoMap && albedoMap->isFallback();
    }

    /** @brief Binds PBR maps to texture units 0 through 4 via TextureManager. */
    void bind() override {
        if (!shader)
            return;

        shader->use();
        auto& textureManager = TextureManager::get();
        textureManager.beginMaterialBindings();

        textureManager.bindTexture(*shader, "material.albedoMap", albedoMap, 0);
        shader->set("albedoMapIsLinear", isAlbedoMapLinear());

        textureManager.bindTexture(*shader, "material.metallicMap", metallicMap, 1);
        textureManager.bindTexture(*shader, "material.roughnessMap", roughnessMap, 2);

        textureManager.bindTexture(*shader, "material.aoMap", aoMap, 3);
        shader->set("aoStrength", aoStrength);

        textureManager.bindTexture(*shader, "material.normalMap", normalMap, 4);
        shader->set("materialOpacity", opacity);

        applyCustomUniforms(false);
    }

public:
    /** @brief Albedo texture. */
    std::shared_ptr<Texture> albedoMap;
    /** @brief Metallic-factor texture. */
    std::shared_ptr<Texture> metallicMap;
    /** @brief Roughness-factor texture. */
    std::shared_ptr<Texture> roughnessMap;
    /** @brief Ambient-occlusion texture. */
    std::shared_ptr<Texture> aoMap;
    /** @brief Tangent-space normal texture. */
    std::shared_ptr<Texture> normalMap;

    /** @brief Fallback albedo used when no map is provided. */
    glm::vec3 baseAlbedo;
    /** @brief Fallback metallic value used when no map is provided. */
    float baseMetallic;
    /** @brief Fallback roughness value used when no map is provided. */
    float baseRoughness;
    /** @brief Fallback ambient-occlusion value used when no map is provided. */
    float baseAo;
    float opacity;
    float aoStrength;
    bool doubleSided;
};

/** @brief A pairing of mesh geometry and material for a sub-mesh. */
struct SubMesh {
    /** @brief Mesh geometry to draw. */
    std::shared_ptr<Mesh> mesh;
    /** @brief Material applied to the mesh. */
    std::shared_ptr<Material> material;

    SubMesh() = default;

    /** @brief Creates a sub-mesh from mesh geometry and a material. */
    SubMesh(std::shared_ptr<Mesh> mesh, std::shared_ptr<Material> material) : mesh(std::move(mesh)), material(std::move(material)) {
    }
};

/** @brief Renderable model containing one or more sub-meshes with a local bounding sphere. */
struct Model {
    /** @brief List of sub-meshes that comprise this model. */
    std::vector<SubMesh> subMeshes;

    /** @brief Center of the model's local bounding sphere. */
    glm::vec3 boundsCenter = glm::vec3(0.0f);
    /** @brief Radius of the model's local bounding sphere. */
    float boundsRadius = 1.0f;

    Model() = default;

    /** @brief Creates a model with a single sub-mesh and calculates bounds from its vertices. */
    Model(std::shared_ptr<Mesh> mesh, std::shared_ptr<Material> material);

    /** @brief Creates a model from a list of sub-meshes and calculates bounds from their vertices. */
    explicit Model(std::vector<SubMesh> subMeshes);

    /** @brief Recalculates the local bounding sphere from all sub-mesh vertices. */
    void calculateBounds();

    /** @brief Returns the material of a specific sub-mesh, or nullptr if out of range. */
    std::shared_ptr<Material> getMaterial(size_t subMeshIndex = 0) const {
        if (subMeshIndex < subMeshes.size()) {
            return subMeshes[subMeshIndex].material;
        }
        return nullptr;
    }

    /** @brief Replaces the material of a specific sub-mesh.
     *  @return true if replaced successfully; false if subMeshIndex is out of range. */
    bool setMaterial(std::shared_ptr<Material> material, size_t subMeshIndex = 0) {
        if (subMeshIndex < subMeshes.size()) {
            subMeshes[subMeshIndex].material = std::move(material);
            return true;
        }
        return false;
    }

    /** @brief Returns the mesh geometry of a specific sub-mesh, or nullptr if out of range. */
    std::shared_ptr<Mesh> getMesh(size_t subMeshIndex = 0) const {
        if (subMeshIndex < subMeshes.size()) {
            return subMeshes[subMeshIndex].mesh;
        }
        return nullptr;
    }

    /** @brief Replaces the mesh geometry of a specific sub-mesh and recalculates bounds.
     *  @return true if replaced successfully; false if subMeshIndex is out of range. */
    bool setMesh(std::shared_ptr<Mesh> mesh, size_t subMeshIndex = 0) {
        if (subMeshIndex < subMeshes.size()) {
            subMeshes[subMeshIndex].mesh = std::move(mesh);
            calculateBounds();
            return true;
        }
        return false;
    }
};

/** @brief Returns a rotation whose front (-Z) faces @p direction.
 *  Unlike glm::quatLookAt with a fixed +Y up, this stays valid for straight up/down directions. */
glm::quat lookRotation(const glm::vec3& direction);

/** @brief Position, quaternion rotation, and scale in world space. */
class Transform {
public:
    virtual ~Transform() = default;
    /** @brief World-space translation. */
    glm::vec3 position{0.0f};
    /** @brief World-space orientation. */
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    /** @brief Per-axis scale. */
    glm::vec3 scale{1.0f};
    /** @brief Local-space point that rotation and scale are applied around. */
    glm::vec3 pivot{0.0f};

    /** @brief Marks the cached world transform as dirty so it is recomputed on next access. */
    void markTransformDirty() const {
        transformDirty = true;
    }

    /** @brief Reports whether position, rotation, scale, or pivot has changed since the last matrix update. */
    bool isTransformDirty() const;

    /** @brief Returns a monotonically increasing version bumped whenever the local transform changes. */
    std::uint64_t getTransformVersion() const {
        syncTransformDirty();
        return transformVersion;
    }

    /** @brief Returns a monotonically increasing version bumped whenever the effective world transform changes. */
    virtual std::uint64_t getWorldVersion() const {
        return getTransformVersion();
    }

    /** @brief Returns translation * pivot-corrected rotation & scale. */
    virtual glm::mat4 getWorldMatrix() const;
    /** @brief Returns the rotation-derived forward direction. */
    glm::vec3 getFront() const;
    /** @brief Returns the rotation-derived right direction. */
    glm::vec3 getRight() const;
    /** @brief Returns the rotation-derived up direction. */
    glm::vec3 getUp() const;

protected:
    bool syncTransformDirty() const;

private:
    mutable glm::vec3 cachedPosition{0.0f};
    mutable glm::quat cachedRotation{1.0f, 0.0f, 0.0f, 0.0f};
    mutable glm::vec3 cachedScale{1.0f};
    mutable glm::vec3 cachedPivot{0.0f};
    mutable glm::mat4 cachedWorldMatrix{1.0f};
    mutable bool transformDirty = true;
    mutable std::uint64_t transformVersion = 1;
};

/** @brief A transformable scene entity that references a render model. */
class Object : public Transform {
public:
    /** @brief Returns this object's local TRS (with pivot) matrix, ignoring parent and group transforms. */
    glm::mat4 getLocalMatrix() const;
    /** @brief Returns parent world matrix (if valid) * accumulated group transforms * this object's local TRS.
     *  After transformGroup(), position, rotation, scale and pivot describe the
     *  local transform within the accumulated group transform. */
    glm::mat4 getWorldMatrix() const override;
    /** @brief Returns a version bumped when the local, group, or any ancestor transform changes. */
    std::uint64_t getWorldVersion() const override;
    /** @brief Sets the unidirectional parent transform (nullptr detaches to root).
     *  Rejects self-parenting and cyclic hierarchies with a warning.
     *  @return true if applied (or already set), false if rejected. */
    bool setParent(std::shared_ptr<Object> newParent);
    /** @brief Returns the current parent object, or nullptr if unparented or expired. */
    std::shared_ptr<Object> getParent() const;
    /** @brief Object-manager ID, or 0 before registration. */
    unsigned int id = 0;

    /** @brief Geometry and material drawn for this object. */
    std::shared_ptr<Model> model;

    /** @brief Name assigned to this object. */
    std::string name;

    /** @brief Sets this object's name. */
    void setName(const std::string& newName) {
        name = newName;
    }

    /** @brief Returns this object's name. */
    const std::string& getName() const {
        return name;
    }

    /** @brief Reports whether this object's name starts with @p prefix. */
    bool hasNamePrefix(const std::string& prefix) const {
        return name.compare(0, prefix.size(), prefix) == 0;
    }

    /** @brief All group names assigned to this object. */
    std::vector<std::string> groups;

    Object() = default;

    /** @brief Creates an object from an existing model. */
    explicit Object(std::shared_ptr<Model> model) : model(std::move(model)) {
    }

    /** @brief Creates an object from mesh geometry and a material. */
    Object(std::shared_ptr<Mesh> mesh, std::shared_ptr<Material> material) : model(std::make_shared<Model>(std::move(mesh), std::move(material))) {
    }

    /** @brief Creates an object from an existing model and assigns a group. */
    Object(std::shared_ptr<Model> model, std::string group) : model(std::move(model)) {
        addGroup(group);
    }

    /** @brief Creates an object from mesh geometry, a material, and assigns a group. */
    Object(std::shared_ptr<Mesh> mesh, std::shared_ptr<Material> material, std::string group)
        : model(std::make_shared<Model>(std::move(mesh), std::move(material))) {
        addGroup(group);
    }

    virtual ~Object() = default;

    /** @brief Returns the first group name assigned to this object, or nullptr. */
    const char* getGroup() const {
        return groups.empty() ? nullptr : groups.front().c_str();
    }

    /** @brief Replaces this object's groups with the given group. */
    void setGroup(const std::string& newGroup) {
        groups.clear();
        addGroup(newGroup);
    }

    /** @brief Adds this object to an additional group. */
    void addGroup(const std::string& newGroup) {
        if (newGroup.empty()) {
            return;
        }
        for (const auto& g : groups) {
            if (g == newGroup) {
                return;
            }
        }
        groups.push_back(newGroup);
    }

    /** @brief Removes this object from a group. */
    void removeGroup(const std::string& groupName) {
        for (auto it = groups.begin(); it != groups.end();) {
            if (*it == groupName) {
                it = groups.erase(it);
            } else {
                ++it;
            }
        }
    }

    /** @brief Reports whether this object belongs to @p groupName. */
    bool isInGroup(const std::string& groupName) const {
        for (const auto& g : groups) {
            if (g == groupName) {
                return true;
            }
        }
        return false;
    }

    /** @brief Returns all groups assigned to this object. */
    const std::vector<std::string>& getGroups() const {
        return groups;
    }

    /** @brief Returns the material of a specific sub-mesh from the object's model. */
    std::shared_ptr<Material> getMaterial(size_t subMeshIndex = 0) const {
        return model ? model->getMaterial(subMeshIndex) : nullptr;
    }

    /** @brief Replaces the material of a specific sub-mesh in the object's model.
     *  @return true if replaced successfully; false if model is null or index is out of range. */
    bool setMaterial(std::shared_ptr<Material> material, size_t subMeshIndex = 0) {
        return model ? model->setMaterial(std::move(material), subMeshIndex) : false;
    }

    /** @brief Returns the mesh geometry of a specific sub-mesh from the object's model. */
    std::shared_ptr<Mesh> getMesh(size_t subMeshIndex = 0) const {
        return model ? model->getMesh(subMeshIndex) : nullptr;
    }

    /** @brief Replaces the mesh geometry of a specific sub-mesh in the object's model.
     *  @return true if replaced successfully; false if model is null or index is out of range. */
    bool setMesh(std::shared_ptr<Mesh> mesh, size_t subMeshIndex = 0) {
        return model ? model->setMesh(std::move(mesh), subMeshIndex) : false;
    }

    /** @brief Tests the model's bounding sphere against @p frustum using this object's transform. */
    bool isVisible(const Frustum& frustum) const;

    /**
     * @brief Tests the model's bounding sphere against @p frustum using @p worldMatrix.
     *
     * The model's local bounding sphere is transformed into world space and
     * conservatively scaled using the full world matrix, including group scale
     * and shear.
     *
     * @param frustum The frustum to test against.
     * @param worldMatrix The world transform used to calculate the sphere position.
     * @return true if the bounding sphere intersects the frustum; false otherwise.
     */
    bool isVisible(const Frustum& frustum, const glm::mat4& worldMatrix) const;

private:
    friend class ObjectManager;
    std::weak_ptr<Object> parent;
    mutable std::weak_ptr<Object> cachedParent;
    mutable std::uint64_t cachedParentVersion = 0;
    glm::mat4 groupTransform{1.0f};
    mutable bool groupTransformDirty = true;
    mutable glm::mat4 cachedObjectWorldMatrix{1.0f};
    mutable std::uint64_t cachedLocalVersion = 0;
    mutable std::uint64_t objectWorldVersion = 1;
};

/** @brief Base class for transformable scene lights. */
class Light : public Transform {
public:
    /** @brief Light-manager ID, or 0 before registration. */
    unsigned int id = 0;

    /** @brief RGB light color. */
    glm::vec3 color{1.0f};
    /** @brief Brightness multiplier. */
    float intensity = 1.0f;

    Light() = default;

    /** @brief Creates a light with color, intensity, and position. */
    Light(glm::vec3 lightColor, float lightIntensity, glm::vec3 position = glm::vec3(0.0f)) : color(lightColor), intensity(lightIntensity) {
        this->position = position;
    }

    virtual ~Light() = default;
};

/** @brief Omnidirectional point light used by the PBR renderer. */
class PbrPointLight : public Light {
public:
    /** @brief Whether this light casts shadows. Lighting remains active when false. */
    bool castsShadow = true;
    /** @brief Optional influence radius override; zero uses the intensity-derived radius. */
    float radius = 0.0f;

    /** @brief Creates a point light at @p pos with color @p col and brightness @p bright. */
    PbrPointLight(glm::vec3 pos = glm::vec3(0.0f), glm::vec3 col = glm::vec3(1.0f), float bright = 1.0f) : Light(col, bright, pos) {
    }
};

/** @brief Directional light with separate ambient, diffuse, and specular terms. */
class DirLight : public Light {
public:
    glm::vec3 ambient{0.05f};
    glm::vec3 diffuse{0.8f};
    glm::vec3 specular{1.0f};

    DirLight(glm::vec3 direction = glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3 ambient = glm::vec3(0.05f), glm::vec3 diffuse = glm::vec3(0.8f),
             glm::vec3 specular = glm::vec3(1.0f))
        : ambient(ambient), diffuse(diffuse), specular(specular) {
        if (glm::length(direction) > 0.0f) {
            rotation = lookRotation(direction);
        }
    }

    /** @brief Returns the light direction derived from its rotation. */
    glm::vec3 getDirection() const {
        return getFront();
    }
};

} // namespace knot
