#include <fstream>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <nlohmann/json.hpp>

#include <knot/scene.h>
#include <glad/gl.h>
#include <GLFW/glfw3.h>

#include <knot/mesh.h>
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

unsigned int
createCubeMapFromHDR(const std::string& path) { // 나중에 path 대신 텍스쳐 클래스나 텍스쳐 아이디 입력받도록 하고 path에서 부터 불러오는건 별도 함수로
                                                // 분리하거나 애초에 이걸 사용하는 클래스 또한 텍스쳐 아이디나 객체를 입력받도록
    const unsigned int hdrTexture = loadHDRTexture(path);
    if (hdrTexture == 0) {
        return 0;
    }

    const unsigned int cubemap = bakeHDRMapToCubemap(hdrTexture, 512);
    glDeleteTextures(1, &hdrTexture);
    return cubemap;
}
} // namespace

Scene::Scene() = default;

Scene::~Scene() {
    shutdown();
}

void Scene::clear() {
    objectManager.clear();
    lightManager.clear();
    releaseReflectionProbeMaps();
    reflectionProbe.reset();

    if (probeCubeMap != 0) {
        if (probeCubeMap != cubeMap && glfwGetCurrentContext() != nullptr)
            glDeleteTextures(1, &probeCubeMap);

        probeCubeMap = 0;
    }

    if (cubeMap != 0) {
        if (glfwGetCurrentContext() != nullptr)
            glDeleteTextures(1, &cubeMap);

        cubeMap = 0;
    }

    if (irradianceMap != 0) {
        if (glfwGetCurrentContext() != nullptr)
            glDeleteTextures(1, &irradianceMap);

        irradianceMap = 0;
    }

    if (prefilterMap != 0) {
        if (glfwGetCurrentContext() != nullptr)
            glDeleteTextures(1, &prefilterMap);

        prefilterMap = 0;
    }

    updateCallback = nullptr;

    clearParticleSystems();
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

bool Scene::setReflectionProbe(const glm::vec3& position, const glm::vec3& boundsMin, const glm::vec3& boundsMax, int resolution) {
    const bool validBounds = boundsMin.x < boundsMax.x && boundsMin.y < boundsMax.y && boundsMin.z < boundsMax.z;
    const bool validResolution = resolution >= 16 && resolution <= 2048 && (resolution & (resolution - 1)) == 0;
    const bool positionInsideBounds = position.x >= boundsMin.x && position.x <= boundsMax.x && position.y >= boundsMin.y &&
                                      position.y <= boundsMax.y && position.z >= boundsMin.z && position.z <= boundsMax.z;
    if (!validBounds || !validResolution || !positionInsideBounds || !std::isfinite(position.x) || !std::isfinite(position.y) ||
        !std::isfinite(position.z) || !std::isfinite(boundsMin.x) || !std::isfinite(boundsMin.y) || !std::isfinite(boundsMin.z) ||
        !std::isfinite(boundsMax.x) || !std::isfinite(boundsMax.y) || !std::isfinite(boundsMax.z)) {
        return false;
    }

    releaseReflectionProbeMaps();
    reflectionProbe = ReflectionProbe{position, boundsMin, boundsMax, resolution};
    return true;
}

void Scene::shutdown() {
    clear();
}

void Scene::loadHDRMap(const std::string& path) {
    const unsigned int newCubeMap = createCubeMapFromHDR(path);
    if (newCubeMap == 0) {
        std::cerr << "[Error] Failed to create environment cubemap from HDR: " << path << '\n';
        return;
    }

    const unsigned int newIrradianceMap = bakeCubemapToIrradianceMap(newCubeMap, 32);
    const unsigned int newPrefilterMap = bakeCubemapToPrefilterMap(newCubeMap, 128);

    if (cubeMap != 0)
        glDeleteTextures(1, &cubeMap);
    if (irradianceMap != 0)
        glDeleteTextures(1, &irradianceMap);
    if (prefilterMap != 0)
        glDeleteTextures(1, &prefilterMap);

    cubeMap = newCubeMap;
    irradianceMap = newIrradianceMap;
    prefilterMap = newPrefilterMap;
}

bool Scene::loadProbeHDRMap(const std::string& path) {
    const unsigned int newProbeCubeMap = createCubeMapFromHDR(path);
    if (newProbeCubeMap == 0) {
        std::cerr << "[Error] Failed to create probe cubemap from HDR: " << path << '\n';
        return false;
    }

    if (probeCubeMap != 0 && probeCubeMap != cubeMap)
        glDeleteTextures(1, &probeCubeMap);

    probeCubeMap = newProbeCubeMap;
    return true;
}

bool Scene::setProbeSolidColor(glm::vec3 color) {
    const unsigned int newProbeCubeMap = createSolidColorCubeMap(color);
    if (newProbeCubeMap == 0) {
        return false;
    }

    if (probeCubeMap != 0 && probeCubeMap != cubeMap)
        glDeleteTextures(1, &probeCubeMap);

    probeCubeMap = newProbeCubeMap;
    return true;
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

bool Scene::loadSeno(const std::string& path) {
    std::ifstream file(path);

    if (!file.is_open()) {
        std::cerr << "[Error] Failed to open Seno scene: " << path << std::endl;
        return false;
    }

    try {
        const auto sceneDirectory = std::filesystem::absolute(path).parent_path();
        const auto resolveAssetPath = [&sceneDirectory](const std::string& assetPath) {
            return resolveSceneAssetPath(assetPath, sceneDirectory, getSourceRoot());
        };
        nlohmann::json scene;
        file >> scene;

        // Reject incompatible documents before discarding the current scene or loading assets.
        if (!scene.is_object() || !scene.contains("version") || !scene["version"].is_number_integer() || scene["version"] != 10) {
            std::cerr << "[Error] Seno requires integer version 10" << std::endl;
            return false;
        }
        if (scene.contains("objects")) {
            if (!scene["objects"].is_array())
                return false;
            for (const auto& object : scene["objects"]) {
                if (!object.is_object() || (object.contains("name") && !object["name"].is_string()))
                    return false;
                if (!object.contains("pivot"))
                    continue;
                const auto& pivot = object["pivot"];
                if (!pivot.is_array() || pivot.size() != 3) {
                    std::cerr << "[Error] Object pivot must contain three finite numbers" << std::endl;
                    return false;
                }
                for (const auto& component : pivot) {
                    if (!component.is_number() || !std::isfinite(component.get<float>())) {
                        std::cerr << "[Error] Object pivot must contain three finite numbers" << std::endl;
                        return false;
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

        if (scene.contains("sky")) {
            const auto& sky = scene["sky"];

            const std::string type = sky.value("type", "");

            if (type == "HDR") {
                hasHDRSky = true;
                skyPath = resolveAssetPath(sky.value("path", ""));
            }
        }

        // ------------------------------------------------------------
        // Meshes
        // ------------------------------------------------------------

        std::vector<std::shared_ptr<Mesh>> meshes;

        if (scene.contains("meshes")) {
            const auto& meshArray = scene["meshes"];

            if (!meshArray.is_array()) {
                std::cerr << "[Error] 'meshes' must be an array" << std::endl;
                return false;
            }

            for (const auto& meshData : meshArray) {
                std::shared_ptr<Mesh> mesh;

                // External mesh
                if (meshData.is_string()) {
                    std::string meshPath = meshData.get<std::string>();
                    meshPath = resolveAssetPath(meshPath);

                    if (isGLTFPath(meshPath)) {
                        std::cerr << "[Error] glTF includes materials; use models[{\"obj\": \"path.gltf\"}] instead of meshes" << std::endl;
                        return false;
                    }

                    mesh = loadModelOBJ(meshPath);

                    if (!mesh) {
                        std::cerr << "[Error] Failed to load mesh: " << meshPath << std::endl;
                        return false;
                    }
                }

                // Embedded mesh
                else if (meshData.is_object()) {
                    const std::string type = meshData.value("type", "embedded");

                    if (type != "embedded") {
                        std::cerr << "[Error] Unknown embedded mesh type: " << type << std::endl;
                        return false;
                    }

                    if (!meshData.contains("vertices") || !meshData.contains("indices")) {
                        std::cerr << "[Error] Embedded mesh is missing "
                                     "'vertices' or 'indices'"
                                  << std::endl;
                        return false;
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
                            throw std::runtime_error("Embedded mesh indices must be non-negative 32-bit integers");
                        }
                        mesh->indices.push_back(index.get<unsigned int>());
                    }

                    if (mesh->vertices.empty() || mesh->indices.empty()) {
                        std::cerr << "[Error] Embedded mesh is empty" << std::endl;
                        return false;
                    }

                    if (!isValidTriangleList(mesh->indices, mesh->vertices.size())) {
                        std::cerr << "[Error] Embedded mesh indices must form whole triangles and stay below the vertex count" << std::endl;
                        return false;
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
                    std::cerr << "[Error] Invalid mesh entry" << std::endl;
                    return false;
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
                        std::cerr << "[Error] Failed to find shader: " << shaderName << std::endl;
                        return false;
                    }

                    glm::vec3 albedo(1.0f);

                    if (materialData.contains("albedo")) {
                        const auto& c = materialData["albedo"];

                        if (!c.is_array() || c.size() != 3) {
                            std::cerr << "[Error] Invalid albedo value" << std::endl;
                            return false;
                        }

                        albedo = glm::vec3(c[0].get<float>(), c[1].get<float>(), c[2].get<float>());
                    }

                    const float metallic = materialData.value("metallic", 0.0f);

                    const float roughness = materialData.value("roughness", 0.5f);

                    const float ao = materialData.value("ao", 1.0f);

                    materials.push_back(std::make_shared<PbrMaterial>(shader, albedo, metallic, roughness, ao));
                } else {
                    std::cerr << "[Error] Unknown shader: " << shaderName << std::endl;
                    return false;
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
                        std::cerr << "[Error] Model asset path is empty" << std::endl;
                        return false;
                    }

                    objPath = resolveAssetPath(objPath);

                    const bool isGLTF = isGLTFPath(objPath);
                    if (isGLTF && (modelData.contains("mesh") || modelData.contains("material") || modelData.contains("submeshes"))) {
                        std::cerr << "[Error] glTF models use only 'obj'; mesh, material and submeshes overrides are not supported" << std::endl;
                        return false;
                    }

                    auto shader = ShaderManager::get().getShader("pbrShader");

                    if (!shader) {
                        std::cerr << "[Error] Failed to find shader: "
                                  << "pbrShader" << std::endl;
                        return false;
                    }

                    auto loadedModel = isGLTF ? loadModelGLTF(objPath, shader) : loadModelOBJWithMTL(objPath, shader);

                    if (!loadedModel) {
                        std::cerr << "[Error] Failed to load model: " << objPath << std::endl;
                        return false;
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
                            std::cerr << "[Error] Submesh mesh index " << meshIndex << " is out of range" << std::endl;
                            return false;
                        }

                        if (materialIndex < 0 || materialIndex >= static_cast<int>(materials.size())) {
                            std::cerr << "[Error] Submesh material index " << materialIndex << " is out of range" << std::endl;
                            return false;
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
                    std::cerr << "[Error] Model mesh index " << meshIndex << " is out of range" << std::endl;
                    return false;
                }

                if (materialIndex < 0 || materialIndex >= static_cast<int>(materials.size())) {
                    std::cerr << "[Error] Model material index " << materialIndex << " is out of range" << std::endl;
                    return false;
                }

                models.push_back(std::make_shared<Model>(meshes[meshIndex], materials[materialIndex]));
            }
        }
        // ------------------------------------------------------------
        // Objects
        // ------------------------------------------------------------

        std::vector<std::pair<std::shared_ptr<Object>, int>> pendingObjects;

        if (scene.contains("objects")) {
            for (const auto& objectData : scene["objects"]) {

                const int modelIndex = objectData.value("model", -1);

                if (modelIndex < 0 || modelIndex >= static_cast<int>(models.size())) {
                    std::cerr << "[Error] Object model index " << modelIndex << " is out of range" << std::endl;
                    return false;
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

                    pendingLights.push_back(light);
                }

                else if (type == "DirLight") {
                    auto light = std::make_shared<DirLight>();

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
                }

                pendingCamera = orthoCam;
            } else if (type == "PerspectiveCamera" || type == "Camera") {
                const float fov = cameraData.value("fov", 45.0f);

                auto perspCam = std::make_shared<PerspectiveCamera>(position, fov, nearPlane, farPlane);

                if (cameraData.contains("rotation")) {
                    perspCam->rotation = readQuat(cameraData, "rotation");
                }

                pendingCamera = perspCam;
            } else if (type == "MovingCamera") {
                const float fov = cameraData.value("fov", 45.0f);

                auto movingCam = std::make_shared<MovingCamera>(position, fov, nearPlane, farPlane);

                if (cameraData.contains("rotation")) {
                    movingCam->rotation = readQuat(cameraData, "rotation");
                }

                pendingCamera = movingCam;
            } else {
                // This used to fall through with a null camera and crash on the next frame.
                std::cerr << "[Error] Unknown camera type: " << type << std::endl;
                return false;
            }
        }

        // ------------------------------------------------------------
        // Commit
        // ------------------------------------------------------------

        clear();

        if (hasHDRSky) {
            loadHDRMap(skyPath);
        }

        for (auto& [object, id] : pendingObjects) {
            objectManager.registerObject(std::move(object), id);
        }

        for (auto& light : pendingLights) {
            lightManager.registerLight(std::move(light));
        }

        if (pendingCamera) {
            setCamera(std::move(pendingCamera));
        }

        return true;
    } catch (const std::exception& e) {
        std::cerr << "[Error] Failed to parse Seno scene: " << e.what() << std::endl;
        return false;
    }
}

bool Scene::loadGLTF(const std::string& path) {
    auto shader = ShaderManager::get().getShader("pbrShader");
    if (!shader) {
        std::cerr << "[Error] GLTF: pbrShader not found in ShaderManager\n";
        return false;
    }

    GLTFParseResult result = loadSceneGLTF(path, shader);
    if (result.objects.empty() && result.lights.empty()) {
        std::cerr << "[Error] GLTF: No objects or lights loaded from: " << path << "\n";
        return false;
    }

    for (auto& obj : result.objects) {
        objectManager.registerObject(obj);
    }

    for (auto& light : result.lights) {
        lightManager.registerLight(light);
    }

    return true;
}
} // namespace knot
