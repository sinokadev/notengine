#include <fstream>
#include <iostream>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <unordered_set>
#include <nlohmann/json.hpp>

#include <knot/scene.h>
#include <glad/gl.h>
#include <GLFW/glfw3.h>

#include <knot/mesh.h>
#include <knot/post.h>
#include <knot/renderer.h>
#include <knot/utility.h>
#include <knot/utility/mesh_helper.h>

#include "scene_asset_path.h"

namespace knot {
namespace {
bool isGLTFPath(const std::string& path) {
    std::string extension = std::filesystem::path(path).extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return extension == ".gltf" || extension == ".glb";
}

// operator[] on a const json array does no bounds check, so "position": [1] used to read past
// the end. These throw instead; loadSeno() turns the exception into a load error.
std::vector<float> readFloats(const nlohmann::json& parent, const char* key, std::size_t count) {
    const auto& value = parent.at(key);
    if (!value.is_array() || value.size() != count) {
        throw std::runtime_error(std::string("'") + key + "' must be an array of " + std::to_string(count) + " numbers");
    }

    std::vector<float> result;
    result.reserve(count);
    for (const auto& component : value) {
        result.push_back(component.get<float>());
    }
    return result;
}

glm::vec2 readVec2(const nlohmann::json& parent, const char* key) {
    const auto v = readFloats(parent, key, 2);
    return glm::vec2(v[0], v[1]);
}

glm::vec3 readVec3(const nlohmann::json& parent, const char* key) {
    const auto v = readFloats(parent, key, 3);
    return glm::vec3(v[0], v[1], v[2]);
}

// Seno stores quaternions as [w, x, y, z].
glm::quat readQuat(const nlohmann::json& parent, const char* key) {
    const auto v = readFloats(parent, key, 4);
    return glm::quat(v[0], v[1], v[2], v[3]);
}

glm::vec4 readVec4(const nlohmann::json& parent, const char* key) {
    const auto v = readFloats(parent, key, 4);
    return glm::vec4(v[0], v[1], v[2], v[3]);
}

std::string toLowerCopy(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

ToneMapMode parseToneMapMode(const nlohmann::json& value) {
    if (value.is_number_integer()) {
        const int mode = value.get<int>();
        if (mode >= static_cast<int>(ToneMapMode::ACES) && mode <= static_cast<int>(ToneMapMode::SoftLegacy)) {
            return static_cast<ToneMapMode>(mode);
        }
        throw std::runtime_error("tonemap_mode integer out of range");
    }
    if (!value.is_string()) {
        throw std::runtime_error("tonemap_mode must be a string or integer");
    }
    const std::string mode = toLowerCopy(value.get<std::string>());
    if (mode == "aces")
        return ToneMapMode::ACES;
    if (mode == "agx")
        return ToneMapMode::AgX;
    if (mode == "neutral")
        return ToneMapMode::Neutral;
    if (mode == "reinhard")
        return ToneMapMode::Reinhard;
    if (mode == "hablefilmic" || mode == "hable_filmic")
        return ToneMapMode::HableFilmic;
    if (mode == "lottes")
        return ToneMapMode::Lottes;
    if (mode == "uchimura")
        return ToneMapMode::Uchimura;
    if (mode == "linear")
        return ToneMapMode::Linear;
    if (mode == "softlegacy" || mode == "soft_legacy")
        return ToneMapMode::SoftLegacy;
    throw std::runtime_error("Unknown tonemap_mode: " + value.get<std::string>());
}

ParticleBlendMode parseParticleBlendMode(const nlohmann::json& value) {
    if (!value.is_string()) {
        throw std::runtime_error("particle blendMode must be a string ('alpha' or 'additive')");
    }
    const std::string mode = toLowerCopy(value.get<std::string>());
    if (mode == "alpha")
        return ParticleBlendMode::Alpha;
    if (mode == "additive")
        return ParticleBlendMode::Additive;
    throw std::runtime_error("Unknown particle blendMode: " + value.get<std::string>());
}

void applyParticleSettings(const nlohmann::json& data, ParticleSystemSettings& settings) {
    if (data.contains("maxParticles"))
        settings.maxParticles = data.at("maxParticles").get<unsigned int>();
    if (data.contains("emissionRate"))
        settings.emissionRate = data.at("emissionRate").get<float>();
    if (data.contains("spawnHalfExtents"))
        settings.spawnHalfExtents = readVec3(data, "spawnHalfExtents");
    if (data.contains("lifetimeRange"))
        settings.lifetimeRange = readVec2(data, "lifetimeRange");
    if (data.contains("speedRange"))
        settings.speedRange = readVec2(data, "speedRange");
    if (data.contains("direction"))
        settings.direction = readVec3(data, "direction");
    if (data.contains("directionJitter"))
        settings.directionJitter = data.at("directionJitter").get<float>();
    if (data.contains("gravity"))
        settings.gravity = readVec3(data, "gravity");
    if (data.contains("wind"))
        settings.wind = readVec3(data, "wind");
    if (data.contains("drag"))
        settings.drag = data.at("drag").get<float>();
    if (data.contains("sizeRange"))
        settings.sizeRange = readVec2(data, "sizeRange");
    if (data.contains("color"))
        settings.color = readVec4(data, "color");
}

void applyRuntimeSettings(const nlohmann::json& data) {
    auto& rs = runtime_settings;
    if (data.contains("csm"))
        rs.csm = data.at("csm").get<bool>();
    if (data.contains("skymap"))
        rs.skymap = data.at("skymap").get<bool>();
    if (data.contains("shadow"))
        rs.shadow = data.at("shadow").get<bool>();
    if (data.contains("ssao"))
        rs.ssao = data.at("ssao").get<bool>();
    if (data.contains("ssgi"))
        rs.ssgi = data.at("ssgi").get<bool>();
    if (data.contains("ssgi_intensity"))
        rs.ssgi_intensity = data.at("ssgi_intensity").get<float>();
    if (data.contains("ssgi_radius"))
        rs.ssgi_radius = data.at("ssgi_radius").get<float>();
    if (data.contains("ssr"))
        rs.ssr = data.at("ssr").get<bool>();
    if (data.contains("ssr_intensity"))
        rs.ssr_intensity = data.at("ssr_intensity").get<float>();
    if (data.contains("ssr_max_distance"))
        rs.ssr_max_distance = data.at("ssr_max_distance").get<float>();
    if (data.contains("ssr_full_resolution"))
        rs.ssr_full_resolution = data.at("ssr_full_resolution").get<bool>();
    if (data.contains("height_fog"))
        rs.height_fog = data.at("height_fog").get<bool>();
    if (data.contains("fog_density"))
        rs.fog_density = data.at("fog_density").get<float>();
    if (data.contains("fog_height"))
        rs.fog_height = data.at("fog_height").get<float>();
    if (data.contains("fog_height_falloff"))
        rs.fog_height_falloff = data.at("fog_height_falloff").get<float>();
    if (data.contains("fog_max_distance"))
        rs.fog_max_distance = data.at("fog_max_distance").get<float>();
    if (data.contains("fog_color"))
        rs.fog_color = readVec3(data, "fog_color");
    if (data.contains("fog_sun_color"))
        rs.fog_sun_color = readVec3(data, "fog_sun_color");
    if (data.contains("reflection_probe"))
        rs.reflection_probe = data.at("reflection_probe").get<bool>();
    if (data.contains("reflection_probe_intensity"))
        rs.reflection_probe_intensity = data.at("reflection_probe_intensity").get<float>();
    if (data.contains("sky_ibl_intensity"))
        rs.sky_ibl_intensity = data.at("sky_ibl_intensity").get<float>();
    if (data.contains("ambient"))
        rs.ambient = data.at("ambient").get<float>();
    if (data.contains("exposure"))
        rs.exposure = data.at("exposure").get<float>();
    if (data.contains("auto_exposure"))
        rs.auto_exposure = data.at("auto_exposure").get<bool>();
    if (data.contains("auto_exposure_min"))
        rs.auto_exposure_min = data.at("auto_exposure_min").get<float>();
    if (data.contains("auto_exposure_max"))
        rs.auto_exposure_max = data.at("auto_exposure_max").get<float>();
    if (data.contains("auto_exposure_speed"))
        rs.auto_exposure_speed = data.at("auto_exposure_speed").get<float>();
    if (data.contains("exposure_compensation"))
        rs.exposure_compensation = data.at("exposure_compensation").get<float>();
    if (data.contains("tonemap_mode"))
        rs.tonemap_mode = parseToneMapMode(data.at("tonemap_mode"));
    if (data.contains("dir_shadow_bias"))
        rs.dir_shadow_bias = data.at("dir_shadow_bias").get<float>();
    if (data.contains("dir_shadow_slope_bias"))
        rs.dir_shadow_slope_bias = data.at("dir_shadow_slope_bias").get<float>();
    if (data.contains("dir_shadow_frustum_width"))
        rs.dir_shadow_frustum_width = data.at("dir_shadow_frustum_width").get<float>();
    if (data.contains("dir_shadow_cascade_split_lambda"))
        rs.dir_shadow_cascade_split_lambda = data.at("dir_shadow_cascade_split_lambda").get<float>();
    if (data.contains("point_shadow_bias"))
        rs.point_shadow_bias = data.at("point_shadow_bias").get<float>();
    if (data.contains("point_shadow_slope_bias"))
        rs.point_shadow_slope_bias = data.at("point_shadow_slope_bias").get<float>();
    if (data.contains("shadow_pcf_steps"))
        rs.shadow_pcf_steps = data.at("shadow_pcf_steps").get<int>();
    if (data.contains("pcss"))
        rs.pcss = data.at("pcss").get<bool>();
    if (data.contains("pcss_light_size"))
        rs.pcss_light_size = data.at("pcss_light_size").get<float>();
    if (data.contains("pcss_blocker_samples"))
        rs.pcss_blocker_samples = data.at("pcss_blocker_samples").get<int>();
    if (data.contains("pcss_pcf_samples"))
        rs.pcss_pcf_samples = data.at("pcss_pcf_samples").get<int>();
    if (data.contains("refraction"))
        rs.refraction = data.at("refraction").get<bool>();
    if (data.contains("refraction_strength"))
        rs.refraction_strength = data.at("refraction_strength").get<float>();
    if (data.contains("refraction_ior"))
        rs.refraction_ior = data.at("refraction_ior").get<float>();
}

void warnPostResult(const char* name, const VoidResult& res) {
    if (!res && res.error().code != ErrorCode::NotFound) {
        std::cerr << "[Warning] Seno postProcess." << name << ": " << res.error().message << '\n';
    }
}

void applyPostProcessSettings(const nlohmann::json& data) {
    if (data.contains("bloom") && data["bloom"].is_object()) {
        const auto& b = data["bloom"];
        if (b.value("enabled", true)) {
            post::BloomOptions opts;
            opts.threshold = b.value("threshold", opts.threshold);
            opts.knee = b.value("knee", opts.knee);
            opts.intensity = b.value("intensity", opts.intensity);
            opts.filterRadius = b.value("filterRadius", opts.filterRadius);
            opts.mipCount = b.value("mipCount", opts.mipCount);
            warnPostResult("bloom", post::enableBloom(opts));
        } else {
            warnPostResult("bloom", post::disableBloom());
        }
    }
    if (data.contains("fxaa") && data["fxaa"].is_object()) {
        const auto& f = data["fxaa"];
        if (f.value("enabled", true)) {
            post::FxaaOptions opts;
            opts.lumaThreshold = f.value("lumaThreshold", opts.lumaThreshold);
            opts.relativeThreshold = f.value("relativeThreshold", opts.relativeThreshold);
            opts.edgeThreshold = f.value("edgeThreshold", opts.edgeThreshold);
            warnPostResult("fxaa", post::enableFxaa(opts));
        } else {
            warnPostResult("fxaa", post::disableFxaa());
        }
    }
    if (data.contains("smaa") && data["smaa"].is_object()) {
        const auto& s = data["smaa"];
        if (s.value("enabled", true)) {
            post::SmaaOptions opts;
            opts.edgeThreshold = s.value("edgeThreshold", opts.edgeThreshold);
            opts.maxSearchSteps = s.value("maxSearchSteps", opts.maxSearchSteps);
            opts.localContrastAdaptation = s.value("localContrastAdaptation", opts.localContrastAdaptation);
            warnPostResult("smaa", post::enableSmaa(opts));
        } else {
            warnPostResult("smaa", post::disableSmaa());
        }
    }
    if (data.contains("godRays") && data["godRays"].is_object()) {
        const auto& g = data["godRays"];
        if (g.value("enabled", true)) {
            post::GodRaysOptions opts;
            opts.density = g.value("density", opts.density);
            opts.decay = g.value("decay", opts.decay);
            opts.weight = g.value("weight", opts.weight);
            opts.exposure = g.value("exposure", opts.exposure);
            opts.threshold = g.value("threshold", opts.threshold);
            warnPostResult("godRays", post::enableGodRays(opts));
        } else {
            warnPostResult("godRays", post::disableGodRays());
        }
    }
    if (data.contains("vignette") && data["vignette"].is_object()) {
        const auto& v = data["vignette"];
        if (v.value("enabled", true)) {
            post::VignetteOptions opts;
            opts.intensity = v.value("intensity", opts.intensity);
            opts.radius = v.value("radius", opts.radius);
            opts.softness = v.value("softness", opts.softness);
            if (v.contains("color")) {
                opts.color = readVec3(v, "color");
            }
            warnPostResult("vignette", post::enableVignette(opts));
        } else {
            warnPostResult("vignette", post::disableVignette());
        }
    }
}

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

VoidResult Scene::loadSeno(const std::string& path) {
    std::ifstream file(path);

    if (!file.is_open()) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "Failed to open Seno scene: " + path));
    }

