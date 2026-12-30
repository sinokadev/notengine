// SPDX-License-Identifier: CC0 or Unlicense
// Copyright 2026 SinokaDev

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <knot/engine.h>
#include <knot/post.h>
#include <knot/resources.h>
#include <knot/scene.h>
#include <knot/utility.h>
#include <knot/utility/mesh_helper.h>

#include <cmath>
#include <iostream>
#include <memory>
#include <unordered_map>
#include <vector>

namespace {

// Subdivided horizontal plane in XZ centered at origin for smooth vertex deformation.
std::shared_ptr<knot::Model> createSubdividedPlane(float size, int segments, const std::shared_ptr<knot::Material>& material) {
    auto mesh = std::make_shared<knot::Mesh>();
    const int cols = segments + 1;
    mesh->vertices.reserve(static_cast<std::size_t>(cols * cols));
    mesh->indices.reserve(static_cast<std::size_t>(segments * segments * 6));

    for (int z = 0; z < cols; ++z) {
        const float vz = static_cast<float>(z) / static_cast<float>(segments);
        const float pz = (vz - 0.5f) * size;
        for (int x = 0; x < cols; ++x) {
            const float vx = static_cast<float>(x) / static_cast<float>(segments);
            const float px = (vx - 0.5f) * size;

            knot::Vertex v{};
            v.Position = glm::vec3(px, 0.0f, pz);
            v.TexCoords = glm::vec2(vx, vz);
            v.Normal = glm::vec3(0.0f, 1.0f, 0.0f);
            v.Tangent = glm::vec3(1.0f, 0.0f, 0.0f);
            mesh->vertices.push_back(v);
        }
    }

    for (int z = 0; z < segments; ++z) {
        for (int x = 0; x < segments; ++x) {
            const unsigned int i0 = static_cast<unsigned int>(z * cols + x);
            const unsigned int i1 = i0 + 1;
            const unsigned int i2 = i0 + static_cast<unsigned int>(cols);
            const unsigned int i3 = i2 + 1;

            mesh->indices.push_back(i0);
            mesh->indices.push_back(i2);
            mesh->indices.push_back(i1);
            mesh->indices.push_back(i1);
            mesh->indices.push_back(i2);
            mesh->indices.push_back(i3);
        }
    }

    mesh->setup();

    auto model = std::make_shared<knot::Model>();
    model->subMeshes.push_back({mesh, material});
    model->boundsCenter = glm::vec3(0.0f);
    model->boundsRadius = size * 0.9f;
    return model;
}

// Articulated vertical cylinder used to showcase 2-bone SSBO skinning via vertexId.
struct SkinVertex {
    glm::uvec4 joints;
    glm::vec4 weights;
};

struct SkinnedColumn {
    std::shared_ptr<knot::Model> model;
    std::vector<SkinVertex> skinData;
    GLuint skinSSBO = 0;
    GLuint boneSSBO = 0;

