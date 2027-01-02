#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <knot/camera.h>
#include <knot/error.h>
#include <knot/gpu_particle.h>
#include <knot/loading.h>
#include <knot/manager.h>
#include <knot/particle.h>
#include <knot/sh_probe_grid.h>

namespace knot {

/** @brief Local reflection probe configuration and its baked cubemaps. */
struct ReflectionProbe {
    glm::vec3 position{0.0f};
    glm::vec3 boundsMin{-1.0f};
    glm::vec3 boundsMax{1.0f};
    int resolution = 128;
    unsigned int cubeMap = 0;
    unsigned int irradianceMap = 0;
    unsigned int prefilterMap = 0;
};

/** @brief Collection of objects, lights, resources, camera, and environment maps. */
class Scene {
public:
    /** @brief Callback invoked by update() once per engine frame. */
    using UpdateCallback = std::function<void(Scene&, float)>;

    /** @brief Callback invoked by fixedUpdate() on each fixed simulation step. */
    using FixedUpdateCallback = std::function<void(Scene&, float)>;

    /** @brief Creates an empty scene. */
    Scene();
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;
    /** @brief Releases scene-owned objects, shaders, and environment textures. */
    ~Scene();

    /** @brief Removes objects, lights, environment maps, and the update callback. */
    void clear();
    /** @brief Clears the scene. */
    void shutdown();

    /** @brief Returns the scene object manager. */
    ObjectManager& getObjectManager();
    /** @brief Returns the scene light manager. */
    LightManager& getLightManager();
    /** @brief Returns the active camera. @pre A camera has been assigned. */
    Camera& getCamera();
    /** @brief Returns the active camera. @pre A camera has been assigned. */
    const Camera& getCamera() const;
    /** @brief Replaces the active camera. */
    void setCamera(std::shared_ptr<Camera> cam);

    /** @brief Sets the per-frame scene update callback. */
    void setUpdateCallback(UpdateCallback callback);

    /** @brief Sets the fixed-timestep scene simulation callback. */
    void setFixedUpdateCallback(FixedUpdateCallback callback);

    /**
     * @brief Registers a particle system that the scene advances and draws.
     *
     * The scene keeps a shared reference to the system, so the caller may drop
     * its own. Registered systems are updated by update() before the update
     * callback runs and are drawn by Renderer::renderScene() after the opaque
     * and translucent object passes.
     *
     * @param system Particle system to take ownership of; null is ignored.
     */
    void addParticleSystem(std::shared_ptr<ParticleSystem> system);

    /**
     * @brief Returns the registered particle systems.
     *
     * The pointers stay valid until the next addParticleSystem(), clear() or
     * destruction of the scene.
     */
    const std::vector<const ParticleSystem*>& getParticleSystems() const {
        return particleSystemView;
    }

    /** @brief Removes every registered particle system. */
    void clearParticleSystems();

    /**
     * @brief Registers a GPU particle system that the scene advances and draws.
     *
     * The scene keeps a shared reference to the system. Registered systems are
     * updated by update() before the update callback runs and are drawn by
     * Renderer::renderScene() after the CPU particle pass.
     *
     * @param system GPU particle system to take ownership of; null is ignored.
     */
    void addGpuParticleSystem(std::shared_ptr<GpuParticleSystem> system);

    /**
     * @brief Returns the registered GPU particle systems.
     *
     * The pointers stay valid until the next addGpuParticleSystem(), clear(),
     * clearGpuParticleSystems(), or destruction of the scene.
     */
    const std::vector<const GpuParticleSystem*>& getGpuParticleSystems() const {
        return gpuParticleSystemView;
    }

    /** @brief Removes every registered GPU particle system. */
    void clearGpuParticleSystems();

    /** @brief Invokes the update callback when one is registered.
     *  Registered particle systems are advanced first.
     *  @param dt Elapsed frame time in seconds. */
    void update(float dt);

    /** @brief Invokes the fixed-timestep callback when one is registered.
     *  @param fixedDt Fixed simulation step duration in seconds. */
    void fixedUpdate(float fixedDt);

    /** @brief Loads an equirectangular HDR environment and derives IBL maps. */
    VoidResult loadHDRMap(const std::string& path);

    /** @brief Derives the environment cubemap and IBL maps from an existing equirectangular HDR Texture. */
    VoidResult setHDRMap(const std::shared_ptr<Texture>& hdrTexture);

    /** @brief Loads a separate HDR sky cubemap used only when capturing the local reflection probe. */
    VoidResult loadProbeHDRMap(const std::string& path);

    /** @brief Sets the probe-only sky cubemap directly from an existing equirectangular HDR Texture. */
    VoidResult setProbeHDRMap(const std::shared_ptr<Texture>& hdrTexture);

    /** @brief Create and configure a separate, solid-color HDR skymap to be used exclusively when capturing local reflection probes. */
    VoidResult setProbeSolidColor(glm::vec3 color);

    /** @brief Returns the environment cubemap texture. */
    std::shared_ptr<Texture> getCubeMapTexture() const {
        return cubeMap;
    }

    /** @brief Returns the probe-only sky cubemap texture, falling back to the global environment cubemap. */
    std::shared_ptr<Texture> getProbeCubeMapTexture() const {
        return probeCubeMap ? probeCubeMap : cubeMap;
    }

