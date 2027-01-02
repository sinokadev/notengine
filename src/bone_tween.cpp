#include <knot/utility/bone_tween.h>
#include <knot/texture.h>

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/type_ptr.hpp>
#include <cgltf/cgltf.h>
#include <ufbx.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_map>

#include "scene_asset_path.h"

namespace knot {
namespace {

cgltf_result readContainedBoneGLTFFile(const cgltf_memory_options*, const cgltf_file_options*, const char* path, cgltf_size* size, void** data) {
    if (!path || !size || !data)
        return cgltf_result_invalid_options;

    std::string decoded(path);
    cgltf_decode_uri(decoded.data());
    decoded.resize(std::strlen(decoded.c_str()));

    std::error_code ec;
    const std::filesystem::path rootC = std::filesystem::weakly_canonical(getSourceRoot(), ec);
    if (ec || rootC.empty())
        return cgltf_result_file_not_found;

    const std::filesystem::path full = std::filesystem::weakly_canonical(std::filesystem::path(decoded), ec);
    if (ec || full.empty())
        return cgltf_result_file_not_found;

    const std::filesystem::path rel = full.lexically_relative(rootC);
    if (rel.empty() || *rel.begin() == ".." || !std::filesystem::is_regular_file(full, ec) || ec)
        return cgltf_result_file_not_found;

    std::ifstream file(full, std::ios::binary | std::ios::ate);
    if (!file)
        return cgltf_result_file_not_found;

    const std::streamsize fileSize = file.tellg();
    if (fileSize < 0)
        return cgltf_result_io_error;

    file.seekg(0, std::ios::beg);
    void* buffer = std::malloc(fileSize > 0 ? static_cast<std::size_t>(fileSize) : 1u);
    if (!buffer)
        return cgltf_result_out_of_memory;

    if (fileSize > 0 && !file.read(static_cast<char*>(buffer), fileSize)) {
        std::free(buffer);
        return cgltf_result_io_error;
    }

    *size = static_cast<cgltf_size>(fileSize);
    *data = buffer;
    return cgltf_result_success;
}

void releaseContainedBoneGLTFFile(const cgltf_memory_options*, const cgltf_file_options*, void* data, cgltf_size) {
    std::free(data);
}

glm::mat4 toLocalMatrix(const Transform& t) {
    return glm::translate(glm::mat4(1.0f), t.position) * glm::mat4_cast(t.rotation) * glm::scale(glm::mat4(1.0f), t.scale);
}

Transform extractNodeRestTransform(const cgltf_node& node) {
    Transform t{};
    if (node.has_translation) {
        t.position = glm::vec3(node.translation[0], node.translation[1], node.translation[2]);
    }
    if (node.has_rotation) {
        t.rotation = glm::quat(node.rotation[3], node.rotation[0], node.rotation[1], node.rotation[2]);
    }
    if (node.has_scale) {
        t.scale = glm::vec3(node.scale[0], node.scale[1], node.scale[2]);
    }
    return t;
}

} // namespace

Skeleton::~Skeleton() {
    shutdown();
}

Skeleton::Skeleton(Skeleton&& other) noexcept
    : bones(std::move(other.bones)), skinVertices(std::move(other.skinVertices)), skinSSBO(other.skinSSBO), boneSSBO(other.boneSSBO),
      skinCapacityBytes(other.skinCapacityBytes), boneCapacityBytes(other.boneCapacityBytes) {
    other.skinSSBO = 0;
    other.boneSSBO = 0;
    other.skinCapacityBytes = 0;
    other.boneCapacityBytes = 0;
}

Skeleton& Skeleton::operator=(Skeleton&& other) noexcept {
    if (this != &other) {
        shutdown();
        bones = std::move(other.bones);
        skinVertices = std::move(other.skinVertices);
        skinSSBO = other.skinSSBO;
        boneSSBO = other.boneSSBO;
        skinCapacityBytes = other.skinCapacityBytes;
        boneCapacityBytes = other.boneCapacityBytes;
        other.skinSSBO = 0;
        other.boneSSBO = 0;
        other.skinCapacityBytes = 0;
        other.boneCapacityBytes = 0;
    }
    return *this;
}

int Skeleton::findBone(const std::string& name) const {
    for (std::size_t i = 0; i < bones.size(); ++i) {
        if (bones[i].name == name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void Skeleton::resetToRestPose() {
    for (auto& bone : bones) {
        bone.local = bone.restLocal;
    }
}

std::vector<glm::mat4> Skeleton::computeSkinMatrices() const {
    const std::size_t count = bones.size();
    std::vector<glm::mat4> globals(count, glm::mat4(1.0f));
    std::vector<uint8_t> state(count, 0u); // 0=unvisited, 1=visiting, 2=done

    std::function<glm::mat4(std::size_t)> resolveGlobal = [&](std::size_t idx) -> glm::mat4 {
        if (state[idx] == 2u) {
            return globals[idx];
        }
        if (state[idx] == 1u) {
            return glm::mat4(1.0f); // cycle guard
        }
        state[idx] = 1u;
        const glm::mat4 localMat = toLocalMatrix(bones[idx].local);
        const int parent = bones[idx].parentIndex;
        if (parent >= 0 && static_cast<std::size_t>(parent) < count) {
            globals[idx] = resolveGlobal(static_cast<std::size_t>(parent)) * localMat;
        } else {
            globals[idx] = localMat;
        }
        state[idx] = 2u;
        return globals[idx];
    };

    std::vector<glm::mat4> skin(count, glm::mat4(1.0f));
    for (std::size_t i = 0; i < count; ++i) {
        skin[i] = resolveGlobal(i) * bones[i].inverseBindMatrix;
    }
    return skin;
}

VoidResult Skeleton::uploadToGPU() {
    if (glfwGetCurrentContext() == nullptr) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "No active OpenGL context for Skeleton::uploadToGPU()"));
    }
    if (bones.empty() || skinVertices.empty()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Skeleton bones and skinVertices must not be empty"));
    }

    const std::size_t skinBytes = skinVertices.size() * sizeof(SkinVertex);
    if (skinSSBO == 0) {
        glGenBuffers(1, &skinSSBO);
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, skinSSBO);
    if (skinBytes > skinCapacityBytes) {
        glBufferData(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(skinBytes), skinVertices.data(), GL_STATIC_DRAW);
        skinCapacityBytes = skinBytes;
    } else {
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, static_cast<GLsizeiptr>(skinBytes), skinVertices.data());
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);