    ~SkinnedColumn() {
        if (glfwGetCurrentContext() != nullptr) {
            if (skinSSBO != 0)
                glDeleteBuffers(1, &skinSSBO);
            if (boneSSBO != 0)
                glDeleteBuffers(1, &boneSSBO);
        }
    }
};

std::unique_ptr<SkinnedColumn> createSkinnedColumn(float radius, float height, int radialSegs, int heightSegs,
                                                   const std::shared_ptr<knot::Material>& material) {
    auto out = std::make_unique<SkinnedColumn>();
    auto mesh = std::make_shared<knot::Mesh>();
    const int cols = radialSegs + 1;

    for (int y = 0; y <= heightSegs; ++y) {
        const float v = static_cast<float>(y) / static_cast<float>(heightSegs);
        const float py = v * height;

        // Smooth 2-bone blend along the column height (bone 0 = base, bone 1 = upper tip).
        const float w1 = std::clamp((v - 0.15f) / 0.70f, 0.0f, 1.0f);
        const float smoothW1 = w1 * w1 * (3.0f - 2.0f * w1);
        const float smoothW0 = 1.0f - smoothW1;

        for (int i = 0; i <= radialSegs; ++i) {
            const float u = static_cast<float>(i) / static_cast<float>(radialSegs);
            const float angle = u * glm::two_pi<float>();
            const float cx = std::cos(angle);
            const float sz = std::sin(angle);

            knot::Vertex vert{};
            vert.Position = glm::vec3(cx * radius, py, sz * radius);
            vert.TexCoords = glm::vec2(u, v);
            vert.Normal = glm::vec3(cx, 0.0f, sz);
            vert.Tangent = glm::vec3(-sz, 0.0f, cx);
            mesh->vertices.push_back(vert);

            out->skinData.push_back({glm::uvec4(0u, 1u, 0u, 0u), glm::vec4(smoothW0, smoothW1, 0.0f, 0.0f)});
        }
    }

    for (int y = 0; y < heightSegs; ++y) {
        for (int i = 0; i < radialSegs; ++i) {
            const unsigned int i0 = static_cast<unsigned int>(y * cols + i);
            const unsigned int i1 = i0 + 1;
            const unsigned int i2 = i0 + static_cast<unsigned int>(cols);
            const unsigned int i3 = i2 + 1;

            mesh->indices.push_back(i0);
            mesh->indices.push_back(i2);
            mesh->indices.push_back(i1);
            mesh->indices.push_back(i1);
            mesh->indices.push_back(i2);
            mesh->indices.push_back(i3);
        }
    }

    mesh->setup();

    glGenBuffers(1, &out->skinSSBO);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, out->skinSSBO);
    glBufferData(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(out->skinData.size() * sizeof(SkinVertex)), out->skinData.data(), GL_STATIC_DRAW);

    const glm::mat4 identity[2] = {glm::mat4(1.0f), glm::mat4(1.0f)};
    glGenBuffers(1, &out->boneSSBO);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, out->boneSSBO);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(identity), identity, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);

    out->model = std::make_shared<knot::Model>();
    out->model->subMeshes.push_back({mesh, material});
    out->model->boundsCenter = glm::vec3(0.0f, height * 0.5f, 0.0f);
    out->model->boundsRadius = height * 1.1f;
    return out;
}

float pingPongSmooth(float t) {
    const float wave = 0.5f - 0.5f * std::cos(t);
    return wave * wave * (3.0f - 2.0f * wave);
}

} // namespace

int main() {
    knot::Engine engine;
    if (!engine.init(1280, 720, "Knot | Vertex Deformer Showcase")) {
        return 1;
    }

    knot::post::enableFxaa();
    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, GLFW_CURSOR_DISABLED);
    engine.setClearColor(0.06f, 0.07f, 0.10f, 1.0f);

    knot::Scene scene;
    scene.setProbeSolidColor(glm::vec3(0.18f, 0.22f, 0.30f));

    auto pbrShader = knot::ShaderManager::get().getShader("pbrShader");
    auto alphaShader = knot::ShaderManager::get().getShader("alphaShader");

    scene.loadHDRMap(knot::getSourceRoot() + "assets/DaySkyHDRI001A_4K_HDR.exr");

    // Floor & subtle backdrop
    auto floorMat = std::make_shared<knot::PbrMaterial>(pbrShader);
    floorMat->setAlbedoColor(glm::vec3(0.16f, 0.18f, 0.22f));
    floorMat->setRoughness(0.55f);
    floorMat->setMetallic(0.1f);
    auto floor = std::make_shared<knot::Object>(knot::createPlane(34.0f, 18.0f), floorMat);
    floor->rotation = glm::angleAxis(-glm::half_pi<float>(), glm::vec3(1.0f, 0.0f, 0.0f));
    scene.getObjectManager().registerObject(floor);

    // Simple low plinth bars under each exhibit (just subtle spatial grouping)
    auto plinthMat = std::make_shared<knot::AlphaMaterial>(alphaShader, glm::vec3(0.11f, 0.12f, 0.15f));
    const float exhibitX[4] = {-7.5f, -2.5f, 2.5f, 7.5f};
    for (float x : exhibitX) {
        auto plinth = std::make_shared<knot::Object>(knot::createCube(), plinthMat);
        plinth->position = glm::vec3(x, 0.12f, 0.0f);
        plinth->scale = glm::vec3(3.6f, 0.24f, 3.6f);
        scene.getObjectManager().registerObject(plinth);
    }

    float elapsed = 0.0f;
    bool paused = false;
    float waveAmp = 0.28f;
    float latexPulse = 0.0f;
    float mergeFactor = 0.0f;

    // -------------------------------------------------------------------------
    // 1. Wave Surface (4-octave Gerstner waves + analytical tangent/normal)
    // -------------------------------------------------------------------------
    auto waveMat = std::make_shared<knot::PbrMaterial>(pbrShader);
    waveMat->setAlbedoColor(glm::vec3(0.06f, 0.36f, 0.68f));
    waveMat->setRoughness(0.10f);
    waveMat->setMetallic(0.08f);

    auto waveDeformer = std::make_shared<knot::VertexDeformer>();
    waveDeformer->id = "showcase_wave";
    waveDeformer->dynamic = true;
    waveDeformer->glslSource = R"(
