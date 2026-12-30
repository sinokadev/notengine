#include <cmath>
#include <iostream>
#include <utility>

#include <knot/scene.h>
#include <glad/gl.h>
#include <GLFW/glfw3.h>

#include <knot/mesh.h>
#include <knot/renderer.h>
#include <knot/utility.h>
#include <knot/utility/mesh_helper.h>

namespace knot {
namespace {
std::shared_ptr<Texture> createCubeMapFromHDRTexture(const std::shared_ptr<Texture>& hdrTexture, int size = 512) {
    if (!hdrTexture || !hdrTexture->isValid()) {
        return nullptr;
    }
    const unsigned int native = bakeHDRMapToCubemap(hdrTexture->getNativeHandle(), size);
    if (native == 0) {
        return nullptr;
    }
    TextureDesc desc;
    desc.type = TextureType::TextureCube;
    desc.format = TextureFormat::RGBA16F;
    desc.width = size;
    desc.height = size;
    desc.minFilter = TextureFilter::LinearMipmapLinear;
    desc.magFilter = TextureFilter::Linear;
    desc.wrapS = TextureWrap::ClampToEdge;
    desc.wrapT = TextureWrap::ClampToEdge;
    desc.wrapR = TextureWrap::ClampToEdge;
    desc.generateMipmaps = false;
    return Texture::wrapNative(native, desc, true);
}

std::shared_ptr<Texture> wrapBakedCubeMap(unsigned int native, int size, bool mipmapped) {
    if (native == 0) {
        return nullptr;
    }
    TextureDesc desc;
    desc.type = TextureType::TextureCube;
    desc.format = TextureFormat::RGBA16F;
    desc.width = size;
    desc.height = size;
    desc.minFilter = mipmapped ? TextureFilter::LinearMipmapLinear : TextureFilter::Linear;
    desc.magFilter = TextureFilter::Linear;
    desc.wrapS = TextureWrap::ClampToEdge;
    desc.wrapT = TextureWrap::ClampToEdge;
    desc.wrapR = TextureWrap::ClampToEdge;
    desc.generateMipmaps = false;
    return Texture::wrapNative(native, desc, true);
}
} // namespace

Scene::Scene() = default;

Scene::~Scene() {
    Renderer::get().clearActiveScene(this);
    shutdown();
}

void Scene::clear() {
    objectManager.clear();
    lightManager.clear();
    releaseReflectionProbeMaps();
    reflectionProbe.reset();

    probeCubeMap.reset();
    cubeMap.reset();
    irradianceMap.reset();
    prefilterMap.reset();

    updateCallback = nullptr;
    fixedUpdateCallback = nullptr;

    clearParticleSystems();
    clearGpuParticleSystems();
}

void Scene::releaseReflectionProbeMaps() {
    if (!reflectionProbe)
        return;

    const unsigned int maps[] = {reflectionProbe->cubeMap, reflectionProbe->irradianceMap, reflectionProbe->prefilterMap};
    if (glfwGetCurrentContext() != nullptr)
        glDeleteTextures(3, maps);

    reflectionProbe->cubeMap = 0;
    reflectionProbe->irradianceMap = 0;
    reflectionProbe->prefilterMap = 0;
}

VoidResult Scene::setReflectionProbe(const glm::vec3& position, const glm::vec3& boundsMin, const glm::vec3& boundsMax, int resolution) {
    const bool validBounds = boundsMin.x < boundsMax.x && boundsMin.y < boundsMax.y && boundsMin.z < boundsMax.z;
    const bool validResolution = resolution >= 16 && resolution <= 2048 && (resolution & (resolution - 1)) == 0;
    const bool positionInsideBounds = position.x >= boundsMin.x && position.x <= boundsMax.x && position.y >= boundsMin.y &&
                                      position.y <= boundsMax.y && position.z >= boundsMin.z && position.z <= boundsMax.z;
    if (!validBounds || !validResolution || !positionInsideBounds || !std::isfinite(position.x) || !std::isfinite(position.y) ||
        !std::isfinite(position.z) || !std::isfinite(boundsMin.x) || !std::isfinite(boundsMin.y) || !std::isfinite(boundsMin.z) ||
        !std::isfinite(boundsMax.x) || !std::isfinite(boundsMax.y) || !std::isfinite(boundsMax.z)) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid reflection probe position, bounds, or resolution"));
    }

    releaseReflectionProbeMaps();
    reflectionProbe = ReflectionProbe{position, boundsMin, boundsMax, resolution};
    return {};
}

void Scene::shutdown() {
    clear();
}