    return uploadBoneMatrices();
}

VoidResult Skeleton::uploadBoneMatrices() {
    if (glfwGetCurrentContext() == nullptr) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "No active OpenGL context for Skeleton::uploadBoneMatrices()"));
    }
    if (bones.empty()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Skeleton has no bones"));
    }

    const std::vector<glm::mat4> skin = computeSkinMatrices();
    const std::size_t boneBytes = skin.size() * sizeof(glm::mat4);

    if (boneSSBO == 0) {
        glGenBuffers(1, &boneSSBO);
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, boneSSBO);
    if (boneBytes > boneCapacityBytes) {
        glBufferData(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(boneBytes), skin.data(), GL_DYNAMIC_DRAW);
        boneCapacityBytes = boneBytes;
    } else {
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, static_cast<GLsizeiptr>(boneBytes), skin.data());
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    return {};
}

void Skeleton::shutdown() {
    if (glfwGetCurrentContext() != nullptr) {
        if (skinSSBO != 0) {
            glDeleteBuffers(1, &skinSSBO);
        }
        if (boneSSBO != 0) {
            glDeleteBuffers(1, &boneSSBO);
        }
    }
    skinSSBO = 0;
    boneSSBO = 0;
    skinCapacityBytes = 0;
    boneCapacityBytes = 0;
}