uniform float u_WaveTime;
uniform float u_WaveAmp;

vec3 gerstnerWave(vec4 wave, vec3 p, inout vec3 tangent, inout vec3 binormal) {
    float steepness = wave.z * u_WaveAmp;
    float wavelength = wave.w;
    float k = 6.2831853 / wavelength;
    float c = sqrt(9.8 / k);
    vec2 d = normalize(wave.xy);
    float f = k * (dot(d, p.xz) - c * u_WaveTime);
    float a = steepness / k;

    tangent += vec3(
        -d.x * d.x * (steepness * sin(f)),
        d.x * (steepness * cos(f)),
        -d.x * d.y * (steepness * sin(f))
    );
    binormal += vec3(
        -d.x * d.y * (steepness * sin(f)),
        d.y * (steepness * cos(f)),
        -d.y * d.y * (steepness * sin(f))
    );

    return vec3(
        d.x * (a * cos(f)),
        a * sin(f),
        d.y * (a * cos(f))
    );
}

void knotDeformVertex(inout vec3 pos, inout vec3 normal, inout vec3 tangent, vec2 uv, uint vid) {
    vec3 gridPos = pos;
    vec3 T = vec3(1.0, 0.0, 0.0);
    vec3 B = vec3(0.0, 0.0, 1.0);
    vec3 offset = vec3(0.0);

    // (dirX, dirZ, steepness, wavelength)
    offset += gerstnerWave(vec4(1.0,  0.25, 0.32, 2.2), gridPos, T, B);
    offset += gerstnerWave(vec4(0.35, 1.0,  0.22, 1.35), gridPos, T, B);
    offset += gerstnerWave(vec4(-0.6, 0.8,  0.16, 0.90), gridPos, T, B);
    offset += gerstnerWave(vec4(0.85, -0.5, 0.12, 0.55), gridPos, T, B);

    pos = gridPos + offset;
    normal = normalize(cross(B, T));
    tangent = normalize(T);
}
)";
    waveDeformer->bind = [&](knot::Shader& shader) {
        shader.set("u_WaveTime", elapsed);
        shader.set("u_WaveAmp", waveAmp);
    };
    waveMat->setVertexDeformer(waveDeformer);

    auto waveObj = std::make_shared<knot::Object>(createSubdividedPlane(3.1f, 72, waveMat));
    waveObj->position = glm::vec3(exhibitX[0], 1.45f, 0.0f);
    scene.getObjectManager().registerObject(waveObj);

    // -------------------------------------------------------------------------
    // 2. Latex / Elastic Balloon Surface (glossy PBR + radial harmonic ripples)
    // -------------------------------------------------------------------------
    auto latexMat = std::make_shared<knot::PbrMaterial>(pbrShader);
    latexMat->setAlbedoColor(glm::vec3(0.88f, 0.14f, 0.36f));
    latexMat->setRoughness(0.11f);
    latexMat->setMetallic(0.02f);

    auto latexDeformer = std::make_shared<knot::VertexDeformer>();
    latexDeformer->id = "showcase_latex";
    latexDeformer->dynamic = true;
    latexDeformer->glslSource = R"(