    try {
        const auto sceneDirectory = std::filesystem::absolute(path).parent_path();
        const auto resolveAssetPath = [&sceneDirectory](const std::string& assetPath) {
            return resolveSceneAssetPath(assetPath, sceneDirectory, getSourceRoot());
        };
        nlohmann::json scene;
        file >> scene;

        // Reject incompatible documents before discarding the current scene or loading assets.
        if (!scene.is_object() || !scene.contains("version") || !scene["version"].is_number_integer()) {
            return std::unexpected(make_error(ErrorCode::ParseFailed, "Seno requires integer version (1..11)"));
        }
        const int senoVersion = scene["version"].get<int>();
        if (senoVersion < 1 || senoVersion > 11) {
            return std::unexpected(
                make_error(ErrorCode::ParseFailed, "Unsupported Seno version: " + std::to_string(senoVersion) + " (supported: 1..11)"));
        }
        if (scene.contains("objects")) {
            if (!scene["objects"].is_array())
                return std::unexpected(make_error(ErrorCode::ParseFailed, "Seno 'objects' must be an array"));
            for (const auto& object : scene["objects"]) {
                if (!object.is_object() || (object.contains("name") && !object["name"].is_string()))
                    return std::unexpected(make_error(ErrorCode::ParseFailed, "Seno object entry must be an object with optional string 'name'"));
                if (senoVersion >= 11 && object.contains("parent") && !object["parent"].is_null() && !object["parent"].is_string() &&
                    !object["parent"].is_number_integer()) {
                    return std::unexpected(make_error(ErrorCode::ParseFailed, "Object 'parent' must be a string name, integer ID, or null"));
                }
                if (!object.contains("pivot"))
                    continue;
                const auto& pivot = object["pivot"];
                if (!pivot.is_array() || pivot.size() != 3) {
                    return std::unexpected(make_error(ErrorCode::ParseFailed, "Object pivot must contain three finite numbers"));
                }
                for (const auto& component : pivot) {
                    if (!component.is_number() || !std::isfinite(component.get<float>())) {
                        return std::unexpected(make_error(ErrorCode::ParseFailed, "Object pivot must contain three finite numbers"));
                    }
                }
            }
        }

        // Everything below is built into locals first. The current scene is only replaced
        // once the whole file has loaded, so a broken file no longer wipes it.

        // ------------------------------------------------------------
        // Sky
        // ------------------------------------------------------------

        bool hasHDRSky = false;
        std::string skyPath;
        bool hasProbeHDR = false;
        std::string probeSkyPath;
        bool hasProbeSolidColor = false;
        glm::vec3 probeSolidColor(0.0f);

        if (scene.contains("sky")) {
            const auto& sky = scene["sky"];

            const std::string type = sky.value("type", "");

            if (type == "HDR") {
                hasHDRSky = true;
                skyPath = resolveAssetPath(sky.value("path", ""));
                if (skyPath.empty()) {
                    return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid or disallowed sky asset path"));
                }
            }

            if (senoVersion >= 11) {
                if (sky.contains("probePath") && sky["probePath"].is_string()) {
                    probeSkyPath = resolveAssetPath(sky["probePath"].get<std::string>());
                    if (probeSkyPath.empty()) {
                        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid or disallowed sky probePath asset path"));
                    }
                    hasProbeHDR = true;
                } else if (sky.contains("probeColor")) {
                    probeSolidColor = readVec3(sky, "probeColor");
                    hasProbeSolidColor = true;
                }
            }
        }

        // ------------------------------------------------------------
        // Meshes
        // ------------------------------------------------------------

        std::vector<std::shared_ptr<Mesh>> meshes;

        if (scene.contains("meshes")) {
            const auto& meshArray = scene["meshes"];

            if (!meshArray.is_array()) {
                return std::unexpected(make_error(ErrorCode::ParseFailed, "'meshes' must be an array"));
            }

            for (const auto& meshData : meshArray) {
                std::shared_ptr<Mesh> mesh;

                // External mesh
                if (meshData.is_string()) {
                    std::string meshPath = meshData.get<std::string>();
                    meshPath = resolveAssetPath(meshPath);
                    if (meshPath.empty()) {
                        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid or disallowed mesh asset path"));
                    }

                    if (isGLTFPath(meshPath)) {
                        return std::unexpected(
                            make_error(ErrorCode::InvalidArgument, R"(glTF includes materials; use models[{"obj": "path.gltf"}] instead of meshes)"));
                    }

                    mesh = loadModelOBJ(meshPath);

                    if (!mesh) {
                        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "Failed to load mesh: " + meshPath));
                    }
                }

                // Embedded mesh
                else if (meshData.is_object()) {
                    const std::string type = meshData.value("type", "embedded");

                    if (type != "embedded") {
                        return std::unexpected(make_error(ErrorCode::ParseFailed, "Unknown embedded mesh type: " + type));
                    }

                    if (!meshData.contains("vertices") || !meshData.contains("indices")) {
                        return std::unexpected(make_error(ErrorCode::ParseFailed, "Embedded mesh is missing vertices or indices"));
                    }

                    mesh = std::make_shared<Mesh>();

                    for (const auto& vertexData : meshData["vertices"]) {
                        Vertex vertex{};

                        vertex.Position = readVec3(vertexData, "position");

                        if (vertexData.contains("normal")) {
                            vertex.Normal = readVec3(vertexData, "normal");
                        } else {
                            vertex.Normal = glm::vec3(0.0f, 1.0f, 0.0f);
                        }

                        if (vertexData.contains("texcoord")) {
                            vertex.TexCoords = readVec2(vertexData, "texcoord");
                        } else {
                            vertex.TexCoords = glm::vec2(0.0f);
                        }

                        if (vertexData.contains("tangent")) {
                            vertex.Tangent = readVec3(vertexData, "tangent");
                        } else {
                            vertex.Tangent = glm::vec3(0.0f);
                        }

                        mesh->vertices.push_back(vertex);
                    }

                    for (const auto& index : meshData["indices"]) {
                        // get<unsigned int>() wraps silently, so -1 or 2^32 would turn into some other index.
                        if (!index.is_number_integer() || index.get<std::int64_t>() < 0 ||
                            index.get<std::int64_t>() > std::numeric_limits<unsigned int>::max()) {
                            return std::unexpected(make_error(ErrorCode::ParseFailed, "Embedded mesh indices must be non-negative 32-bit integers"));
                        }
                        mesh->indices.push_back(index.get<unsigned int>());
                    }

                    if (mesh->vertices.empty() || mesh->indices.empty()) {
                        return std::unexpected(make_error(ErrorCode::ParseFailed, "Embedded mesh is empty"));
                    }

                    if (!isValidTriangleList(mesh->indices, mesh->vertices.size())) {
                        return std::unexpected(
                            make_error(ErrorCode::ParseFailed, "Embedded mesh indices must form whole triangles and stay below the vertex count"));
                    }

                    // Compute tangents when missing.
                    bool hasTangent = false;

                    for (const auto& vertex : mesh->vertices) {
                        if (glm::length(vertex.Tangent) > 0.0001f) {
                            hasTangent = true;
                            break;
                        }
                    }

                    if (!hasTangent) {
                        calculateMeshTangents(mesh->vertices, mesh->indices);
                    }

                    mesh->indexCount = static_cast<unsigned int>(mesh->indices.size());

                    mesh->setup();
                }

                else {
                    return std::unexpected(make_error(ErrorCode::ParseFailed, "Invalid mesh entry"));
                }

                meshes.push_back(mesh);
            }
        }

        // ------------------------------------------------------------
        // Materials
        // ------------------------------------------------------------

        std::vector<std::shared_ptr<Material>> materials;

        if (scene.contains("materials")) {
            for (const auto& materialData : scene["materials"]) {

                const std::string shaderName = materialData.value("shader", "");

                if (shaderName == "pbrShader") {
                    auto shader = ShaderManager::get().getShader("pbrShader");

                    if (!shader) {
                        return std::unexpected(make_error(ErrorCode::NotInitialized, "Failed to find shader: " + shaderName));
                    }

                    glm::vec3 albedo(1.0f);

                    if (materialData.contains("albedo")) {
                        const auto& c = materialData["albedo"];

                        if (!c.is_array() || c.size() != 3) {
                            return std::unexpected(make_error(ErrorCode::ParseFailed, "Invalid albedo value"));
                        }

                        albedo = glm::vec3(c[0].get<float>(), c[1].get<float>(), c[2].get<float>());
                    }

                    const float metallic = materialData.value("metallic", 0.0f);
                    const float roughness = materialData.value("roughness", 0.5f);
                    const float ao = materialData.value("ao", 1.0f);

                    if (senoVersion >= 11) {
                        const float opacity = materialData.value("opacity", 1.0f);
                        const float aoStrength = materialData.value("aoStrength", 1.0f);
                        const bool doubleSided = materialData.value("doubleSided", false);

                        auto loadOptionalTexture = [&](const char* key) -> std::shared_ptr<Texture> {
                            if (!materialData.contains(key) || !materialData[key].is_string()) {
                                return nullptr;
                            }
                            const std::string texPath = resolveAssetPath(materialData[key].get<std::string>());
                            if (texPath.empty()) {
                                throw std::runtime_error(std::string("Invalid or disallowed material texture path for '") + key + "'");
                            }
                            auto tex = Texture::fromFile(texPath);
                            if (!tex || !tex->isValid()) {
                                throw std::runtime_error(std::string("Failed to load material texture '") + key + "': " + texPath);
                            }
                            return tex;
                        };

                        auto albedoMap = loadOptionalTexture("albedoMap");
                        auto metallicMap = loadOptionalTexture("metallicMap");
                        auto roughnessMap = loadOptionalTexture("roughnessMap");
                        auto aoMap = loadOptionalTexture("aoMap");
                        auto normalMap = loadOptionalTexture("normalMap");

                        materials.push_back(std::make_shared<PbrMaterial>(shader, albedo, metallic, roughness, ao, std::move(albedoMap),
                                                                          std::move(metallicMap), std::move(roughnessMap), std::move(aoMap),
                                                                          std::move(normalMap), opacity, aoStrength, doubleSided));
                    } else {
                        materials.push_back(std::make_shared<PbrMaterial>(shader, albedo, metallic, roughness, ao));
                    }
                } else {
                    return std::unexpected(make_error(ErrorCode::ParseFailed, "Unknown shader: " + shaderName));
                }
            }
        }

        // ------------------------------------------------------------
        // Models
        // ------------------------------------------------------------

        std::vector<std::shared_ptr<Model>> models;

        if (scene.contains("models")) {
            for (const auto& modelData : scene["models"]) {

                // --------------------------------------------------------
                // External OBJ (+ optional MTL), or glTF with its own materials
                // --------------------------------------------------------

                if (modelData.contains("obj")) {
                    std::string objPath = modelData.value("obj", "");

                    if (objPath.empty()) {
                        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Model asset path is empty"));
                    }

                    objPath = resolveAssetPath(objPath);
                    if (objPath.empty()) {
                        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid or disallowed model asset path"));
                    }

                    const bool isGLTF = isGLTFPath(objPath);
                    if (isGLTF && (modelData.contains("mesh") || modelData.contains("material") || modelData.contains("submeshes"))) {
                        return std::unexpected(make_error(ErrorCode::InvalidArgument,
                                                          "glTF models use only 'obj'; mesh, material and submeshes overrides are not supported"));
                    }

                    auto shader = ShaderManager::get().getShader("pbrShader");

                    if (!shader) {
                        return std::unexpected(make_error(ErrorCode::NotInitialized, "Failed to find shader: pbrShader"));
                    }

                    auto loadedModel = isGLTF ? loadModelGLTF(objPath, shader) : loadModelOBJWithMTL(objPath, shader);

                    if (!loadedModel) {
                        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "Failed to load model: " + objPath));
                    }

                    models.push_back(std::move(loadedModel));

                    continue;
                }

                // --------------------------------------------------------
                // Submeshes (array of {mesh, material})
                // --------------------------------------------------------

                if (modelData.contains("submeshes") && modelData["submeshes"].is_array()) {
                    auto model = std::make_shared<Model>();
                    for (const auto& subData : modelData["submeshes"]) {
                        const int meshIndex = subData.value("mesh", -1);
                        const int materialIndex = subData.value("material", -1);

                        if (meshIndex < 0 || meshIndex >= static_cast<int>(meshes.size())) {
                            return std::unexpected(make_error(ErrorCode::ParseFailed, "Submesh mesh index out of range"));
                        }

                        if (materialIndex < 0 || materialIndex >= static_cast<int>(materials.size())) {
                            return std::unexpected(make_error(ErrorCode::ParseFailed, "Submesh material index out of range"));
                        }

                        model->subMeshes.emplace_back(meshes[meshIndex], materials[materialIndex]);
                    }
                    model->calculateBounds();
                    models.push_back(std::move(model));
                    continue;
                }

                // --------------------------------------------------------
                // Mesh + Material
                // --------------------------------------------------------

                const int meshIndex = modelData.value("mesh", -1);

                const int materialIndex = modelData.value("material", -1);

                if (meshIndex < 0 || meshIndex >= static_cast<int>(meshes.size())) {
                    return std::unexpected(make_error(ErrorCode::ParseFailed, "Model mesh index out of range"));
                }

                if (materialIndex < 0 || materialIndex >= static_cast<int>(materials.size())) {
                    return std::unexpected(make_error(ErrorCode::ParseFailed, "Model material index out of range"));
                }

                models.push_back(std::make_shared<Model>(meshes[meshIndex], materials[materialIndex]));
            }
        }
        // ------------------------------------------------------------
        // Objects
        // ------------------------------------------------------------

        std::vector<std::pair<std::shared_ptr<Object>, int>> pendingObjects;
        struct PendingParentRef {
            std::shared_ptr<Object> child;
            bool hasName = false;
            std::string parentName;
            int parentId = -1;
        };
        std::vector<PendingParentRef> pendingParents;

        if (scene.contains("objects")) {
            for (const auto& objectData : scene["objects"]) {

                const int modelIndex = objectData.value("model", -1);

                if (modelIndex < 0 || modelIndex >= static_cast<int>(models.size())) {
                    return std::unexpected(make_error(ErrorCode::ParseFailed, "Object model index out of range"));
                }

                auto object = std::make_shared<Object>();

                object->model = models[modelIndex];

                if (objectData.contains("name") && objectData["name"].is_string()) {
                    object->setName(objectData["name"].get<std::string>());
                }

                if (objectData.contains("position")) {
                    object->position = readVec3(objectData, "position");
                }

                if (objectData.contains("pivot")) {
                    object->pivot = readVec3(objectData, "pivot");
                }

                if (objectData.contains("scale")) {
                    object->scale = readVec3(objectData, "scale");
                }

                if (objectData.contains("rotation")) {
                    object->rotation = readQuat(objectData, "rotation");
                }

                if (objectData.contains("groups") && objectData["groups"].is_array()) {
                    for (const auto& g : objectData["groups"]) {
                        if (g.is_string()) {
                            object->addGroup(g.get<std::string>());
                        }
                    }
                }

                if (objectData.contains("group") && objectData["group"].is_string()) {
                    const auto legacyGroup = objectData["group"].get<std::string>();
                    if (!legacyGroup.empty()) {
                        object->removeGroup(legacyGroup);
                        object->groups.insert(object->groups.begin(), legacyGroup);
                    }
                }

                int id = -1;
                if (objectData.contains("id")) {
                    id = objectData["id"].get<int>();
                }

                if (senoVersion >= 11 && objectData.contains("parent") && !objectData["parent"].is_null()) {
                    PendingParentRef ref;
                    ref.child = object;
                    if (objectData["parent"].is_string()) {
                        ref.hasName = true;
                        ref.parentName = objectData["parent"].get<std::string>();
                    } else if (objectData["parent"].is_number_integer()) {
                        ref.parentId = objectData["parent"].get<int>();
                    }
                    pendingParents.push_back(std::move(ref));
                }

                pendingObjects.emplace_back(object, id);
            }
        }

        // ------------------------------------------------------------
        // Lights
        // ------------------------------------------------------------

        std::vector<std::shared_ptr<Light>> pendingLights;

        if (scene.contains("lights")) {
            for (const auto& lightData : scene["lights"]) {

                const std::string type = lightData.value("type", "");

                if (type == "PbrPointLight") {
                    glm::vec3 position(0.0f);
                    glm::vec3 color(1.0f);
                    float intensity = 1.0f;

                    if (lightData.contains("position")) {
                        position = readVec3(lightData, "position");
                    }

                    if (lightData.contains("color")) {
                        color = readVec3(lightData, "color");
                    }

                    intensity = lightData.value("intensity", 1.0f);

                    auto light = std::make_shared<PbrPointLight>(position, color, intensity);
                    light->castsShadow = lightData.value("castsShadow", true);
                    if (senoVersion >= 11 && lightData.contains("radius")) {
                        light->radius = lightData.value("radius", 0.0f);
                    }

                    pendingLights.push_back(light);
                }

                else if (type == "DirLight") {
                    auto light = std::make_shared<DirLight>();

                    if (senoVersion >= 11 && lightData.contains("position")) {
                        light->position = readVec3(lightData, "position");
                    }

                    if (lightData.contains("color")) {
                        light->color = readVec3(lightData, "color");
                    }

                    light->intensity = lightData.value("intensity", 1.0f);

                    if (lightData.contains("ambient")) {
                        light->ambient = readVec3(lightData, "ambient");
                    }

                    if (lightData.contains("diffuse")) {
                        light->diffuse = readVec3(lightData, "diffuse");
                    }

                    if (lightData.contains("specular")) {
                        light->specular = readVec3(lightData, "specular");
                    }

                    if (lightData.contains("rotation")) {
                        light->rotation = readQuat(lightData, "rotation");
                    } else if (senoVersion >= 11 && lightData.contains("direction")) {
                        const glm::vec3 dir = readVec3(lightData, "direction");
                        if (glm::length(dir) > 0.0f) {
                            light->rotation = lookRotation(dir);
                        }
                    }

                    pendingLights.push_back(light);
                }
            }
        }

        // ------------------------------------------------------------
        // Camera
        // ------------------------------------------------------------

        std::shared_ptr<Camera> pendingCamera;

        if (scene.contains("camera")) {
            const auto& cameraData = scene["camera"];

            const std::string type = cameraData.value("type", "PerspectiveCamera");

            glm::vec3 position(0.0f, 0.0f, 5.0f);

            if (cameraData.contains("position")) {
                position = readVec3(cameraData, "position");
            }

            const EngineConfig& config = getEngineConfig();
            const float nearPlane = cameraData.value("near", config.camera_near_plane);
            const float farPlane = cameraData.value("far", config.camera_far_plane);

            if (type == "OrthographicCamera") {
                const float size = cameraData.value("size", 10.0f);

                auto orthoCam = std::make_shared<OrthographicCamera>(position, nearPlane, farPlane, size);

                if (cameraData.contains("rotation")) {
                    orthoCam->rotation = readQuat(cameraData, "rotation");
                } else if (senoVersion >= 11 && cameraData.contains("lookAt")) {
                    orthoCam->lookAtTarget(readVec3(cameraData, "lookAt"));
                }

                pendingCamera = orthoCam;
            } else if (type == "PerspectiveCamera" || type == "Camera") {
                const float fov = cameraData.value("fov", 45.0f);

                auto perspCam = std::make_shared<PerspectiveCamera>(position, fov, nearPlane, farPlane);

                if (cameraData.contains("rotation")) {
                    perspCam->rotation = readQuat(cameraData, "rotation");
                } else if (senoVersion >= 11 && cameraData.contains("lookAt")) {
                    perspCam->lookAtTarget(readVec3(cameraData, "lookAt"));
                }

                pendingCamera = perspCam;
            } else if (type == "MovingCamera") {
                const float fov = cameraData.value("fov", 45.0f);

                auto movingCam = std::make_shared<MovingCamera>(position, fov, nearPlane, farPlane);

                if (cameraData.contains("rotation")) {
                    movingCam->rotation = readQuat(cameraData, "rotation");
                } else if (senoVersion >= 11 && cameraData.contains("lookAt")) {
                    movingCam->lookAtTarget(readVec3(cameraData, "lookAt"));
                }

                pendingCamera = movingCam;
            } else {
                // This used to fall through with a null camera and crash on the next frame.
                return std::unexpected(make_error(ErrorCode::ParseFailed, "Unknown camera type: " + type));
            }
        }

        // ------------------------------------------------------------
        // Reflection Probe & Particles (v11+)
        // ------------------------------------------------------------

        bool hasReflectionProbe = false;
        glm::vec3 probePos(0.0f);
        glm::vec3 probeBoundsMin(-1.0f);
        glm::vec3 probeBoundsMax(1.0f);
        int probeResolution = 128;

        if (senoVersion >= 11 && scene.contains("reflectionProbe")) {
            const auto& rp = scene["reflectionProbe"];
            if (!rp.is_object()) {
                return std::unexpected(make_error(ErrorCode::ParseFailed, "'reflectionProbe' must be an object"));
            }
            probePos = readVec3(rp, "position");
            probeBoundsMin = readVec3(rp, "boundsMin");
            probeBoundsMax = readVec3(rp, "boundsMax");
            probeResolution = rp.value("resolution", 128);
            hasReflectionProbe = true;
        }

        std::vector<std::shared_ptr<ParticleSystem>> pendingParticles;
        std::vector<std::shared_ptr<GpuParticleSystem>> pendingGpuParticles;

        if (senoVersion >= 11 && scene.contains("particles")) {
            const auto& particleArray = scene["particles"];
            if (!particleArray.is_array()) {
                return std::unexpected(make_error(ErrorCode::ParseFailed, "'particles' must be an array"));
            }
            for (const auto& pData : particleArray) {
                if (!pData.is_object()) {
                    return std::unexpected(make_error(ErrorCode::ParseFailed, "Particle entry must be an object"));
                }
                const std::string pType = toLowerCopy(pData.value("type", "cpu"));
                if (pType == "gpu") {
                    GpuParticleSystemSettings settings;
                    applyParticleSettings(pData, settings);
                    if (pData.contains("blendMode")) {
                        settings.blendMode = parseParticleBlendMode(pData.at("blendMode"));
                    }
                    auto sys = std::make_shared<GpuParticleSystem>(settings);
                    if (pData.contains("origin")) {
                        sys->setOrigin(readVec3(pData, "origin"));
                    }
                    if (pData.contains("seed")) {
                        sys->seed(pData.at("seed").get<std::uint32_t>());
                    }
                    pendingGpuParticles.push_back(std::move(sys));
                } else if (pType == "cpu") {
                    ParticleSystemSettings settings;
                    applyParticleSettings(pData, settings);
                    auto sys = std::make_shared<ParticleSystem>(settings);
                    if (pData.contains("origin")) {
                        sys->setOrigin(readVec3(pData, "origin"));
                    }
                    if (pData.contains("seed")) {
                        sys->seed(pData.at("seed").get<std::uint32_t>());
                    }
                    pendingParticles.push_back(std::move(sys));
                } else {
                    return std::unexpected(make_error(ErrorCode::ParseFailed, "Unknown particle system type: " + pType));
                }
            }
        }

        // Validate v11 settings / postProcess blocks before committing.
        const bool hasSettings = senoVersion >= 11 && scene.contains("settings");
        if (hasSettings && !scene["settings"].is_object()) {
            return std::unexpected(make_error(ErrorCode::ParseFailed, "'settings' must be an object"));
        }
        const bool hasPostProcess = senoVersion >= 11 && scene.contains("postProcess");
        if (hasPostProcess && !scene["postProcess"].is_object()) {
            return std::unexpected(make_error(ErrorCode::ParseFailed, "'postProcess' must be an object"));
        }

        // Reject invalid or duplicate explicit object IDs before clearing the current scene,
        // and pre-allocate auto IDs so they can never collide with explicit IDs during commit.
        std::unordered_set<unsigned int> seenObjectIds;
        for (const auto& [object, id] : pendingObjects) {
            if (!object) {
                return std::unexpected(make_error(ErrorCode::InvalidArgument, "Seno contains a null object"));
            }
            if (id < -1) {
                return std::unexpected(make_error(ErrorCode::InvalidArgument, "Object ID must be -1 or non-negative"));
            }
            if (id != -1 && !seenObjectIds.insert(static_cast<unsigned int>(id)).second) {
                return std::unexpected(make_error(ErrorCode::AlreadyExists, "Duplicate object ID in Seno scene: " + std::to_string(id)));
            }
        }

        unsigned int nextAutoId = 1;
        for (auto& [object, id] : pendingObjects) {
            if (id == -1) {
                while (nextAutoId == 0 || seenObjectIds.find(nextAutoId) != seenObjectIds.end()) {
                    ++nextAutoId;
                }
                id = static_cast<int>(nextAutoId);
                seenObjectIds.insert(nextAutoId);
                ++nextAutoId;
            }
        }

        // ------------------------------------------------------------
        // Commit
        // ------------------------------------------------------------

        std::shared_ptr<Texture> newCubeMap;
        std::shared_ptr<Texture> newIrradianceMap;
        std::shared_ptr<Texture> newPrefilterMap;
        if (hasHDRSky) {
            const auto hdrTexture = Texture::fromHDRFile(skyPath);
            newCubeMap = createCubeMapFromHDRTexture(hdrTexture, 512);
            if (!newCubeMap || !newCubeMap->isValid()) {
                return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "Failed to create environment cubemap from HDR: " + skyPath));
            }
            newIrradianceMap = wrapBakedCubeMap(bakeCubemapToIrradianceMap(newCubeMap->getNativeHandle(), 32), 32, false);
            newPrefilterMap = wrapBakedCubeMap(bakeCubemapToPrefilterMap(newCubeMap->getNativeHandle(), 128), 128, true);
            if (!newIrradianceMap || !newPrefilterMap) {
                return std::unexpected(make_error(ErrorCode::OpenGLError, "Failed to bake IBL maps from HDR: " + skyPath));
            }
        }

        std::shared_ptr<Texture> newProbeCubeMap;
        if (hasProbeHDR) {
            const auto probeHdr = Texture::fromHDRFile(probeSkyPath);
            newProbeCubeMap = createCubeMapFromHDRTexture(probeHdr, 512);
            if (!newProbeCubeMap || !newProbeCubeMap->isValid()) {
                return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "Failed to create probe cubemap from HDR: " + probeSkyPath));
            }
        } else if (hasProbeSolidColor) {
            newProbeCubeMap = Texture::solidCubeMap(probeSolidColor);
            if (!newProbeCubeMap || !newProbeCubeMap->isValid()) {
                return std::unexpected(make_error(ErrorCode::OpenGLError, "Failed to create solid color probe cubemap"));
            }
        }

        clear();

        if (hasHDRSky) {
            cubeMap = std::move(newCubeMap);
            irradianceMap = std::move(newIrradianceMap);
            prefilterMap = std::move(newPrefilterMap);
        }
        if (newProbeCubeMap) {
            probeCubeMap = std::move(newProbeCubeMap);
        }
        if (hasReflectionProbe) {
            auto probeRes = setReflectionProbe(probePos, probeBoundsMin, probeBoundsMax, probeResolution);
            if (!probeRes) {
                return std::unexpected(probeRes.error());
            }
        }

        // Pass 1: register all objects and index them by ID and name for order-independent parent resolution.
        std::unordered_map<int, std::shared_ptr<Object>> objectsById;
        std::unordered_map<std::string, std::shared_ptr<Object>> objectsByName;
        for (auto& [object, id] : pendingObjects) {
            objectsById[id] = object;
            if (!object->getName().empty()) {
                objectsByName[object->getName()] = object;
            }
            auto reg = objectManager.registerObject(object, id);
            if (!reg) {
                return std::unexpected(reg.error());
            }
        }

        // Pass 2: resolve parent references regardless of declaration order.
        for (const auto& ref : pendingParents) {
            std::shared_ptr<Object> parentObj;
            if (ref.hasName) {
                if (auto it = objectsByName.find(ref.parentName); it != objectsByName.end()) {
                    parentObj = it->second;
                } else {
                    std::cerr << "[Warning] Seno object '" << ref.child->getName() << "' references unknown parent name '" << ref.parentName << "'\n";
                    continue;
                }
            } else {
                if (auto it = objectsById.find(ref.parentId); it != objectsById.end()) {
                    parentObj = it->second;
                } else {
                    std::cerr << "[Warning] Seno object '" << ref.child->getName() << "' references unknown parent ID " << ref.parentId << '\n';
                    continue;
                }
            }
            ref.child->setParent(parentObj);
        }

        for (auto& light : pendingLights) {
            auto reg = lightManager.registerLight(std::move(light));
            if (!reg) {
                return std::unexpected(reg.error());
            }
        }

        for (auto& sys : pendingParticles) {
            addParticleSystem(std::move(sys));
        }
        for (auto& sys : pendingGpuParticles) {
            addGpuParticleSystem(std::move(sys));
        }

        if (pendingCamera) {
            setCamera(std::move(pendingCamera));
        }

        if (hasSettings) {
            applyRuntimeSettings(scene["settings"]);
        }
        if (hasPostProcess) {
            applyPostProcessSettings(scene["postProcess"]);
        }

        return {};
    } catch (const std::exception& e) {
        return std::unexpected(make_error(ErrorCode::ParseFailed, std::string("Failed to parse Seno scene: ") + e.what()));
    }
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
} // namespace knot