std::shared_ptr<VertexDeformer> Skeleton::createDeformer(const std::string& id, int skinBinding, int boneBinding) {
    auto deformer = std::make_shared<VertexDeformer>();
    deformer->id = id;
    deformer->dynamic = true;
    deformer->glslSource = "struct KnotSkinData {\n"
                           "    uvec4 joints;\n"
                           "    vec4 weights;\n"
                           "};\n"
                           "layout(std430, binding = " +
                           std::to_string(skinBinding) +
                           ") readonly buffer KnotSkinVertexBuffer {\n"
                           "    KnotSkinData knotSkinVertices[];\n"
                           "};\n"
                           "layout(std430, binding = " +
                           std::to_string(boneBinding) +
                           ") readonly buffer KnotBoneMatrixBuffer {\n"
                           "    mat4 knotBoneMatrices[];\n"
                           "};\n"
                           "void knotDeformVertex(inout vec3 pos, inout vec3 normal, inout vec3 tangent, vec2 uv, uint vid) {\n"
                           "    KnotSkinData s = knotSkinVertices[vid];\n"
                           "    float wSum = s.weights.x + s.weights.y + s.weights.z + s.weights.w;\n"
                           "    if (wSum <= 0.0001) return;\n"
                           "    vec4 w = s.weights / wSum;\n"
                           "    mat4 skin =\n"
                           "        w.x * knotBoneMatrices[s.joints.x] +\n"
                           "        w.y * knotBoneMatrices[s.joints.y] +\n"
                           "        w.z * knotBoneMatrices[s.joints.z] +\n"
                           "        w.w * knotBoneMatrices[s.joints.w];\n"
                           "    pos = (skin * vec4(pos, 1.0)).xyz;\n"
                           "    mat3 nMat = mat3(skin);\n"
                           "    normal = normalize(nMat * normal);\n"
                           "    tangent = normalize(nMat * tangent);\n"
                           "}\n";
    deformer->bind = [this, skinBinding, boneBinding](Shader&) {
        if (skinSSBO != 0 && boneSSBO != 0) {
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, static_cast<GLuint>(skinBinding), skinSSBO);
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, static_cast<GLuint>(boneBinding), boneSSBO);
        }
    };
    return deformer;
}

void BoneTween::update(Skeleton& skeleton, float dt) {
    if (finished || boneIndex < 0 || static_cast<std::size_t>(boneIndex) >= skeleton.bones.size()) {
        return;
    }

    if (duration <= 0.0f) {
        skeleton.bones[static_cast<std::size_t>(boneIndex)].local = target;
        finished = true;
        return;
    }

    elapsed += dt;
    float progress = std::clamp(elapsed / duration, 0.0f, 1.0f);
    if (reverse) {
        progress = 1.0f - progress;
    }

    const float t = ease ? ease(progress) : progress;
    skeleton.bones[static_cast<std::size_t>(boneIndex)].local = mixTransform(start, target, t);

    if (elapsed >= duration) {
        if (pingPong) {
            elapsed = std::fmod(elapsed, duration);
            reverse = !reverse;
        } else if (loop) {
            elapsed = std::fmod(elapsed, duration);
        } else {
            finished = true;
        }
    }
}

void SkeletonAnimator::play(int boneIndex, const Transform& start, const Transform& target, float duration, bool loop, bool pingPong,
                            std::function<float(float)> ease) {
    if (boneIndex < 0) {
        return;
    }

    BoneTween tween;
    tween.boneIndex = boneIndex;
    tween.start = start;
    tween.target = target;
    tween.duration = duration;
    tween.elapsed = 0.0f;
    tween.loop = loop;
    tween.pingPong = pingPong;
    tween.reverse = false;
    tween.finished = false;
    if (ease) {
        tween.ease = std::move(ease);
    }

    for (auto& existing : tweens) {
        if (existing.boneIndex == boneIndex) {
            existing = std::move(tween);
            return;
        }
    }
    tweens.push_back(std::move(tween));
}

bool SkeletonAnimator::play(const Skeleton& skeleton, const std::string& boneName, const Transform& start, const Transform& target, float duration,
                            bool loop, bool pingPong, std::function<float(float)> ease) {
    const int idx = skeleton.findBone(boneName);
    if (idx < 0) {
        return false;
    }
    play(idx, start, target, duration, loop, pingPong, std::move(ease));
    return true;
}

void SkeletonAnimator::clear() {
    tweens.clear();
}

void SkeletonAnimator::update(Skeleton& skeleton, float dt) {
    for (auto& tween : tweens) {
        tween.update(skeleton, dt);
    }
    if (skeleton.isGpuReady()) {
        skeleton.uploadBoneMatrices();
    }
}

