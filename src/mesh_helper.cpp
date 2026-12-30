#include <glad/gl.h>
#include <knot/resources.h>
#include <knot/loading.h>
#include <knot/utility/mesh_helper.h>
#include <iostream>

#define TINYOBJLOADER_IMPLEMENTATION
#include <tinyobjloader/tiny_obj_loader.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <unordered_map>

#include "scene_asset_path.h"

namespace knot {
namespace {

using TexturePtr = std::shared_ptr<Texture>;

std::string getObjDirectory(const std::string& filePath) {
    return std::filesystem::path(filePath).parent_path().string();
}

bool readObjVertex(const tinyobj::attrib_t& attrib, const tinyobj::index_t& index, Vertex& vertex) {
    // TinyObjLoader can return success with an out-of-range index warning.
    const auto inRange = [](int i, std::size_t count) { return i >= 0 && static_cast<std::size_t>(i) < count; };
    if (!inRange(index.vertex_index, attrib.vertices.size() / 3) ||
        (index.texcoord_index != -1 && !inRange(index.texcoord_index, attrib.texcoords.size() / 2)) ||
        (index.normal_index != -1 && !inRange(index.normal_index, attrib.normals.size() / 3))) {
        std::cerr << "[Error] OBJ vertex attribute index out of range\n";
        return false;
    }

    const std::size_t position = static_cast<std::size_t>(index.vertex_index) * 3;
    vertex.Position = glm::vec3(attrib.vertices[position], attrib.vertices[position + 1], attrib.vertices[position + 2]);

    if (index.texcoord_index >= 0) {
        const std::size_t uv = static_cast<std::size_t>(index.texcoord_index) * 2;
        vertex.TexCoords = glm::vec2(attrib.texcoords[uv], attrib.texcoords[uv + 1]);
    } else {
        vertex.TexCoords = glm::vec2(0.0f);
    }

    if (index.normal_index >= 0) {
        const std::size_t normal = static_cast<std::size_t>(index.normal_index) * 3;
        vertex.Normal = glm::vec3(attrib.normals[normal], attrib.normals[normal + 1], attrib.normals[normal + 2]);
    } else {
        vertex.Normal = glm::vec3(0.0f, 1.0f, 0.0f);
    }

    return true;
}

} // namespace

void calculateMeshTangents(std::vector<Vertex>& vertices, const std::vector<unsigned int>& indices) {
    std::vector<glm::vec3> bitangents(vertices.size(), glm::vec3(0.0f));
    for (auto& v : vertices) {
        v.Tangent = glm::vec3(0.0f);
        v.TangentHandedness = 1.0f;
    }

    for (size_t i = 0; i < indices.size(); i += 3) {
        const unsigned int i0 = indices[i];
        const unsigned int i1 = indices[i + 1];
        const unsigned int i2 = indices[i + 2];
        Vertex& v0 = vertices[i0];
        Vertex& v1 = vertices[i1];
        Vertex& v2 = vertices[i2];

        glm::vec3 edge1 = v1.Position - v0.Position;
        glm::vec3 edge2 = v2.Position - v0.Position;
        glm::vec2 deltaUV1 = v1.TexCoords - v0.TexCoords;
        glm::vec2 deltaUV2 = v2.TexCoords - v0.TexCoords;

        const float determinant = deltaUV1.x * deltaUV2.y - deltaUV2.x * deltaUV1.y;
        if (std::abs(determinant) < 1.0e-8f) {
            continue;
        }
        const float f = 1.0f / determinant;

        glm::vec3 tangent;
        tangent.x = f * (deltaUV2.y * edge1.x - deltaUV1.y * edge2.x);
        tangent.y = f * (deltaUV2.y * edge1.y - deltaUV1.y * edge2.y);
        tangent.z = f * (deltaUV2.y * edge1.z - deltaUV1.y * edge2.z);
        const float tangentLengthSquared = glm::dot(tangent, tangent);
        if (tangentLengthSquared < 1.0e-12f) {
            continue;
        }
        tangent /= std::sqrt(tangentLengthSquared);

        glm::vec3 bitangent;
        bitangent.x = f * (-deltaUV2.x * edge1.x + deltaUV1.x * edge2.x);
        bitangent.y = f * (-deltaUV2.x * edge1.y + deltaUV1.x * edge2.y);
        bitangent.z = f * (-deltaUV2.x * edge1.z + deltaUV1.x * edge2.z);
        const float bitangentLengthSquared = glm::dot(bitangent, bitangent);
        if (bitangentLengthSquared >= 1.0e-12f) {
            bitangent /= std::sqrt(bitangentLengthSquared);
            bitangents[i0] += bitangent;
            bitangents[i1] += bitangent;
            bitangents[i2] += bitangent;
        }

        v0.Tangent += tangent;
        v1.Tangent += tangent;
        v2.Tangent += tangent;
    }

    for (size_t i = 0; i < vertices.size(); ++i) {
        Vertex& v = vertices[i];
        glm::vec3 normal = v.Normal;
        const float normalLengthSquared = glm::dot(normal, normal);
        if (normalLengthSquared < 1.0e-12f) {
            normal = glm::vec3(0.0f, 1.0f, 0.0f);
        } else {
            normal /= std::sqrt(normalLengthSquared);
        }

        glm::vec3 tangent = v.Tangent - normal * glm::dot(normal, v.Tangent);
        const float tangentLengthSquared = glm::dot(tangent, tangent);
        if (tangentLengthSquared < 1.0e-12f) {
            const glm::vec3 helper = std::abs(normal.z) < 0.999f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
            tangent = glm::cross(helper, normal);
        }
        v.Tangent = glm::normalize(tangent);
        const glm::vec3& b = bitangents[i];
        if (glm::dot(b, b) >= 1.0e-12f) {
            v.TangentHandedness = (glm::dot(glm::cross(normal, v.Tangent), b) < 0.0f) ? -1.0f : 1.0f;
        } else {
            v.TangentHandedness = 1.0f;
        }
    }
}

bool isValidTriangleList(const std::vector<unsigned int>& indices, std::size_t vertexCount) {
    if (indices.size() % 3 != 0) {
        return false;
    }

    for (unsigned int index : indices) {
        if (index >= vertexCount) {
            return false;
        }
    }

    return true;
}

std::shared_ptr<Mesh> createCube() {
    auto mesh = std::make_shared<Mesh>();
    mesh->vertices = {// Front (+Z)
                      {{-0.5f, -0.5f, 0.5f}, {0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}},
                      {{0.5f, -0.5f, 0.5f}, {1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}},
                      {{0.5f, 0.5f, 0.5f}, {1.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}},
                      {{-0.5f, 0.5f, 0.5f}, {0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}},
                      // Back (-Z)
                      {{0.5f, -0.5f, -0.5f}, {0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, 0.0f}},
                      {{-0.5f, -0.5f, -0.5f}, {1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, 0.0f}},
                      {{-0.5f, 0.5f, -0.5f}, {1.0f, 1.0f}, {0.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, 0.0f}},
                      {{0.5f, 0.5f, -0.5f}, {0.0f, 1.0f}, {0.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, 0.0f}},
                      // Top (+Y)
                      {{-0.5f, 0.5f, 0.5f}, {0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
                      {{0.5f, 0.5f, 0.5f}, {1.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
                      {{0.5f, 0.5f, -0.5f}, {1.0f, 1.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
                      {{-0.5f, 0.5f, -0.5f}, {0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
                      // Bottom (-Y)
                      {{-0.5f, -0.5f, -0.5f}, {0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
                      {{0.5f, -0.5f, -0.5f}, {1.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
                      {{0.5f, -0.5f, 0.5f}, {1.0f, 1.0f}, {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
                      {{-0.5f, -0.5f, 0.5f}, {0.0f, 1.0f}, {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
                      // Left (-X)
                      {{-0.5f, -0.5f, -0.5f}, {0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
                      {{-0.5f, -0.5f, 0.5f}, {1.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
                      {{-0.5f, 0.5f, 0.5f}, {1.0f, 1.0f}, {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
                      {{-0.5f, 0.5f, -0.5f}, {0.0f, 1.0f}, {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
                      // Right (+X)
                      {{0.5f, -0.5f, 0.5f}, {0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}},
                      {{0.5f, -0.5f, -0.5f}, {1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}},
                      {{0.5f, 0.5f, -0.5f}, {1.0f, 1.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}},
                      {{0.5f, 0.5f, 0.5f}, {0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}}};

    mesh->indices = {
        0,  1,  2,  2,  3,  0,  // Front
        4,  5,  6,  6,  7,  4,  // Back
        8,  9,  10, 10, 11, 8,  // Top
        12, 13, 14, 14, 15, 12, // Bottom
        16, 17, 18, 18, 19, 16, // Left
        20, 21, 22, 22, 23, 20  // Right
    };

    mesh->setup();
    return mesh;
}

std::shared_ptr<Mesh> createSphere(int sectors, int stacks) {
    if (sectors < 3 || stacks < 2)
        return nullptr;

    auto mesh = std::make_shared<Mesh>();
    const float PI = 3.14159265359f;

    for (int i = 0; i <= stacks; ++i) {
        float stackAngle = PI / 2 - i * (PI / stacks);
        float xy = cosf(stackAngle);
        float z = sinf(stackAngle);

        for (int j = 0; j <= sectors; ++j) {
            float sectorAngle = j * (2.0f * PI / sectors);
            float x = xy * cosf(sectorAngle);
            float y = xy * sinf(sectorAngle);

            glm::vec3 pos(x * 0.5f, y * 0.5f, z * 0.5f);
            glm::vec3 normal(x, y, z);
            glm::vec2 uv((float)j / sectors, (float)i / stacks);

            glm::vec3 tangent(-xy * sinf(sectorAngle), xy * cosf(sectorAngle), 0.0f);

            if (glm::length(tangent) < 0.0001f) {
                tangent = glm::vec3(1.0f, 0.0f, 0.0f);
            } else {
                tangent = glm::normalize(tangent);
            }

            mesh->vertices.push_back({pos, uv, normal, tangent});
        }
    }

    for (int i = 0; i < stacks; ++i) {
        for (int j = 0; j < sectors; ++j) {
            int first = (i * (sectors + 1)) + j;
            int second = first + sectors + 1;

            mesh->indices.push_back(first);
            mesh->indices.push_back(second);
            mesh->indices.push_back(first + 1);

            mesh->indices.push_back(second);
            mesh->indices.push_back(second + 1);
            mesh->indices.push_back(first + 1);
        }
    }

    mesh->setup();
    return mesh;
}

std::shared_ptr<Mesh> createPlane(float width, float height) {
    auto mesh = std::make_shared<Mesh>();
    float hw = width * 0.5f, hh = height * 0.5f;

    mesh->vertices = {{{-hw, -hh, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}},
                      {{hw, -hh, 0.0f}, {1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}},
                      {{hw, hh, 0.0f}, {1.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}},
                      {{-hw, hh, 0.0f}, {0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}}};

    mesh->indices = {0, 1, 2, 2, 3, 0};
    mesh->setup();
    return mesh;
}

std::shared_ptr<Mesh> createRegularPolygon(int sectors, float radius) {
    if (sectors < 3)
        return nullptr;

    auto mesh = std::make_shared<Mesh>();
    const float PI = 3.14159265359f;

    mesh->vertices.push_back({{0.0f, 0.0f, 0.0f}, {0.5f, 0.5f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}});

    for (int i = 0; i < sectors; ++i) {
        float angle = i * (2.0f * PI / sectors);
        float x = cosf(angle) * radius;
        float y = sinf(angle) * radius;

        mesh->vertices.push_back({{x, y, 0.0f}, {0.5f + 0.5f * cosf(angle), 0.5f + 0.5f * sinf(angle)}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}});
    }

    for (int i = 1; i <= sectors; ++i) {
        mesh->indices.push_back(0);
        mesh->indices.push_back(i);
        mesh->indices.push_back((i == sectors) ? 1 : i + 1);
    }

    mesh->setup();
    return mesh;
}

std::shared_ptr<Mesh> createMeshFromVertices(const std::vector<glm::vec3>& positions) {
    if (positions.size() < 3)
        return nullptr;

    auto mesh = std::make_shared<Mesh>();

    glm::vec3 center(0.0f);
    for (const auto& pos : positions)
        center += pos;
    center /= static_cast<float>(positions.size());

    mesh->vertices.push_back({center, {0.5f, 0.5f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}});

    float maxDist = 0.001f;
    for (const auto& pos : positions) {
        maxDist = glm::max(maxDist, glm::distance(center, pos));
    }

    for (const auto& pos : positions) {
        glm::vec3 dir = pos - center;
        glm::vec2 uv = glm::vec2(dir.x, dir.y) / (maxDist * 2.0f) + glm::vec2(0.5f);

        mesh->vertices.push_back({pos, uv, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}});
    }

    int count = (int)positions.size();
    for (int i = 1; i <= count; ++i) {
        mesh->indices.push_back(0);
        mesh->indices.push_back((i == count) ? 1 : i + 1);
        mesh->indices.push_back(i);
    }

    calculateMeshTangents(mesh->vertices, mesh->indices);

    mesh->setup();
    return mesh;
}

std::shared_ptr<Mesh> loadModelOBJ(const std::string& filePath) {
    tinyobj::attrib_t attrib;
    std::vector<tinyobj::shape_t> shapes;
    std::vector<tinyobj::material_t> materials;
    std::string warn, err;

    const std::string objDir = getObjDirectory(filePath);

    if (!tinyobj::LoadObj(&attrib, &shapes, &materials, &warn, &err, filePath.c_str(), objDir.c_str())) {
        std::cerr << "[Error] Failed to load the OBJ File: " << warn << err << std::endl;
        return nullptr;
    }

    auto mesh = std::make_shared<Mesh>();

    struct IndexTuple {
        int v_idx, vt_idx, vn_idx;
        bool operator<(const IndexTuple& other) const {
            if (v_idx != other.v_idx)
                return v_idx < other.v_idx;
            if (vt_idx != other.vt_idx)
                return vt_idx < other.vt_idx;
            return vn_idx < other.vn_idx;
        }
    };
    std::map<IndexTuple, unsigned int> uniqueVertices;

    for (const auto& shape : shapes) {
        for (const auto& index : shape.mesh.indices) {
            IndexTuple idxTuple = {index.vertex_index, index.texcoord_index, index.normal_index};

            if (uniqueVertices.count(idxTuple) == 0) {
                Vertex vertex{};
                if (!readObjVertex(attrib, index, vertex))
                    return nullptr;

                uniqueVertices[idxTuple] = static_cast<unsigned int>(mesh->vertices.size());
                mesh->vertices.push_back(vertex);
            }

            mesh->indices.push_back(uniqueVertices[idxTuple]);
        }
    }

    if (mesh->vertices.empty() || mesh->indices.empty()) {
        std::cerr << "[Error] OBJ file contains no mesh geometry: " << filePath << std::endl;
        return nullptr;
    }

    calculateMeshTangents(mesh->vertices, mesh->indices);

    mesh->indexCount = static_cast<unsigned int>(mesh->indices.size());
    mesh->setup();

    return mesh;
}

std::shared_ptr<Model> loadModelOBJWithMTL(const std::string& filePath, std::shared_ptr<Shader> pbrShader) {
    if (!pbrShader) {
        std::cerr << "[Error] A PBR shader is required to load OBJ materials" << std::endl;
        return nullptr;
    }

    tinyobj::attrib_t attrib;
    std::vector<tinyobj::shape_t> shapes;
    std::vector<tinyobj::material_t> materials;
    std::string warn, err;

    const std::string objDir = getObjDirectory(filePath);

    if (!tinyobj::LoadObj(&attrib, &shapes, &materials, &warn, &err, filePath.c_str(), objDir.c_str())) {
        std::cerr << "[Error] Failed to load the OBJ File: " << warn << err << std::endl;
        return nullptr;
    }

    struct IndexTuple {
        int v_idx, vt_idx, vn_idx;
        bool operator<(const IndexTuple& other) const {
            if (v_idx != other.v_idx)
                return v_idx < other.v_idx;
            if (vt_idx != other.vt_idx)
                return vt_idx < other.vt_idx;
            return vn_idx < other.vn_idx;
        }
    };

    struct MaterialGroup {
        std::vector<Vertex> vertices;
        std::vector<unsigned int> indices;
        std::map<IndexTuple, unsigned int> uniqueVertices;
    };

    std::map<int, MaterialGroup> groups;

    for (const auto& shape : shapes) {
        size_t indexOffset = 0;
        size_t faceIndex = 0;

        for (const unsigned char faceVertexCount : shape.mesh.num_face_vertices) {
            int materialId = -1;

            if (faceIndex < shape.mesh.material_ids.size()) {
                materialId = shape.mesh.material_ids[faceIndex];
            }
            ++faceIndex;

            MaterialGroup& group = groups[materialId];

            for (unsigned char v = 0; v < faceVertexCount; ++v) {
                const tinyobj::index_t idx = shape.mesh.indices[indexOffset + v];

                IndexTuple idxTuple = {idx.vertex_index, idx.texcoord_index, idx.normal_index};

                auto it = group.uniqueVertices.find(idxTuple);
                if (it == group.uniqueVertices.end()) {
                    Vertex vertex{};
                    if (!readObjVertex(attrib, idx, vertex))
                        return nullptr;

                    it = group.uniqueVertices.emplace(idxTuple, static_cast<unsigned int>(group.vertices.size())).first;
                    group.vertices.push_back(vertex);
                }

                group.indices.push_back(it->second);
            }

            indexOffset += faceVertexCount;
        }
    }

    std::unordered_map<std::string, TexturePtr> textureCache;

    const std::filesystem::path allowedRoot(getSourceRoot());

    auto getTexture = [&objDir, &allowedRoot, &textureCache](const std::string& texName) -> TexturePtr {
        if (texName.empty())
            return nullptr;

        const auto resolved = resolveContained(texName, std::filesystem::path(objDir), allowedRoot);
        if (!resolved) {
            std::cout << "[Warning] MTL texture path rejected or not found: " << texName << std::endl;
            return nullptr;
        }

        const std::string pathStr = resolved->generic_string();

        auto it = textureCache.find(pathStr);
        if (it != textureCache.end())
            return it->second;

        TexturePtr texture = Texture::fromFile(pathStr);
        textureCache.emplace(pathStr, texture);
        return texture;
    };

    auto createMaterial = [&materials, &getTexture, pbrShader](int materialId) -> std::shared_ptr<PbrMaterial> {
        glm::vec3 albedoColor(1.0f);
        float metallicFactor = 0.0f;
        float roughnessFactor = 0.5f;

        TexturePtr albedoTex;
        TexturePtr metallicTex;
        TexturePtr roughnessTex;
        TexturePtr normalTex;

        if (materialId >= 0 && materialId < static_cast<int>(materials.size())) {
            const tinyobj::material_t& mtl = materials[materialId];

            albedoColor = glm::vec3(mtl.diffuse[0], mtl.diffuse[1], mtl.diffuse[2]);

            if (!mtl.diffuse_texname.empty()) {
                albedoTex = getTexture(mtl.diffuse_texname);
            }

            if (!mtl.metallic_texname.empty()) {
                metallicTex = getTexture(mtl.metallic_texname);
            } else if (mtl.metallic > 0.0f) {
                metallicFactor = glm::clamp(mtl.metallic, 0.0f, 1.0f);
            }

            if (!mtl.roughness_texname.empty()) {
                roughnessTex = getTexture(mtl.roughness_texname);
            } else if (mtl.roughness > 0.0f) {
                roughnessFactor = glm::clamp(mtl.roughness, 0.0f, 1.0f);
            } else if (mtl.shininess > 0.0f) {
                roughnessFactor = glm::clamp(sqrtf(2.0f / (mtl.shininess + 2.0f)), 0.05f, 1.0f);
            } else {
                roughnessFactor = 1.0f;
            }

            normalTex = getTexture(mtl.normal_texname);

            if (!normalTex) {
                normalTex = getTexture(mtl.bump_texname);
            }
        }

        return std::make_shared<PbrMaterial>(pbrShader, albedoColor, metallicFactor, roughnessFactor, 1.0f, std::move(albedoTex),
                                             std::move(metallicTex), std::move(roughnessTex), nullptr, std::move(normalTex));
    };

    auto model = std::make_shared<Model>();

    for (auto& [materialId, group] : groups) {
        if (group.indices.empty())
            continue;

        auto mesh = std::make_shared<Mesh>();
        mesh->vertices = std::move(group.vertices);
        mesh->indices = std::move(group.indices);

        calculateMeshTangents(mesh->vertices, mesh->indices);

        mesh->indexCount = static_cast<unsigned int>(mesh->indices.size());
        mesh->setup();

        model->subMeshes.emplace_back(std::move(mesh), createMaterial(materialId));
    }

    if (model->subMeshes.empty()) {
        return nullptr;
    }

    model->calculateBounds();
    return model;
}

#define CGLTF_IMPLEMENTATION
#include <cgltf/cgltf.h>

// stb_image.h is already implemented in texture.cpp; include without the
// implementation guard so we can call stbi_load_from_memory for embedded images.
#include <stb/stb_image.h>

#include <knot/texture.h>

namespace {

// cgltf_validate also reads index data. Check the backing storage first, using
// subtraction and division so even large counts cannot wrap an end offset.
bool fitsView(const cgltf_buffer_view& view, size_t offset, size_t count, size_t stride, size_t width, size_t alignment) {
    if (!count || !alignment || stride < width || !width || offset > view.size || width > view.size - offset)
        return false;
    return offset % alignment == 0 && view.offset % alignment == 0 && stride % alignment == 0 && count - 1 <= (view.size - offset - width) / stride;
}

bool validGLTFStorage(const cgltf_data& data) {
    for (size_t i = 0; i < data.buffer_views_count; ++i) {
        const auto& view = data.buffer_views[i];
        if (!view.buffer || !view.buffer->data || !view.size || view.offset > view.buffer->size || view.size > view.buffer->size - view.offset)
            return false;
    }

    for (size_t i = 0; i < data.accessors_count; ++i) {
        const auto& a = data.accessors[i];
        const size_t component = cgltf_component_size(a.component_type);
        const size_t width = cgltf_calc_size(a.type, a.component_type);
        if (!a.count || !component || a.type == cgltf_type_invalid)
            return false;
        if (a.buffer_view && !fitsView(*a.buffer_view, a.offset, a.count, a.stride, width, component))
            return false;

        if (a.is_sparse) {
            const auto& s = a.sparse;
            const size_t indexSize = cgltf_component_size(s.indices_component_type);
            // The bundled reader steps through sparse values using the base accessor's stride.
            if (s.count > a.count || (s.count > 1 && a.stride != width) ||
                !fitsView(*s.indices_buffer_view, s.indices_byte_offset, s.count, indexSize, indexSize, indexSize) ||
                !fitsView(*s.values_buffer_view, s.values_byte_offset, s.count, width, width, component))
                return false;
        }
    }

    for (size_t i = 0; i < data.images_count; ++i) {
        const auto* view = data.images[i].buffer_view;
        if (view && view->size > static_cast<size_t>(std::numeric_limits<int>::max()))
            return false; // stbi_load_from_memory takes a signed int length.
    }
    return true;
}

using GLTFData = std::unique_ptr<cgltf_data, decltype(&cgltf_free)>;

cgltf_result readContainedGLTFFile(const cgltf_memory_options*, const cgltf_file_options*, const char* path, cgltf_size* size, void** data) {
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
    void* buffer = std::malloc(fileSize > 0 ? static_cast<size_t>(fileSize) : 1);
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

void releaseContainedGLTFFile(const cgltf_memory_options*, const cgltf_file_options*, void* data, cgltf_size) {
    std::free(data);
}

GLTFData readGLTF(const std::string& filePath) {
    cgltf_options options{};
    options.file.read = readContainedGLTFFile;
    options.file.release = releaseContainedGLTFFile;
    cgltf_data* raw = nullptr;
    if (cgltf_parse_file(&options, filePath.c_str(), &raw) != cgltf_result_success) {
        std::cerr << "[Error] GLTF: Failed to parse file: " << filePath << '\n';
        return {nullptr, cgltf_free};
    }

    GLTFData data(raw, cgltf_free);
    if (cgltf_load_buffers(&options, data.get(), filePath.c_str()) != cgltf_result_success || !validGLTFStorage(*data) ||
        cgltf_validate(data.get()) != cgltf_result_success) {
        std::cerr << "[Error] GLTF: Invalid document or buffer data: " << filePath << '\n';
        return {nullptr, cgltf_free};
    }
    return data;
}

/** @brief Loads a glTF texture, optionally extracting a packed channel and applying its factor. */
knot::TexturePtr cgltfLoadTexture(const cgltf_texture_view& view, const std::string& gltfDir,
                                  std::unordered_map<std::string, knot::TexturePtr>& cache, int channel = -1, glm::vec3 factor = glm::vec3(1.0f),
                                  knot::LoadingTask* task = nullptr) {
    if (!view.texture || !view.texture->image)
        return nullptr;

    const cgltf_image* image = view.texture->image;
    const std::string key = std::to_string(reinterpret_cast<uintptr_t>(image)) + ":" + std::to_string(channel) + ":" + std::to_string(factor.x) +
                            ":" + std::to_string(factor.y) + ":" + std::to_string(factor.z);
    auto it = cache.find(key);
    if (it != cache.end())
        return it->second;

    // glTF UVs use the image's top-left origin. Do not inherit the HDR/OBJ loader's flip.
    stbi_set_flip_vertically_on_load(false);
    int w = 0, h = 0, channels = 0;
    unsigned char* pixels = nullptr;
    if (image->buffer_view) {
        const cgltf_buffer_view* bv = image->buffer_view;
        const unsigned char* data = cgltf_buffer_view_data(bv);
        pixels = stbi_load_from_memory(data, static_cast<int>(bv->size), &w, &h, &channels, 4);
    } else if (image->uri) {
        std::string decoded(image->uri);
        cgltf_decode_uri(decoded.data());
        decoded.resize(std::strlen(decoded.c_str()));

        const auto resolved = knot::resolveContained(decoded, std::filesystem::path(gltfDir), knot::getSourceRoot());
        if (!resolved) {
            std::cerr << "[Warning] GLTF: rejected or missing texture path: " << image->uri << "\n";
            cache.emplace(key, nullptr);
            return nullptr;
        }
        pixels = stbi_load(resolved->string().c_str(), &w, &h, &channels, 4);
    }

    if (!pixels) {
        std::cerr << "[Warning] GLTF: failed to decode texture: " << (image->uri ? image->uri : "embedded image") << "\n";
        cache.emplace(key, nullptr);
        return nullptr;
    }

    // glTF base-color images are sRGB encoded but their factor is linear.
    // Combine them in linear space, then keep the sRGB-encoded bytes expected
    // by the PBR shader's explicit albedo decode.
    for (size_t i = 0; i < static_cast<size_t>(w) * h; ++i) {
        unsigned char* pixel = pixels + i * 4;
        if (channel >= 0) {
            for (int c = 0; c < 3; ++c) {
                pixel[c] = static_cast<unsigned char>(glm::clamp(static_cast<float>(pixel[channel]) * factor[c], 0.0f, 255.0f));
            }
        } else {
            for (int c = 0; c < 3; ++c) {
                const float encoded = static_cast<float>(pixel[c]) / 255.0f;
                const float linear = std::pow(encoded, 2.2f) * factor[c];
                pixel[c] = static_cast<unsigned char>(std::round(std::pow(glm::clamp(linear, 0.0f, 1.0f), 1.0f / 2.2f) * 255.0f));
            }
        }
    }
    knot::TexturePtr texture;
    if (task) {
        const size_t byteCount = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
        std::vector<unsigned char> ownedPixels(pixels, pixels + byteCount);
        stbi_image_free(pixels);
        texture = std::make_shared<knot::Texture>();
        task->enqueueMainThread([texture, data = std::move(ownedPixels), w, h]() -> knot::VoidResult {
            if (auto uploaded = knot::Texture::fromMemory(data.data(), w, h, knot::TextureFormat::RGBA8, true)) {
                texture->swapWith(*uploaded);
            }
            return {};
        });
    } else {
        texture = knot::Texture::fromMemory(pixels, w, h, knot::TextureFormat::RGBA8, true);
        stbi_image_free(pixels);
    }
    cache.emplace(key, texture);
    return texture;
}

/** @brief Converts a single cgltf_primitive into a knot::Mesh. */
std::shared_ptr<knot::Mesh> cgltfPrimitiveToMesh(const cgltf_primitive& prim, knot::LoadingTask* task = nullptr) {
    const cgltf_accessor* posAcc = nullptr;
    const cgltf_accessor* normAcc = nullptr;
    const cgltf_accessor* uvAcc = nullptr;
    const cgltf_accessor* tanAcc = nullptr;

    for (cgltf_size ai = 0; ai < prim.attributes_count; ++ai) {
        const cgltf_attribute& attr = prim.attributes[ai];
        switch (attr.type) {
        case cgltf_attribute_type_position:
            posAcc = attr.data;
            break;
        case cgltf_attribute_type_normal:
            normAcc = attr.data;
            break;
        case cgltf_attribute_type_texcoord:
            if (attr.index == 0)
                uvAcc = attr.data;
            break;
        case cgltf_attribute_type_tangent:
            tanAcc = attr.data;
            break;
        default:
            break;
        }
    }

    // Check the shape before asking cgltf to write into fixed-size component arrays.
    // cgltf_validate already checked that all attributes have the same count.
    if (!posAcc || posAcc->type != cgltf_type_vec3 || (normAcc && normAcc->type != cgltf_type_vec3) || (uvAcc && uvAcc->type != cgltf_type_vec2) ||
        (tanAcc && tanAcc->type != cgltf_type_vec4)) {
        std::cerr << "[Error] GLTF: Unexpected vertex attribute layout\n";
        return nullptr;
    }

    const size_t vertexCount = posAcc->count;
    const size_t indexCount = prim.indices ? prim.indices->count : vertexCount;
    auto mesh = std::make_shared<knot::Mesh>();
    if (vertexCount > mesh->vertices.max_size() || vertexCount > std::numeric_limits<unsigned int>::max() || indexCount > mesh->indices.max_size() ||
        indexCount > static_cast<size_t>(std::numeric_limits<GLsizei>::max()) || indexCount % 3 != 0) {
        std::cerr << "[Error] GLTF: Invalid vertex or triangle count\n";
        return nullptr;
    }

    mesh->vertices.resize(vertexCount);
    for (size_t i = 0; i < vertexCount; ++i) {
        float position[3] = {};
        float normal[3] = {0, 1, 0};
        float uv[2] = {};
        float tangent[4] = {};
        if (!cgltf_accessor_read_float(posAcc, i, position, 3) || (normAcc && !cgltf_accessor_read_float(normAcc, i, normal, 3)) ||
            (uvAcc && !cgltf_accessor_read_float(uvAcc, i, uv, 2)) || (tanAcc && !cgltf_accessor_read_float(tanAcc, i, tangent, 4))) {
            std::cerr << "[Error] GLTF: Failed to read vertex attributes\n";
            return nullptr;
        }
        const float handedness = (tanAcc && tangent[3] < 0.0f) ? -1.0f : 1.0f;
        mesh->vertices[i] = {{position[0], position[1], position[2]},
                             {uv[0], uv[1]},
                             {normal[0], normal[1], normal[2]},
                             {tangent[0], tangent[1], tangent[2]},
                             handedness};
    }

    // Non-indexed primitives use the vertex order as their implicit index stream.
    mesh->indices.resize(indexCount);
    for (size_t i = 0; i < indexCount; ++i) {
        cgltf_uint index = static_cast<cgltf_uint>(i);
        if (prim.indices && !cgltf_accessor_read_uint(prim.indices, i, &index, 1))
            return nullptr;
        mesh->indices[i] = index;
    }

    if (!knot::isValidTriangleList(mesh->indices, vertexCount)) {
        std::cerr << "[Error] GLTF: Out-of-range or incomplete triangle indices\n";
        return nullptr;
    }

    if (!tanAcc)
        knot::calculateMeshTangents(mesh->vertices, mesh->indices);

    mesh->indexCount = static_cast<unsigned int>(mesh->indices.size());
    if (task) {
        task->enqueueMainThread([mesh]() -> knot::VoidResult {
            mesh->setup();
            return {};
        });
    } else {
        mesh->setup();
    }

    return mesh;
}

knot::TexturePtr makeDeferredGltfSolidColor(knot::LoadingTask* task, const glm::vec3& color) {
    if (!task) {
        return nullptr;
    }
    auto tex = std::make_shared<knot::Texture>();
    task->enqueueMainThread([tex, color]() -> knot::VoidResult {
        if (auto solid = knot::Texture::solidColor(color)) {
            tex->swapWith(*solid);
        }
        return {};
    });
    return tex;
}

/** @brief Creates a PbrMaterial from a cgltf_material. */
std::shared_ptr<knot::PbrMaterial> cgltfMakeMaterial(const cgltf_material* mat, const std::string& gltfDir,
                                                     std::unordered_map<std::string, knot::TexturePtr>& texCache,
                                                     std::shared_ptr<knot::Shader> shader, knot::LoadingTask* task = nullptr) {
    glm::vec3 albedoColor(1.0f);
    float metallicFactor = 1.0f;
    float roughnessFactor = 1.0f;
    float opacity = 1.0f;
    float aoStrength = 1.0f;
    bool doubleSided = false;

    knot::TexturePtr albedoTex;
    knot::TexturePtr metallicTex;
    knot::TexturePtr roughnessTex;
    knot::TexturePtr normalTex;
    knot::TexturePtr aoTex;

    if (mat && mat->has_pbr_metallic_roughness) {
        const cgltf_pbr_metallic_roughness& pbr = mat->pbr_metallic_roughness;
        albedoColor = glm::vec3(pbr.base_color_factor[0], pbr.base_color_factor[1], pbr.base_color_factor[2]);
        metallicFactor = pbr.metallic_factor;
        roughnessFactor = pbr.roughness_factor;
        albedoTex = cgltfLoadTexture(pbr.base_color_texture, gltfDir, texCache, -1, albedoColor, task);
        metallicTex = cgltfLoadTexture(pbr.metallic_roughness_texture, gltfDir, texCache, 2, glm::vec3(metallicFactor), task);
        roughnessTex = cgltfLoadTexture(pbr.metallic_roughness_texture, gltfDir, texCache, 1, glm::vec3(roughnessFactor), task);
    }

    if (mat) {
        aoStrength = mat->occlusion_texture.scale;
        doubleSided = mat->double_sided != 0;
        // KHR_materials_transmission has no direct equivalent in this raster renderer.
        // Approximate transmitted surfaces as translucent so the refrigerator contents remain visible.
        if (mat->has_transmission && mat->transmission.transmission_factor > 0.0f)
            opacity = glm::clamp(1.0f - mat->transmission.transmission_factor, 0.08f, 1.0f);
        normalTex = cgltfLoadTexture(mat->normal_texture, gltfDir, texCache, -1, glm::vec3(1.0f), task);
        aoTex = cgltfLoadTexture(mat->occlusion_texture, gltfDir, texCache, -1, glm::vec3(1.0f), task);
    }

    if (task) {
        if (!albedoTex)
            albedoTex = makeDeferredGltfSolidColor(task, albedoColor);
        if (!metallicTex)
            metallicTex = makeDeferredGltfSolidColor(task, glm::vec3(metallicFactor));
        if (!roughnessTex)
            roughnessTex = makeDeferredGltfSolidColor(task, glm::vec3(roughnessFactor));
        if (!aoTex)
            aoTex = makeDeferredGltfSolidColor(task, glm::vec3(1.0f));
        if (!normalTex)
            normalTex = makeDeferredGltfSolidColor(task, glm::vec3(0.5f, 0.5f, 1.0f));
    }

    return std::make_shared<knot::PbrMaterial>(shader, albedoColor, metallicFactor, roughnessFactor, 1.0f, std::move(albedoTex),
                                               std::move(metallicTex), std::move(roughnessTex), std::move(aoTex), std::move(normalTex), opacity,
                                               aoStrength, doubleSided);
}

} // anonymous namespace

std::shared_ptr<Model> loadModelGLTF(const std::string& filePath, std::shared_ptr<Shader> pbrShader) {
    if (!pbrShader) {
        std::cerr << "[Error] GLTF: A PBR shader is required\n";
        return nullptr;
    }

    const auto data = readGLTF(filePath);
    if (!data)
        return nullptr;

    const std::string gltfDir = std::filesystem::path(filePath).parent_path().string();
    std::unordered_map<std::string, TexturePtr> texCache;

    auto model = std::make_shared<Model>();

    for (cgltf_size mi = 0; mi < data->meshes_count; ++mi) {
        const cgltf_mesh& gltfMesh = data->meshes[mi];

        for (cgltf_size pi = 0; pi < gltfMesh.primitives_count; ++pi) {
            if (gltfMesh.primitives[pi].type != cgltf_primitive_type_triangles)
                continue;
            auto mesh = cgltfPrimitiveToMesh(gltfMesh.primitives[pi]);
            if (!mesh)
                return nullptr;

            auto material = cgltfMakeMaterial(gltfMesh.primitives[pi].material, gltfDir, texCache, pbrShader);
            model->subMeshes.emplace_back(std::move(mesh), std::move(material));
        }
    }

    if (model->subMeshes.empty()) {
        std::cerr << "[Error] GLTF: No triangle primitives found in: " << filePath << "\n";
        return nullptr;
    }

    model->calculateBounds();
    return model;
}

GLTFParseResult loadSceneGLTFImpl(const std::string& filePath, std::shared_ptr<Shader> pbrShader, LoadingTask* task) {
    GLTFParseResult result;

    if (!pbrShader) {
        std::cerr << "[Error] GLTF: A PBR shader is required\n";
        return {};
    }

    if (task) {
        task->setStage("Parsing glTF");
        task->setCurrentAsset(std::filesystem::path(filePath).filename().string());
    }

    const auto data = readGLTF(filePath);
    if (!data)
        return {};

    const std::string gltfDir = std::filesystem::path(filePath).parent_path().string();
    std::unordered_map<std::string, TexturePtr> texCache;

    const cgltf_scene* scene = data->scene;
    if (!scene && data->scenes_count > 0)
        scene = &data->scenes[0];

    if (!scene) {
        std::cerr << "[Warning] GLTF: No scenes found in: " << filePath << "\n";
        return {};
    }

    // Iterative DFS traversal with accumulated parent world transform
    struct NodeEntry {
        const cgltf_node* node;
        glm::mat4 parentWorld;
    };

    std::vector<NodeEntry> stack;
    stack.reserve(64);

    for (cgltf_size ri = 0; ri < scene->nodes_count; ++ri) {
        stack.push_back({scene->nodes[ri], glm::mat4(1.0f)});
    }

    int visitedNodes = 0;
    const int totalNodes = static_cast<int>(std::max<cgltf_size>(1, data->nodes_count));

    while (!stack.empty()) {
        if (task) {
            if (task->isCancelled()) {
                return {};
            }
            if ((visitedNodes & 15) == 0) {
                task->setStage("Loading glTF meshes & textures");
                task->setItemCounts(visitedNodes, totalNodes);
            }
        }
        ++visitedNodes;
        auto [node, parentWorld] = stack.back();
        stack.pop_back();

        if (!node)
            continue;

        // Build local matrix
        glm::mat4 localMatrix(1.0f);
        if (node->has_matrix) {
            std::memcpy(&localMatrix[0][0], node->matrix, sizeof(float) * 16);
        } else {
            glm::vec3 t(0.0f), s(1.0f);
            glm::quat r(1.0f, 0.0f, 0.0f, 0.0f);

            if (node->has_translation)
                t = glm::vec3(node->translation[0], node->translation[1], node->translation[2]);
            if (node->has_rotation)
                r = glm::quat(node->rotation[3], node->rotation[0], node->rotation[1], node->rotation[2]);
            if (node->has_scale)
                s = glm::vec3(node->scale[0], node->scale[1], node->scale[2]);

            localMatrix = glm::translate(glm::mat4(1.0f), t) * glm::mat4_cast(r) * glm::scale(glm::mat4(1.0f), s);
        }

        const glm::mat4 worldMatrix = parentWorld * localMatrix;

        // Push children first (reversed so left-to-right traversal order is preserved)
        for (cgltf_size ci = node->children_count; ci > 0; --ci) {
            stack.push_back({node->children[ci - 1], worldMatrix});
        }

        // Decompose TRS shared for mesh and light
        const glm::vec3 worldPos = glm::vec3(worldMatrix[3]);

        const glm::vec3 col0 = glm::vec3(worldMatrix[0]);
        const glm::vec3 col1 = glm::vec3(worldMatrix[1]);
        const glm::vec3 col2 = glm::vec3(worldMatrix[2]);

        glm::vec3 worldScale = glm::vec3(glm::length(col0), glm::length(col1), glm::length(col2));

        glm::quat worldRot(1.0f, 0.0f, 0.0f, 0.0f);
        if (worldScale.x > 1.0e-6f && worldScale.y > 1.0e-6f && worldScale.z > 1.0e-6f) {
            glm::mat3 rotMat(col0 / worldScale.x, col1 / worldScale.y, col2 / worldScale.z);
            if (glm::determinant(rotMat) < 0.0f) {
                worldScale.x = -worldScale.x;
                rotMat[0] = -rotMat[0];
            }
            worldRot = glm::normalize(glm::quat_cast(rotMat));
        }

        // ------------------------------------------------------------
        // Light Parsing (KHR_lights_punctual)
        // ------------------------------------------------------------
        if (node->light) {
            const cgltf_light* lightData = node->light;
            const glm::vec3 color(lightData->color[0], lightData->color[1], lightData->color[2]);
            const float intensity = lightData->intensity;

            if (lightData->type == cgltf_light_type_directional) {
                auto dirLight = std::make_shared<DirLight>();
                dirLight->position = worldPos;
                dirLight->rotation = worldRot;
                dirLight->color = color;
                dirLight->diffuse = color;
                dirLight->intensity = intensity;

                result.lights.push_back(std::move(dirLight));
            } else if (lightData->type == cgltf_light_type_point) {
                auto pointLight = std::make_shared<PbrPointLight>(worldPos, color, intensity);
                pointLight->rotation = worldRot;

                result.lights.push_back(std::move(pointLight));
            }
        }

        // ------------------------------------------------------------
        // Mesh Parsing
        // ------------------------------------------------------------
        if (node->mesh) {
            const cgltf_mesh& gltfMesh = *node->mesh;
            auto model = std::make_shared<Model>();

            for (cgltf_size pi = 0; pi < gltfMesh.primitives_count; ++pi) {
                if (gltfMesh.primitives[pi].type != cgltf_primitive_type_triangles)
                    continue;
                auto mesh = cgltfPrimitiveToMesh(gltfMesh.primitives[pi], task);
                if (!mesh)
                    return {};

                auto material = cgltfMakeMaterial(gltfMesh.primitives[pi].material, gltfDir, texCache, pbrShader, task);
                model->subMeshes.emplace_back(std::move(mesh), std::move(material));
            }

            if (!model->subMeshes.empty()) {
                model->calculateBounds();

                auto obj = std::make_shared<Object>(std::move(model));
                obj->position = worldPos;
                obj->scale = worldScale;
                obj->rotation = worldRot;

                if (node->name)
                    obj->setName(node->name);

                result.objects.push_back(std::move(obj));
            }
        }
    }

    if (result.objects.empty() && result.lights.empty())
        std::cerr << "[Warning] GLTF: No mesh nodes or lights found in scene: " << filePath << "\n";

    return result;
}

GLTFParseResult loadSceneGLTF(const std::string& filePath, std::shared_ptr<Shader> pbrShader) {
    return loadSceneGLTFImpl(filePath, std::move(pbrShader), nullptr);
}

GLTFParseResult loadSceneGLTFAsync(const std::string& filePath, std::shared_ptr<Shader> pbrShader, LoadingTask& task) {
    return loadSceneGLTFImpl(filePath, std::move(pbrShader), &task);
}

} // namespace knot
