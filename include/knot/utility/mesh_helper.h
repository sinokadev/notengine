#pragma once

#include <glad/gl.h>
#include <knot/resources.h>
#include <knot/mesh.h>

namespace knot {
class Mesh;
class Shader;
class Model;
class Object;
class Light;
class LoadingTask;

struct GLTFParseResult {
    std::vector<std::shared_ptr<Object>> objects;
    std::vector<std::shared_ptr<Light>> lights;
};

/** @brief Result of loading an FBX scene.
 *  @warning Experimental temporary feature. API and behavior may change or be removed. */
struct FBXParseResult {
    std::vector<std::shared_ptr<Object>> objects;
    std::vector<std::shared_ptr<Light>> lights;
};

/** @brief Calculates orthogonalized vertex tangents for indexed triangles.
 *  @pre @p indices is a multiple of three and all indices are valid. */
void calculateMeshTangents(std::vector<Vertex>& vertices, const std::vector<unsigned int>& indices);

/** @brief Checks the calculateMeshTangents() precondition: whole triangles, every index below @p vertexCount.
 *  Loaders should reject data that fails this before computing tangents or uploading it to the GPU. */
bool isValidTriangleList(const std::vector<unsigned int>& indices, std::size_t vertexCount);

/** @brief Creates a centered unit cube mesh. */
std::shared_ptr<Mesh> createCube();

/** @brief Creates a UV sphere with radius 0.5.
 *  @param sectors Number of longitudinal segments.
 *  @param stacks Number of latitudinal segments. */
std::shared_ptr<Mesh> createSphere(int sectors, int stacks);

/** @brief Creates an XY-plane quad centered at the origin. */
std::shared_ptr<Mesh> createPlane(float width, float height);

/** @brief Creates a centered regular polygon in the XY plane.
 *  @return nullptr if @p sectors is less than three. */
std::shared_ptr<Mesh> createRegularPolygon(int sectors, float radius);

/** @brief Triangulates an ordered polygon boundary as a fan.
 *  @return nullptr if fewer than three positions are supplied. */
std::shared_ptr<Mesh> createMeshFromVertices(const std::vector<glm::vec3>& positions);

/** @brief Loads geometry from an OBJ file and uploads it to the GPU.
 *  @return The loaded mesh, or nullptr if the file cannot be parsed. */
std::shared_ptr<Mesh> loadModelOBJ(const std::string& filePath);

/** @brief Loads an OBJ file with its referenced MTL materials as a single model with sub-meshes.
 *
 *  The OBJ geometry is split into sub-meshes per material group. Each group
 *  gets a PbrMaterial built from the matching MTL entry: map_Kd/Kd become the
 *  albedo map and fallback color, map_Pr/Pr or Ns the roughness, map_Pm/Pm the
 *  metallic factor, and norm/bump/map_bump the normal map. Texture paths are
 *  resolved relative to the OBJ file.
 *  @param filePath Path to the OBJ file.
 *  @param pbrShader Shader assigned to every created material.
 *  @return A Model containing one sub-mesh per material group, or nullptr on failure. */
std::shared_ptr<Model> loadModelOBJWithMTL(const std::string& filePath, std::shared_ptr<Shader> pbrShader);

/** @brief Loads all meshes from a glTF (.gltf / .glb) file and merges them into a single Model.
 *
 *  Each glTF primitive becomes a sub-mesh with a default PbrMaterial.
 *  glTF animations are not imported or played back.
 *  Only triangle primitives are processed; other topology is skipped.
 *  If the glTF file has no NORMAL attribute the normals default to (0,1,0).
 *  Tangents are calculated when the TANGENT attribute is absent.
 *  @param filePath Absolute or relative path to the .gltf or .glb file.
 *  @param pbrShader PBR shader assigned to every created material.
 *  @return A Model containing one sub-mesh per primitive, or nullptr on failure. */
std::shared_ptr<Model> loadModelGLTF(const std::string& filePath, std::shared_ptr<Shader> pbrShader);

/** @brief Loads a glTF file as a vector of Objects, one per glTF node that has a mesh.
 *
 *  Node transforms (translation, rotation, scale) are applied to each Object.
 *  glTF animations are not imported or played back.
 *  PBR material parameters (baseColorFactor, metallicFactor, roughnessFactor) and
 *  textures (baseColorTexture, metallicRoughnessTexture, normalTexture, occlusionTexture)
 *  are read from each glTF primitive's material.
 *  Only triangle primitives are processed; other topology is skipped.
 *  @param filePath Absolute or relative path to the .gltf or .glb file.
 *  @param pbrShader PBR shader assigned to every created material.
 *  @return A list of Objects preserving the scene node hierarchy, or empty on failure. */
GLTFParseResult loadSceneGLTF(const std::string& filePath, std::shared_ptr<Shader> pbrShader);

/** @brief 2-phase asynchronous glTF scene loader (CPU parse/decode on worker thread, GPU upload queued to LoadingTask). */
GLTFParseResult loadSceneGLTFAsync(const std::string& filePath, std::shared_ptr<Shader> pbrShader, LoadingTask& task);

/** @brief Loads an FBX (.fbx) file as Objects and Lights using ufbx.
 *  @warning Experimental temporary feature. API and behavior may change or be removed.
 *  @param filePath Absolute or relative path to the .fbx file.
 *  @param pbrShader PBR shader assigned to every created material.
 *  @return Loaded Objects and Lights, or empty on failure. */
FBXParseResult loadSceneFBX(const std::string& filePath, std::shared_ptr<Shader> pbrShader);

/** @brief 2-phase asynchronous FBX scene loader (CPU parse/decode on worker thread, GPU upload queued to LoadingTask).
 *  @warning Experimental temporary feature. API and behavior may change or be removed. */
FBXParseResult loadSceneFBXAsync(const std::string& filePath, std::shared_ptr<Shader> pbrShader, LoadingTask& task);
} // namespace knot