uniform float u_LatexTime;
uniform float u_LatexPulse;

void knotDeformVertex(inout vec3 pos, inout vec3 normal, inout vec3 tangent, vec2 uv, uint vid) {
    vec3 dir = normalize(pos);
    float ripple1 = sin(dir.y * 9.0 - u_LatexTime * 3.4) * 0.06;
    float ripple2 = sin(dir.x * 6.0 + dir.z * 5.0 + u_LatexTime * 2.2) * 0.045;
    float stretch = u_LatexPulse * 0.24 * (dir.y * dir.y - 0.35);
    float bulge = sin(u_LatexTime * 1.9 + dir.z * 3.0) * 0.08 * u_LatexPulse;
    float disp = (ripple1 + ripple2) * (0.65 + 0.75 * u_LatexPulse) + stretch + bulge;

    pos += dir * disp;
    vec3 approxGrad = vec3(
        cos(dir.x * 6.0 + dir.z * 5.0 + u_LatexTime * 2.2) * 0.25,
        cos(dir.y * 9.0 - u_LatexTime * 3.4) * 0.35,
        cos(dir.x * 6.0 + dir.z * 5.0 + u_LatexTime * 2.2) * 0.22
    ) * (0.4 + u_LatexPulse);
    normal = normalize(normal - approxGrad * 0.45);
}
)";
    latexDeformer->bind = [&](knot::Shader& shader) {
        shader.set("u_LatexTime", elapsed);
        shader.set("u_LatexPulse", latexPulse);
    };
    latexMat->setVertexDeformer(latexDeformer);

    auto latexObj = std::make_shared<knot::Object>(knot::createSphere(48, 32), latexMat);
    latexObj->position = glm::vec3(exhibitX[1], 1.7f, 0.0f);
    latexObj->scale = glm::vec3(1.05f);
    scene.getObjectManager().registerObject(latexObj);

    // -------------------------------------------------------------------------
    // 3. 2-Bone Skeletal Skinning (vertexId + SSBO, zero changes to knot::Vertex)
    // -------------------------------------------------------------------------
    auto boneMat = std::make_shared<knot::PbrMaterial>(pbrShader);
    boneMat->setAlbedoColor(glm::vec3(0.92f, 0.72f, 0.28f));
    boneMat->setRoughness(0.24f);
    boneMat->setMetallic(0.85f);

    auto skinnedColumn = createSkinnedColumn(0.45f, 2.8f, 28, 32, boneMat);

    auto skinDeformer = std::make_shared<knot::VertexDeformer>();
    skinDeformer->id = "showcase_bone_skinning";
    skinDeformer->dynamic = true;
    skinDeformer->glslSource = R"(
struct SkinData {
    uvec4 joints;
    vec4 weights;
};

layout(std430, binding = 10) readonly buffer SkinVertexBuffer {
    SkinData skinVertices[];
};
layout(std430, binding = 11) readonly buffer BoneMatrixBuffer {
    mat4 boneMatrices[];
};

