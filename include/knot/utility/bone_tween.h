#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <knot/error.h>
#include <knot/resources.h>
#include <knot/utility/tween.h>

namespace knot {

/** @brief Single bone in a hierarchical skeleton. */
struct Bone {
    /** @brief Optional bone name (for example, glTF joint node name). */
    std::string name;
    /** @brief Parent bone index in Skeleton::bones, or -1 for root bones. */
    int parentIndex = -1;
    /** @brief Inverse bind matrix transforming mesh-space vertices into bone-local space. */
    glm::mat4 inverseBindMatrix{1.0f};
    /** @brief Rest-pose local transform loaded from the asset or set procedurally. */
    Transform restLocal{};
    /** @brief Current animated local transform. */
    Transform local{};
};

/** @brief Per-vertex skinning influences uploaded as an SSBO and indexed by gl_VertexID. */
struct SkinVertex {
    /** @brief Up to 4 influencing bone indices. */
    glm::uvec4 joints{0u};
    /** @brief Corresponding blend weights (typically summing to 1). */
    glm::vec4 weights{0.0f};
};

/**
 * @brief Lightweight bone hierarchy with GPU SSBO skinning via VertexDeformer.
 *
 * Can be loaded from a glTF/GLB skin with loadSkeletonFromGLTF() or assembled
 * procedurally in code, then attached to any Material via createDeformer().
 */
class Skeleton {
public:
    /** @brief Ordered list of bones in the skeleton. */
    std::vector<Bone> bones;
    /** @brief Per-vertex bone indices and weights indexed by gl_VertexID. */
    std::vector<SkinVertex> skinVertices;

    Skeleton() = default;
    ~Skeleton();

    Skeleton(const Skeleton&) = delete;
    Skeleton& operator=(const Skeleton&) = delete;
    Skeleton(Skeleton&& other) noexcept;
    Skeleton& operator=(Skeleton&& other) noexcept;

    /** @brief Finds a bone index by name, or returns -1 if not found. */
    int findBone(const std::string& name) const;

    /** @brief Resets every bone's local transform back to restLocal. */
    void resetToRestPose();

    /** @brief Computes final GPU skinning matrices (globalTransform * inverseBindMatrix) for all bones. */
    std::vector<glm::mat4> computeSkinMatrices() const;

    /** @brief Uploads skinVertices and initial bone matrices to GPU SSBOs.
     *  @return Success, NotInitialized without a current OpenGL context, or InvalidArgument if empty. */
    VoidResult uploadToGPU();

    /** @brief Recomputes skin matrices and updates the bone SSBO in place. */
    VoidResult uploadBoneMatrices();

    /** @brief Releases owned GPU SSBO handles when an OpenGL context is current. */
    void shutdown();

    /** @brief Reports whether GPU SSBOs have been created and uploaded. */
    bool isGpuReady() const {
        return skinSSBO != 0 && boneSSBO != 0;
    }

    /** @brief Creates a reusable VertexDeformer bound to this skeleton's SSBOs.
     *  @param id Unique cache key for the generated deformed shader variant.
     *  @param skinBinding SSBO binding slot for SkinVertex array (default 10).
     *  @param boneBinding SSBO binding slot for bone mat4 array (default 11). */
    std::shared_ptr<VertexDeformer> createDeformer(const std::string& id = "knot_bone_skinning", int skinBinding = 10, int boneBinding = 11);

private:
    unsigned int skinSSBO = 0;
    unsigned int boneSSBO = 0;
    std::size_t skinCapacityBytes = 0;
    std::size_t boneCapacityBytes = 0;
};

/** @brief Smooth transform tween targeting a single bone in a Skeleton. */
struct BoneTween {
    int boneIndex = -1;
    Transform start{};
    Transform target{};
    float duration = 0.0f;
    float elapsed = 0.0f;
    bool loop = false;
    bool pingPong = false;
    bool reverse = false;
    bool finished = true;
    std::function<float(float)> ease = [](float t) { return t; };

    /** @brief Advances the tween by @p dt seconds and writes the interpolated local transform to the bone. */
    void update(Skeleton& skeleton, float dt);
};

/** @brief Manages multiple BoneTween instances and pushes updated matrices to the GPU. */
class SkeletonAnimator {
public:
    /** @brief Starts or replaces a tween targeting @p boneIndex. */
    void play(int boneIndex, const Transform& start, const Transform& target, float duration, bool loop = false, bool pingPong = false,
              std::function<float(float)> ease = nullptr);

    /** @brief Starts or replaces a tween targeting the named bone. Returns false if the bone does not exist. */
    bool play(const Skeleton& skeleton, const std::string& boneName, const Transform& start, const Transform& target, float duration,
              bool loop = false, bool pingPong = false, std::function<float(float)> ease = nullptr);

    /** @brief Removes all active bone tweens. */
    void clear();

    /** @brief Advances all tweens and updates the skeleton's GPU bone matrix SSBO when ready. */
    void update(Skeleton& skeleton, float dt);

    /** @brief Returns the number of registered tweens. */
    std::size_t size() const {
        return tweens.size();
    }

private:
    std::vector<BoneTween> tweens;
};

/**
 * @brief Loads the first skin (bones, hierarchy, inverse bind matrices, and JOINTS_0/WEIGHTS_0)
 *        from a glTF/GLB asset inside getSourceRoot().
 * @param path Path to a .gltf or .glb file.
 * @return Loaded Skeleton or an error describing why loading failed.
 */
Result<std::shared_ptr<Skeleton>> loadSkeletonFromGLTF(const std::string& path);

/** @brief Temporary skinned FBX load result (one Object + Skeleton per skinned submesh). */
struct SkinnedFBXPart {
    std::shared_ptr<Object> object;
    std::shared_ptr<Skeleton> skeleton;
    std::string nodeName;
    std::string materialName;
    std::string diffuseTextureName;
};

/** @brief Loads meshes, bones, and per-vertex skin weights from an FBX file using ufbx. */
Result<std::vector<SkinnedFBXPart>> loadSkinnedFBX(const std::string& path, const std::shared_ptr<Shader>& shader);

} // namespace knot