Result<std::shared_ptr<Skeleton>> loadSkeletonFromGLTF(const std::string& path) {
    if (path.empty()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "glTF skeleton path must not be empty"));
    }

    cgltf_options options{};
    options.file.read = readContainedBoneGLTFFile;
    options.file.release = releaseContainedBoneGLTFFile;
    cgltf_data* raw = nullptr;
    if (cgltf_parse_file(&options, path.c_str(), &raw) != cgltf_result_success) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "Failed to parse glTF file for skeleton: " + path));
    }

    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(raw, cgltf_free);
    if (cgltf_load_buffers(&options, data.get(), path.c_str()) != cgltf_result_success) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "Failed to load glTF buffers for skeleton: " + path));
    }

    if (data->skins_count == 0 || data->skins[0].joints_count == 0) {
        return std::unexpected(make_error(ErrorCode::NotFound, "glTF file contains no skin/bones: " + path));
    }

    const cgltf_skin& skin = data->skins[0];
    auto skeleton = std::make_shared<Skeleton>();
    skeleton->bones.resize(skin.joints_count);

    std::unordered_map<const cgltf_node*, int> nodeToBone;
    for (cgltf_size i = 0; i < skin.joints_count; ++i) {
        nodeToBone.emplace(skin.joints[i], static_cast<int>(i));
    }

    for (cgltf_size i = 0; i < skin.joints_count; ++i) {
        const cgltf_node* node = skin.joints[i];
        Bone& bone = skeleton->bones[i];
        bone.name = (node && node->name) ? node->name : ("bone_" + std::to_string(i));
        bone.restLocal = node ? extractNodeRestTransform(*node) : Transform{};
        bone.local = bone.restLocal;

        if (node && node->parent) {
            if (auto it = nodeToBone.find(node->parent); it != nodeToBone.end()) {
                bone.parentIndex = it->second;
            }
        }

        if (skin.inverse_bind_matrices && i < skin.inverse_bind_matrices->count) {
            float m[16] = {};
            if (cgltf_accessor_read_float(skin.inverse_bind_matrices, i, m, 16)) {
                bone.inverseBindMatrix = glm::make_mat4(m);
            }
        }
    }

    // Read JOINTS_0 / WEIGHTS_0 from the first skinned primitive encountered.
    for (cgltf_size mi = 0; mi < data->meshes_count && skeleton->skinVertices.empty(); ++mi) {
        const cgltf_mesh& mesh = data->meshes[mi];
        for (cgltf_size pi = 0; pi < mesh.primitives_count && skeleton->skinVertices.empty(); ++pi) {
            const cgltf_primitive& prim = mesh.primitives[pi];
            const cgltf_accessor* jointsAcc = nullptr;
            const cgltf_accessor* weightsAcc = nullptr;
            for (cgltf_size ai = 0; ai < prim.attributes_count; ++ai) {
                const cgltf_attribute& attr = prim.attributes[ai];
                if (attr.type == cgltf_attribute_type_joints && attr.index == 0) {
                    jointsAcc = attr.data;
                } else if (attr.type == cgltf_attribute_type_weights && attr.index == 0) {
                    weightsAcc = attr.data;
                }
            }

            if (jointsAcc && weightsAcc && jointsAcc->count == weightsAcc->count) {
                skeleton->skinVertices.resize(jointsAcc->count);
                for (cgltf_size vi = 0; vi < jointsAcc->count; ++vi) {
                    cgltf_uint j[4] = {};
                    float w[4] = {};
                    cgltf_accessor_read_uint(jointsAcc, vi, j, 4);
                    cgltf_accessor_read_float(weightsAcc, vi, w, 4);
                    skeleton->skinVertices[vi].joints = glm::uvec4(j[0], j[1], j[2], j[3]);
                    skeleton->skinVertices[vi].weights = glm::vec4(w[0], w[1], w[2], w[3]);
                }
            }
        }
    }

    return skeleton;
}

namespace {

glm::mat4 ufbxToGlm(const ufbx_matrix& m) {
    glm::mat4 out(1.0f);
    out[0] = glm::vec4(static_cast<float>(m.cols[0].x), static_cast<float>(m.cols[0].y), static_cast<float>(m.cols[0].z), 0.0f);
    out[1] = glm::vec4(static_cast<float>(m.cols[1].x), static_cast<float>(m.cols[1].y), static_cast<float>(m.cols[1].z), 0.0f);
    out[2] = glm::vec4(static_cast<float>(m.cols[2].x), static_cast<float>(m.cols[2].y), static_cast<float>(m.cols[2].z), 0.0f);
    out[3] = glm::vec4(static_cast<float>(m.cols[3].x), static_cast<float>(m.cols[3].y), static_cast<float>(m.cols[3].z), 1.0f);
    return out;
}

struct UfbxVertexWithSkin {
    Vertex vertex;
    SkinVertex skin;
};

} // namespace

