// SPDX-License-Identifier: Apache-2.0

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <cassert>
#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <knot/resources.h>
#include <knot/manager.h>
#include <knot/utility/mesh_helper.h>

namespace {
bool testObjIndices(const std::shared_ptr<knot::Shader>& shader) {
    namespace fs = std::filesystem;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto directory = fs::temp_directory_path() / ("knot-obj-indices-" + std::to_string(stamp));
    if (!fs::create_directory(directory)) {
        std::cerr << "[FAIL] Could not create OBJ test directory\n";
        return false;
    }

    const auto path = directory / "triangle.obj";
    struct TestCase {
        const char* face;
        bool valid;
    };
    const TestCase cases[] = {
        {"1 2 3", true},             // UV and normal omitted
        {"-3//1 -2//1 -1//1", true}, // relative positions, UV omitted
        {"1/1/1 2/1/1 3/1/1", true}, // last available element of each attribute
        {"1 2 4", false},            // position out of range
        {"1/1 2/1 3/2", false},      // UV out of range
        {"1//1 2//1 3//2", false},   // normal out of range
    };

    bool passed = true;
    for (const auto& test : cases) {
        std::ofstream out(path);
        out << "v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvn 0 0 1\nf " << test.face << '\n';
        out.close();
        if (!out) {
            std::cerr << "[FAIL] Could not write OBJ test fixture\n";
            passed = false;
            break;
        }

        const auto mesh = knot::loadModelOBJ(path.string());
        const auto model = knot::loadModelOBJWithMTL(path.string(), shader);
        if ((mesh != nullptr) != test.valid || (model != nullptr) != test.valid) {
            std::cerr << "[FAIL] Unexpected OBJ loader result for face " << test.face << '\n';
            passed = false;
        }
    }
    fs::remove(path);
    fs::remove(directory);
    return passed;
}
} // namespace

int main() {
    if (!glfwInit()) {
        std::cerr << "Failed to init GLFW\n";
        return 1;
    }

    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    GLFWwindow* window = glfwCreateWindow(640, 480, "SubMesh Test", nullptr, nullptr);
    if (!window) {
        std::cerr << "Failed to create window\n";
        glfwTerminate();
        return 1;
    }

    glfwMakeContextCurrent(window);

    if (!gladLoadGL(glfwGetProcAddress)) {
        std::cerr << "Failed to init GLAD\n";
        glfwDestroyWindow(window);
        glfwTerminate();
        return 1;
    }

    auto shaderSource = std::make_shared<knot::ShaderSource>(knot::AlphaShader::GetSource());
    auto shaderResult = knot::ShaderManager::get().createShader(shaderSource, "demo.test_submesh");
    if (!shaderResult) {
        std::cerr << "[FAIL] shader creation: " << shaderResult.error().message << "\n";
        return 1;
    }
    auto shader = *shaderResult;

    if (!testObjIndices(shader))
        return 1;

    // 1. multi-submesh test
    std::string objPath = knot::getSourceRoot() + "assets/test_submesh.obj";
    auto model = knot::loadModelOBJWithMTL(objPath, shader);

    if (!model) {
        std::cerr << "[FAIL] model is nullptr!\n";
        return 1;
    }

    std::cout << "[INFO] Loaded model successfully!\n";
    std::cout << "[INFO] subMeshes count: " << model->subMeshes.size() << "\n";
    std::cout << "[INFO] boundsCenter: (" << model->boundsCenter.x << ", " << model->boundsCenter.y << ", " << model->boundsCenter.z << ")\n";
    std::cout << "[INFO] boundsRadius: " << model->boundsRadius << "\n";

    if (model->subMeshes.size() != 2) {
        std::cerr << "[FAIL] Expected 2 submeshes, got " << model->subMeshes.size() << "\n";
        return 1;
    }

    for (size_t i = 0; i < model->subMeshes.size(); ++i) {
        const auto& sm = model->subMeshes[i];
        if (!sm.mesh) {
            std::cerr << "[FAIL] subMesh[" << i << "].mesh is nullptr!\n";
            return 1;
        }
        if (!sm.material) {
            std::cerr << "[FAIL] subMesh[" << i << "].material is nullptr!\n";
            return 1;
        }
        std::cout << "[INFO] subMesh[" << i << "] vertexCount=" << sm.mesh->vertices.size() << ", indexCount=" << sm.mesh->indexCount << "\n";

        auto pbrMat = std::dynamic_pointer_cast<knot::PbrMaterial>(sm.material);
        if (pbrMat) {
            std::cout << "[INFO] subMesh[" << i << "] baseAlbedo=(" << pbrMat->baseAlbedo.r << ", " << pbrMat->baseAlbedo.g << ", "
                      << pbrMat->baseAlbedo.b << ")\n";
        }
    }

    // 2. single-submesh test with Untitled.obj
    std::string untitledPath = knot::getSourceRoot() + "assets/Untitled.obj";
    auto untitledModel = knot::loadModelOBJWithMTL(untitledPath, shader);
    if (!untitledModel) {
        std::cerr << "[FAIL] Untitled.obj model is nullptr!\n";
        return 1;
    }
    std::cout << "[INFO] Untitled.obj subMeshes count: " << untitledModel->subMeshes.size() << "\n";

    // 3. runtime material modification test
    auto testObj = std::make_shared<knot::Object>(model);
    assert(testObj->getMaterial(0) != nullptr);
    assert(testObj->getMaterial(1) != nullptr);
    assert(testObj->getMaterial(999) == nullptr);

    auto pbr0 = std::dynamic_pointer_cast<knot::PbrMaterial>(testObj->getMaterial(0));
    assert(pbr0 != nullptr);
    pbr0->setAlbedoColor(glm::vec3(0.5f, 0.5f, 0.5f));
    assert(pbr0->baseAlbedo == glm::vec3(0.5f, 0.5f, 0.5f));

    // The shader samples the fallback texture, not baseAlbedo, so check the texel changed too.
    unsigned char texel[4] = {};
    glBindTexture(GL_TEXTURE_2D, pbr0->albedoMap);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, texel);
    assert(texel[0] == 127 && texel[1] == 127 && texel[2] == 127);

    auto newMat = std::make_shared<knot::AlphaMaterial>(shader, glm::vec3(0.0f, 1.0f, 0.0f));
    bool replaced = testObj->setMaterial(newMat, 1);
    assert(replaced);
    assert(testObj->getMaterial(1) == newMat);

    std::cout << "[INFO] Runtime material replacement and property modification API passed!\n";

    glfwDestroyWindow(window);
    glfwTerminate();
    std::cout << "[SUCCESS] All submesh checks passed!\n";
    return 0;
}