void knotDeformVertex(inout vec3 pos, inout vec3 normal, inout vec3 tangent, vec2 uv, uint vid) {
    SkinData s = skinVertices[vid];
    mat4 skin =
        s.weights.x * boneMatrices[s.joints.x] +
        s.weights.y * boneMatrices[s.joints.y] +
        s.weights.z * boneMatrices[s.joints.z] +
        s.weights.w * boneMatrices[s.joints.w];

    pos = (skin * vec4(pos, 1.0)).xyz;
    mat3 nMat = mat3(skin);
    normal = normalize(nMat * normal);
    tangent = normalize(nMat * tangent);
}
)";
    skinDeformer->bind = [&](knot::Shader&) {
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 10, skinnedColumn->skinSSBO);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 11, skinnedColumn->boneSSBO);
    };
    boneMat->setVertexDeformer(skinDeformer);

    auto boneObj = std::make_shared<knot::Object>(skinnedColumn->model);
    boneObj->position = glm::vec3(exhibitX[2], 0.24f, 0.0f);
    scene.getObjectManager().registerObject(boneObj);

    // -------------------------------------------------------------------------
    // 4. Merging Spheres (liquid-like attraction bridge driven by tweened factor)
    // -------------------------------------------------------------------------
    auto mergeMatA = std::make_shared<knot::PbrMaterial>(pbrShader);
    mergeMatA->setAlbedoColor(glm::vec3(0.18f, 0.88f, 0.76f));
    mergeMatA->setRoughness(0.12f);
    mergeMatA->setMetallic(0.65f);

    auto mergeMatB = std::make_shared<knot::PbrMaterial>(pbrShader);
    mergeMatB->setAlbedoColor(glm::vec3(0.22f, 0.72f, 0.96f));
    mergeMatB->setRoughness(0.12f);
    mergeMatB->setMetallic(0.65f);

    auto makeMergeDeformer = [&](const char* id, float pullDirX) {
        auto d = std::make_shared<knot::VertexDeformer>();
        d->id = id;
        d->dynamic = true;
        d->glslSource = R"(
uniform float u_Merge;
uniform float u_PullDir;

void knotDeformVertex(inout vec3 pos, inout vec3 normal, inout vec3 tangent, vec2 uv, uint vid) {
    vec3 dir = normalize(pos);
    float facing = max(0.0, dir.x * u_PullDir);
    float bridge = pow(facing, 2.2) * u_Merge;
    float pinch = (1.0 - facing) * 0.10 * u_Merge;
    pos.x += u_PullDir * bridge * 0.62;
    pos.yz *= 1.0 + bridge * 0.22 - pinch;
    normal = normalize(vec3(normal.x * (1.0 - bridge * 0.45), normal.y, normal.z));
}
)";
        d->bind = [&, pullDirX](knot::Shader& shader) {
            shader.set("u_Merge", mergeFactor);
            shader.set("u_PullDir", pullDirX);
        };
        return d;
    };

    mergeMatA->setVertexDeformer(makeMergeDeformer("showcase_merge_left", 1.0f));
    mergeMatB->setVertexDeformer(makeMergeDeformer("showcase_merge_right", -1.0f));

    auto mergeSphereLeft = std::make_shared<knot::Object>(knot::createSphere(36, 24), mergeMatA);
    auto mergeSphereRight = std::make_shared<knot::Object>(knot::createSphere(36, 24), mergeMatB);
    mergeSphereLeft->scale = glm::vec3(0.72f);
    mergeSphereRight->scale = glm::vec3(0.72f);
    mergeSphereLeft->position = glm::vec3(exhibitX[3] - 0.95f, 1.7f, 0.0f);
    mergeSphereRight->position = glm::vec3(exhibitX[3] + 0.95f, 1.7f, 0.0f);
    scene.getObjectManager().registerObject(mergeSphereLeft);
    scene.getObjectManager().registerObject(mergeSphereRight);

    // Lighting
    auto dirLight = std::make_shared<knot::DirLight>();
    dirLight->rotation = glm::quat(glm::vec3(glm::radians(48.0f), glm::radians(-28.0f), 0.0f));
    dirLight->ambient = glm::vec3(0.22f);
    dirLight->diffuse = glm::vec3(1.1f);
    dirLight->specular = glm::vec3(0.95f);
    scene.getLightManager().registerLight(dirLight);

    auto warmLight = std::make_shared<knot::PbrPointLight>(glm::vec3(-4.0f, 4.5f, 4.5f), glm::vec3(1.0f, 0.85f, 0.7f), 14.0f);
    auto coolLight = std::make_shared<knot::PbrPointLight>(glm::vec3(5.0f, 4.2f, 4.0f), glm::vec3(0.6f, 0.85f, 1.0f), 14.0f);
    scene.getLightManager().registerLight(warmLight);
    scene.getLightManager().registerLight(coolLight);

    auto camera = std::make_shared<knot::MovingCamera>(glm::vec3(0.0f, 3.0f, 12.2f));
    camera->rotate(0.0f, -45.0f);
    scene.setCamera(camera);

    std::unordered_map<knot::ScanCode, bool> keyStates;
    bool cursorCaptured = true;
    double lastX = 1280.0 * 0.5;
    double lastY = 720.0 * 0.5;

    std::cout << "[Info] Vertex Deformer Showcase\n"
              << "  Exhibits (left -> right): Wave | Latex Sphere | 2-Bone Skinning | Merging Spheres\n"
              << "  WASD / Q / E : move camera\n"
              << "  Mouse        : look around\n"
              << "  Space        : pause / resume animations\n"
              << "  ESC          : toggle cursor lock\n";

    engine.setEventCallback([&](knot::Event& event) {
        if (event.type == knot::KeyInput) {
            if (event.action == knot::KeyState::PRESS) {
                if (event.key == knot::ScanCode::ESCAPE) {
                    cursorCaptured = !cursorCaptured;
                    glfwSetInputMode(engine.getWindow().getHandle(), GLFW_CURSOR, cursorCaptured ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
                    event.handled = true;
                } else if (event.key == knot::ScanCode::SPACE) {
                    paused = !paused;
                    event.handled = true;
                }
                keyStates[event.key] = true;
            } else if (event.action == knot::KeyState::RELEASE) {
                keyStates[event.key] = false;
            }
        } else if (event.type == knot::MouseMoved && cursorCaptured) {
            const float xOffset = static_cast<float>(event.x - lastX);
            const float yOffset = static_cast<float>(lastY - event.y);
            lastX = event.x;
            lastY = event.y;
            camera->rotate(xOffset, yOffset);
            event.handled = true;
        }
    });

    scene.setUpdateCallback([&](knot::Scene&, float deltaTime) {
        if (!paused) {
            elapsed += deltaTime;

            // Smooth tweened animation curves for each exhibit
            waveAmp = 0.72f + 0.38f * pingPongSmooth(elapsed * 0.75f);
            latexPulse = pingPongSmooth(elapsed * 1.45f);
            mergeFactor = pingPongSmooth(elapsed * 1.25f);

            // Update merging spheres' positions (smooth ping-pong toward each other)
            const float halfGap = glm::mix(1.15f, 0.44f, mergeFactor);
            mergeSphereLeft->position.x = exhibitX[3] - halfGap;
            mergeSphereRight->position.x = exhibitX[3] + halfGap;

            // Update 2-bone matrices for the skinned column (pivot at y = 0.7)
            const float bendAngle = std::sin(elapsed * 1.35f) * 0.68f;
            const float twistAngle = std::cos(elapsed * 0.90f) * 0.75f;
            glm::mat4 boneMatrices[2];
            boneMatrices[0] = glm::mat4(1.0f);
            glm::mat4 bone1(1.0f);
            bone1 = glm::translate(bone1, glm::vec3(0.0f, 0.7f, 0.0f));
            bone1 = glm::rotate(bone1, bendAngle, glm::vec3(0.0f, 0.0f, 1.0f));
            bone1 = glm::rotate(bone1, twistAngle, glm::vec3(0.0f, 1.0f, 0.0f));
            bone1 = glm::translate(bone1, glm::vec3(0.0f, -0.7f, 0.0f));
            boneMatrices[1] = bone1;

            glBindBuffer(GL_SHADER_STORAGE_BUFFER, skinnedColumn->boneSSBO);
            glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(boneMatrices), boneMatrices);
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        }

        glm::vec3 moveDir(0.0f);
        if (keyStates[knot::ScanCode::W])
            moveDir += camera->getFront();
        if (keyStates[knot::ScanCode::S])
            moveDir -= camera->getFront();
        if (keyStates[knot::ScanCode::A])
            moveDir -= camera->getRight();
        if (keyStates[knot::ScanCode::D])
            moveDir += camera->getRight();
        if (keyStates[knot::ScanCode::E])
            moveDir.y += 1.0f;
        if (keyStates[knot::ScanCode::Q])
            moveDir.y -= 1.0f;

        if (glm::length(moveDir) > 0.0f) {
            camera->move(glm::normalize(moveDir), deltaTime);
        }
    });

    engine.setScene(scene);
    return engine.run().exitCode();
}