Result<std::vector<SkinnedFBXPart>> loadSkinnedFBX(const std::string& path, const std::shared_ptr<Shader>& shader) {
    if (path.empty() || !shader) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid path or shader for loadSkinnedFBX"));
    }
    if (!std::filesystem::exists(path)) {
        return std::unexpected(make_error(ErrorCode::NotFound, "FBX file not found: " + path));
    }

    ufbx_load_opts opts{};
    opts.target_axes = ufbx_axes_right_handed_y_up;
    opts.target_unit_meters = 1.0f;
    opts.space_conversion = UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY;
    opts.generate_missing_normals = true;
    opts.ignore_animation = true;

    ufbx_error error{};
    std::unique_ptr<ufbx_scene, void (*)(ufbx_scene*)> scene(ufbx_load_file(path.c_str(), &opts, &error), ufbx_free_scene);
    if (!scene) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, std::string("ufbx load failed: ") + error.description.data));
    }

    const std::filesystem::path fbxDir = std::filesystem::path(path).parent_path();
    std::unordered_map<std::string, std::shared_ptr<Texture>> texCache;

    auto resolveFbxTexturePath = [&](const std::string& rawName) -> std::string {
        if (rawName.empty()) {
            return {};
        }
        // Normalize Windows backslashes so filename extraction works on Linux.
        std::string normalized = rawName;
        std::replace(normalized.begin(), normalized.end(), '\\', '/');
        const std::filesystem::path rawPath(normalized);
        const std::string fname = rawPath.filename().string();
        if (fname.empty()) {
            return {};
        }
        const std::vector<std::filesystem::path> candidates = {
            rawPath,
            fbxDir / rawPath,
            fbxDir / fname,
            fbxDir / "Texture" / fname,
            fbxDir / "Textures" / fname,
            fbxDir.parent_path() / "Texture" / fname,
            fbxDir.parent_path() / "Textures" / fname,
            fbxDir.parent_path() / "Texture" / "PC" / "PNG" / fname,
            fbxDir.parent_path() / "Texture" / "PNG" / fname,
        };
        std::error_code ec;
        for (const auto& c : candidates) {
            if (!c.empty() && std::filesystem::is_regular_file(c, ec) && !ec) {
                return c.string();
            }
        }
        return {};
    };

    std::vector<SkinnedFBXPart> parts;

    for (size_t ni = 0; ni < scene->nodes.count; ++ni) {
        const ufbx_node* node = scene->nodes.data[ni];
        if (!node || !node->mesh) {
            continue;
        }
        const ufbx_mesh* fbxMesh = node->mesh;
        if (fbxMesh->skin_deformers.count == 0) {
            continue;
        }

        const ufbx_skin_deformer* skin = fbxMesh->skin_deformers.data[0];
        if (!skin || skin->clusters.count == 0) {
            continue;
        }

        // Build bone hierarchy for this skin deformer.
        std::unordered_map<const ufbx_node*, int> nodeToBone;
        std::vector<Bone> baseBones(skin->clusters.count);
        for (size_t ci = 0; ci < skin->clusters.count; ++ci) {
            const ufbx_skin_cluster* cluster = skin->clusters.data[ci];
            const ufbx_node* boneNode = cluster ? cluster->bone_node : nullptr;
            if (boneNode) {
                nodeToBone.emplace(boneNode, static_cast<int>(ci));
            }
            Bone& b = baseBones[ci];
            b.name =
                (boneNode && boneNode->name.length > 0) ? std::string(boneNode->name.data, boneNode->name.length) : ("bone_" + std::to_string(ci));
            if (cluster) {
                b.inverseBindMatrix = ufbxToGlm(cluster->geometry_to_bone);
            }
            if (boneNode) {
                b.restLocal.position = glm::vec3(static_cast<float>(boneNode->local_transform.translation.x),
                                                 static_cast<float>(boneNode->local_transform.translation.y),
                                                 static_cast<float>(boneNode->local_transform.translation.z));
                b.restLocal.rotation =
                    glm::quat(static_cast<float>(boneNode->local_transform.rotation.w), static_cast<float>(boneNode->local_transform.rotation.x),
                              static_cast<float>(boneNode->local_transform.rotation.y), static_cast<float>(boneNode->local_transform.rotation.z));
                b.restLocal.scale =
                    glm::vec3(static_cast<float>(boneNode->local_transform.scale.x), static_cast<float>(boneNode->local_transform.scale.y),
                              static_cast<float>(boneNode->local_transform.scale.z));
                b.local = b.restLocal;
            }
        }
        for (size_t ci = 0; ci < skin->clusters.count; ++ci) {
            const ufbx_skin_cluster* cluster = skin->clusters.data[ci];
            const ufbx_node* boneNode = cluster ? cluster->bone_node : nullptr;
            if (boneNode && boneNode->parent) {
                if (auto it = nodeToBone.find(boneNode->parent); it != nodeToBone.end()) {
                    baseBones[ci].parentIndex = it->second;
                }
            }
        }

        const size_t maxTriIndices = fbxMesh->max_face_triangles * 3;
        std::vector<uint32_t> triIndices(maxTriIndices);
        const bool hasNormal = fbxMesh->vertex_normal.exists;
        const bool hasUv = fbxMesh->vertex_uv.exists;
        const bool hasTangent = fbxMesh->vertex_tangent.exists;

        const size_t partCount = fbxMesh->material_parts.count;
        for (size_t pi = 0; pi < partCount; ++pi) {
            const ufbx_mesh_part& part = fbxMesh->material_parts.data[pi];
            if (part.num_triangles == 0) {
                continue;
            }

            std::vector<UfbxVertexWithSkin> expanded;
            expanded.reserve(part.num_triangles * 3);

            for (size_t fi = 0; fi < part.face_indices.count; ++fi) {
                const ufbx_face face = fbxMesh->faces.data[part.face_indices.data[fi]];
                const uint32_t numTris = ufbx_triangulate_face(triIndices.data(), maxTriIndices, fbxMesh, face);
                for (uint32_t i = 0; i < numTris * 3; ++i) {
                    const uint32_t corner = triIndices[i];
                    UfbxVertexWithSkin vs{};
                    const ufbx_vec3 p = ufbx_get_vertex_vec3(&fbxMesh->vertex_position, corner);
                    vs.vertex.Position = glm::vec3(static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z));
                    if (hasNormal) {
                        const ufbx_vec3 n = ufbx_get_vertex_vec3(&fbxMesh->vertex_normal, corner);
                        vs.vertex.Normal = glm::vec3(static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z));
                    } else {
                        vs.vertex.Normal = glm::vec3(0.0f, 1.0f, 0.0f);
                    }
                    if (hasUv) {
                        const ufbx_vec2 uv = ufbx_get_vertex_vec2(&fbxMesh->vertex_uv, corner);
                        vs.vertex.TexCoords = glm::vec2(static_cast<float>(uv.x), static_cast<float>(uv.y));
                    }
                    if (hasTangent) {
                        const ufbx_vec3 t = ufbx_get_vertex_vec3(&fbxMesh->vertex_tangent, corner);
                        vs.vertex.Tangent = glm::vec3(static_cast<float>(t.x), static_cast<float>(t.y), static_cast<float>(t.z));
                    } else {
                        vs.vertex.Tangent = glm::vec3(1.0f, 0.0f, 0.0f);
                    }

                    const uint32_t vertIdx = fbxMesh->vertex_indices.data[corner];
                    if (vertIdx < skin->vertices.count) {
                        const ufbx_skin_vertex sv = skin->vertices.data[vertIdx];
                        const uint32_t numWeights = std::min<uint32_t>(sv.num_weights, 4u);
                        for (uint32_t wi = 0; wi < numWeights; ++wi) {
                            const ufbx_skin_weight sw = skin->weights.data[sv.weight_begin + wi];
                            vs.skin.joints[wi] = sw.cluster_index;
                            vs.skin.weights[wi] = static_cast<float>(sw.weight);
                        }
                        const float sum = vs.skin.weights.x + vs.skin.weights.y + vs.skin.weights.z + vs.skin.weights.w;
                        if (sum > 0.0001f) {
                            vs.skin.weights /= sum;
                        }
                    }
                    expanded.push_back(vs);
                }
            }

            if (expanded.empty()) {
                continue;
            }

            auto mesh = std::make_shared<Mesh>();
            mesh->indices.resize(expanded.size());
            ufbx_vertex_stream streams[1] = {{expanded.data(), expanded.size(), sizeof(UfbxVertexWithSkin)}};
            ufbx_error idxErr{};
            const size_t numUnique = ufbx_generate_indices(streams, 1, mesh->indices.data(), mesh->indices.size(), nullptr, &idxErr);
            if (numUnique == 0) {
                continue;
            }

            auto skel = std::make_shared<Skeleton>();
            skel->bones = baseBones;
            skel->skinVertices.resize(numUnique);
            mesh->vertices.resize(numUnique);
            for (size_t vi = 0; vi < numUnique; ++vi) {
                mesh->vertices[vi] = expanded[vi].vertex;
                skel->skinVertices[vi] = expanded[vi].skin;
            }
            mesh->setup();

            auto mat = std::make_shared<PbrMaterial>(shader);
            mat->setAlbedoColor(glm::vec3(0.86f, 0.84f, 0.88f));
            mat->setRoughness(0.75f);
            mat->setMetallic(0.02f);

            const ufbx_material* fbxMat = (part.index < node->materials.count) ? node->materials.data[part.index] : nullptr;
            std::string matName;
            std::string diffuseTexName;
            if (fbxMat) {
                if (fbxMat->name.length > 0) {
                    matName.assign(fbxMat->name.data, fbxMat->name.length);
                }
                if (fbxMat->pbr.base_color.has_value) {
                    const auto c = fbxMat->pbr.base_color.value_vec4;
                    mat->setAlbedoColor(glm::vec3(static_cast<float>(c.x), static_cast<float>(c.y), static_cast<float>(c.z)));
                } else if (fbxMat->fbx.diffuse_color.has_value) {
                    const auto c = fbxMat->fbx.diffuse_color.value_vec4;
                    mat->setAlbedoColor(glm::vec3(static_cast<float>(c.x), static_cast<float>(c.y), static_cast<float>(c.z)));
                }

                const ufbx_texture* fbxTex = fbxMat->pbr.base_color.texture       ? fbxMat->pbr.base_color.texture
                                             : fbxMat->fbx.diffuse_color.texture  ? fbxMat->fbx.diffuse_color.texture
                                             : fbxMat->pbr.emission_color.texture ? fbxMat->pbr.emission_color.texture
                                                                                  : fbxMat->fbx.emission_color.texture;
                if (!fbxTex && fbxMat->textures.count > 0) {
                    fbxTex = fbxMat->textures.data[0].texture;
                }
                if (fbxTex) {
                    std::string rawTex;
                    if (fbxTex->relative_filename.length > 0) {
                        rawTex.assign(fbxTex->relative_filename.data, fbxTex->relative_filename.length);
                    } else if (fbxTex->filename.length > 0) {
                        rawTex.assign(fbxTex->filename.data, fbxTex->filename.length);
                    }
                    std::string normRaw = rawTex;
                    std::replace(normRaw.begin(), normRaw.end(), '\\', '/');
                    diffuseTexName = std::filesystem::path(normRaw).filename().string();

                    const std::string resolved = resolveFbxTexturePath(rawTex);
                    if (!resolved.empty()) {
                        auto it = texCache.find(resolved);
                        if (it == texCache.end()) {
                            it = texCache.emplace(resolved, Texture::fromFile(resolved, true)).first;
                        }
                        if (it->second && it->second->isValid()) {
                            mat->setAlbedoMap(it->second);
                        }
                    }
                }
            }

            const std::string nodeLabel = node->name.length > 0 ? std::string(node->name.data, node->name.length) : ("node_" + std::to_string(ni));
            const std::string deformerId = "fbx_skin_" + nodeLabel + "_" + std::to_string(pi);

            skel->uploadToGPU();
            mat->setVertexDeformer(skel->createDeformer(deformerId));

            auto model = std::make_shared<Model>();
            model->subMeshes.push_back({mesh, mat});
            model->boundsCenter = mesh->boundsCenter;
            model->boundsRadius = 2.0f;

            auto obj = std::make_shared<Object>(model);
            obj->setName(nodeLabel);
            obj->position = glm::vec3(static_cast<float>(node->node_to_world.cols[3].x), static_cast<float>(node->node_to_world.cols[3].y),
                                      static_cast<float>(node->node_to_world.cols[3].z));
            parts.push_back({std::move(obj), std::move(skel), nodeLabel, std::move(matName), std::move(diffuseTexName)});
        }
    }

    if (parts.empty()) {
        return std::unexpected(make_error(ErrorCode::NotFound, "FBX file contains no skinned meshes: " + path));
    }
    return parts;
}

} // namespace knot