VoidResult Scene::loadHDRMap(const std::string& path) {
    const auto hdrTexture = Texture::fromHDRFile(path);
    if (!hdrTexture || !hdrTexture->isValid()) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "Failed to load HDR texture: " + path));
    }
    return setHDRMap(hdrTexture);
}

VoidResult Scene::setHDRMap(const std::shared_ptr<Texture>& hdrTexture) {
    auto newCubeMap = createCubeMapFromHDRTexture(hdrTexture, 512);
    if (!newCubeMap || !newCubeMap->isValid()) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "Failed to create environment cubemap from HDR texture"));
    }

    auto newIrradianceMap = wrapBakedCubeMap(bakeCubemapToIrradianceMap(newCubeMap->getNativeHandle(), 32), 32, false);
    auto newPrefilterMap = wrapBakedCubeMap(bakeCubemapToPrefilterMap(newCubeMap->getNativeHandle(), 128), 128, true);
    if (!newIrradianceMap || !newPrefilterMap) {
        return std::unexpected(make_error(ErrorCode::OpenGLError, "Failed to bake IBL maps from HDR texture"));
    }

    cubeMap = std::move(newCubeMap);
    irradianceMap = std::move(newIrradianceMap);
    prefilterMap = std::move(newPrefilterMap);
    return {};
}

VoidResult Scene::loadProbeHDRMap(const std::string& path) {
    const auto hdrTexture = Texture::fromHDRFile(path);
    if (!hdrTexture || !hdrTexture->isValid()) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "Failed to load probe HDR texture: " + path));
    }
    return setProbeHDRMap(hdrTexture);
}

VoidResult Scene::setProbeHDRMap(const std::shared_ptr<Texture>& hdrTexture) {
    auto newProbeCubeMap = createCubeMapFromHDRTexture(hdrTexture, 512);
    if (!newProbeCubeMap || !newProbeCubeMap->isValid()) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "Failed to create probe cubemap from HDR texture"));
    }

    probeCubeMap = std::move(newProbeCubeMap);
    return {};
}

VoidResult Scene::setProbeSolidColor(glm::vec3 color) {
    auto newProbeCube = Texture::solidCubeMap(color);
    if (!newProbeCube || !newProbeCube->isValid()) {
        return std::unexpected(make_error(ErrorCode::OpenGLError, "Failed to create solid color probe cubemap"));
    }

    probeCubeMap = std::move(newProbeCube);
    return {};
}

void Scene::setUpdateCallback(UpdateCallback callback) {
    updateCallback = std::move(callback);
}

void Scene::setFixedUpdateCallback(FixedUpdateCallback callback) {
    fixedUpdateCallback = std::move(callback);
}

ObjectManager& Scene::getObjectManager() {
    return objectManager;
}

LightManager& Scene::getLightManager() {
    return lightManager;
}

Camera& Scene::getCamera() {
    return *camera;
}

const Camera& Scene::getCamera() const {
    return *camera;
}

void Scene::setCamera(std::shared_ptr<Camera> cam) {
    camera = std::move(cam);
}

void Scene::update(float dt) {
    // Advance the scene-owned particle systems before user code runs, so a
    // callback that moves a system origin still affects the next frame only
    // in the way the caller expects.
    for (const auto& system : particleSystems) {
        if (system)
            system->update(dt);
    }

    for (const auto& system : gpuParticleSystems) {
        if (system)
            system->update(dt);
    }

    if (updateCallback) {
        updateCallback(*this, dt);
    }
}

void Scene::fixedUpdate(float fixedDt) {
    if (fixedUpdateCallback) {
        fixedUpdateCallback(*this, fixedDt);
    }
}

void Scene::addParticleSystem(std::shared_ptr<ParticleSystem> system) {
    if (!system)
        return;

    particleSystems.push_back(std::move(system));
    rebuildParticleSystemView();
}

void Scene::clearParticleSystems() {
    particleSystems.clear();
    particleSystemView.clear();
}

void Scene::rebuildParticleSystemView() {
    particleSystemView.clear();
    particleSystemView.reserve(particleSystems.size());

    for (const auto& system : particleSystems)
        particleSystemView.push_back(system.get());
}

void Scene::addGpuParticleSystem(std::shared_ptr<GpuParticleSystem> system) {
    if (!system)
        return;

    gpuParticleSystems.push_back(std::move(system));
    rebuildGpuParticleSystemView();
}

void Scene::clearGpuParticleSystems() {
    gpuParticleSystems.clear();
    gpuParticleSystemView.clear();
}

void Scene::rebuildGpuParticleSystemView() {
    gpuParticleSystemView.clear();
    gpuParticleSystemView.reserve(gpuParticleSystems.size());

    for (const auto& system : gpuParticleSystems)
        gpuParticleSystemView.push_back(system.get());
}