    /** @brief Returns the diffuse irradiance cubemap texture. */
    std::shared_ptr<Texture> getIrradianceMapTexture() const {
        return irradianceMap;
    }

    /** @brief Returns the prefilter map texture. */
    std::shared_ptr<Texture> getPrefilterMapTexture() const {
        return prefilterMap;
    }

    /** @brief Returns the environment cubemap texture handle. */
    unsigned int getCubeMap() const {
        return cubeMap ? cubeMap->getNativeHandle() : 0u;
    }

    /** @brief Returns the probe-only sky cubemap handle, falling back to the global environment cubemap. */
    unsigned int getProbeCubeMap() const {
        return probeCubeMap ? probeCubeMap->getNativeHandle() : getCubeMap();
    }

    /** @brief Returns the diffuse irradiance cubemap handle. */
    unsigned int getIrradianceMap() const {
        return irradianceMap ? irradianceMap->getNativeHandle() : 0u;
    }

    /** @brief Returns the prefilter map handle. */
    unsigned int getPrefilterMap() const {
        return prefilterMap ? prefilterMap->getNativeHandle() : 0u;
    }

    /** @brief Configures the scene's local reflection probe.
     *  A successful change invalidates any previously captured maps.
     *  The probe position must lie inside its bounds; resolution must be a
     *  power of two from 16 through 2048.
     *  @return InvalidArgument if the position, bounds, or resolution are invalid. */
    VoidResult setReflectionProbe(const glm::vec3& position, const glm::vec3& boundsMin, const glm::vec3& boundsMax, int resolution = 128);

    /** @brief Returns the configured reflection probe, or nullptr if none is configured. */
    const ReflectionProbe* getReflectionProbe() const {
        return reflectionProbe ? &*reflectionProbe : nullptr;
    }

    /** @brief Assigns a 3D SH probe grid for broad diffuse GI (separating reflection probe to specular only). */
    void setShProbeGrid(std::shared_ptr<ShProbeGrid> grid) {
        shProbeGrid = std::move(grid);
    }

    /** @brief Returns the active 3D SH probe grid, or nullptr if none is assigned. */
    std::shared_ptr<ShProbeGrid> getShProbeGrid() const {
        return shProbeGrid;
    }

    /** @brief Loads a scene from a Seno JSON file (supports versions up to 11).
     *  Missing or incompatible versions are rejected before clearing the scene.
     *  Relative external assets are resolved against the .seno file's directory.
     *  v11 adds unidirectional object 'parent' references (name or ID, resolved
     *  in a second pass), extended PBR material/texture/light/camera/sky fields,
     *  'reflectionProbe', 'settings', 'postProcess', and 'particles'.
     *  @return Success or a load/parse error. */
    VoidResult loadSeno(const std::string& path);

    /** @brief Loads a glTF (.gltf / .glb) file as a scene.
     *
     *  All mesh nodes in the default glTF scene are converted into knot::Objects
     *  and registered with the ObjectManager.  Each node's name (if present) is
     *  assigned as the object's first group.  PBR materials and textures are
     *  loaded from the file.
     *  glTF animations are not imported or played back.
     *  @param path Absolute or relative path to the .gltf or .glb file.
     *  @return Success or a load/parse error. */
    VoidResult loadGLTF(const std::string& path);

    /** @brief 2-phase asynchronous glTF scene load using a background worker LoadingTask. */
    VoidResult loadGLTFAsync(LoadingTask& task, const std::string& path);

    /** @brief Loads an FBX (.fbx) file as a scene using ufbx.
     *  @warning Experimental temporary feature. API and behavior may change or be removed.
     *  @param path Absolute or relative path to the .fbx file.
     *  @return Success or a load/parse error. */
    VoidResult loadFBX(const std::string& path);

    /** @brief 2-phase asynchronous FBX scene load using a background worker LoadingTask.
     *  @warning Experimental temporary feature. API and behavior may change or be removed. */
    VoidResult loadFBXAsync(LoadingTask& task, const std::string& path);

private:
    friend class Renderer;

    void releaseReflectionProbeMaps();

    ObjectManager objectManager;
    LightManager lightManager;

    UpdateCallback updateCallback;
    FixedUpdateCallback fixedUpdateCallback;

    /** @brief Particle systems owned by the scene. */
    std::vector<std::shared_ptr<ParticleSystem>> particleSystems;

    /** @brief Non-owning view of particleSystems handed to the renderer. */
    std::vector<const ParticleSystem*> particleSystemView;

    /** @brief Rebuilds particleSystemView after the owning list changes. */
    void rebuildParticleSystemView();

    /** @brief GPU particle systems owned by the scene. */
    std::vector<std::shared_ptr<GpuParticleSystem>> gpuParticleSystems;

    /** @brief Non-owning view of gpuParticleSystems handed to the renderer. */
    std::vector<const GpuParticleSystem*> gpuParticleSystemView;

    /** @brief Rebuilds gpuParticleSystemView after the owning list changes. */
    void rebuildGpuParticleSystemView();

    std::shared_ptr<Camera> camera;

    std::shared_ptr<Texture> cubeMap;
    std::shared_ptr<Texture> probeCubeMap;
    std::shared_ptr<Texture> irradianceMap;
    std::shared_ptr<Texture> prefilterMap;
    std::optional<ReflectionProbe> reflectionProbe;
    std::shared_ptr<ShProbeGrid> shProbeGrid;
};

} // namespace knot