VoidResult Scene::loadGLTF(const std::string& path) {
    auto shader = ShaderManager::get().getShader("pbrShader");
    if (!shader) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "GLTF: pbrShader not found in ShaderManager"));
    }

    GLTFParseResult result = loadSceneGLTF(path, shader);
    if (result.objects.empty() && result.lights.empty()) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "GLTF: No objects or lights loaded from: " + path));
    }

    std::vector<unsigned int> registeredObjects;
    registeredObjects.reserve(result.objects.size());
    std::vector<unsigned int> registeredLights;
    registeredLights.reserve(result.lights.size());
    auto rollback = [&]() {
        for (unsigned int id : registeredObjects) {
            objectManager.removeObject(id);
        }
        for (unsigned int id : registeredLights) {
            lightManager.removeLight(id);
        }
    };

    for (auto& obj : result.objects) {
        auto reg = objectManager.registerObject(obj);
        if (!reg) {
            rollback();
            return std::unexpected(reg.error());
        }
        registeredObjects.push_back(*reg);
    }

    for (auto& light : result.lights) {
        auto reg = lightManager.registerLight(light);
        if (!reg) {
            rollback();
            return std::unexpected(reg.error());
        }
        registeredLights.push_back(*reg);
    }

    return {};
}

VoidResult Scene::loadFBX(const std::string& path) {
    auto shader = ShaderManager::get().getShader("pbrShader");
    if (!shader) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "FBX: pbrShader not found in ShaderManager"));
    }

    FBXParseResult result = loadSceneFBX(path, shader);
    if (result.objects.empty() && result.lights.empty()) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "FBX: No objects or lights loaded from: " + path));
    }

    std::vector<unsigned int> registeredObjects;
    registeredObjects.reserve(result.objects.size());
    std::vector<unsigned int> registeredLights;
    registeredLights.reserve(result.lights.size());
    auto rollback = [&]() {
        for (unsigned int id : registeredObjects) {
            objectManager.removeObject(id);
        }
        for (unsigned int id : registeredLights) {
            lightManager.removeLight(id);
        }
    };

    for (auto& obj : result.objects) {
        auto reg = objectManager.registerObject(obj);
        if (!reg) {
            rollback();
            return std::unexpected(reg.error());
        }
        registeredObjects.push_back(*reg);
    }

    for (auto& light : result.lights) {
        auto reg = lightManager.registerLight(light);
        if (!reg) {
            rollback();
            return std::unexpected(reg.error());
        }
        registeredLights.push_back(*reg);
    }

    return {};
}

VoidResult Scene::loadGLTFAsync(LoadingTask& task, const std::string& path) {
    auto shader = ShaderManager::get().getShader("pbrShader");
    if (!shader) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "GLTF: pbrShader not found in ShaderManager"));
    }

    auto parsed = std::make_shared<GLTFParseResult>(loadSceneGLTFAsync(path, shader, task));
    if (task.isCancelled()) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "GLTF async load cancelled"));
    }
    if (parsed->objects.empty() && parsed->lights.empty()) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "GLTF: No objects or lights loaded from: " + path));
    }

    task.enqueueMainThread([this, parsed]() -> VoidResult {
        for (auto& obj : parsed->objects) {
            if (auto reg = objectManager.registerObject(obj); !reg) {
                return std::unexpected(reg.error());
            }
        }
        for (auto& light : parsed->lights) {
            if (auto reg = lightManager.registerLight(light); !reg) {
                return std::unexpected(reg.error());
            }
        }
        return {};
    });

    return {};
}

VoidResult Scene::loadFBXAsync(LoadingTask& task, const std::string& path) {
    auto shader = ShaderManager::get().getShader("pbrShader");
    if (!shader) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "FBX: pbrShader not found in ShaderManager"));
    }

    auto parsed = std::make_shared<FBXParseResult>(loadSceneFBXAsync(path, shader, task));
    if (task.isCancelled()) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "FBX async load cancelled"));
    }
    if (parsed->objects.empty() && parsed->lights.empty()) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "FBX: No objects or lights loaded from: " + path));
    }

    task.enqueueMainThread([this, parsed]() -> VoidResult {
        for (auto& obj : parsed->objects) {
            if (auto reg = objectManager.registerObject(obj); !reg) {
                return std::unexpected(reg.error());
            }
        }
        for (auto& light : parsed->lights) {
            if (auto reg = lightManager.registerLight(light); !reg) {
                return std::unexpected(reg.error());
            }
        }
        return {};
    });

    return {};
}
} // namespace knot
