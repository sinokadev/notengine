// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

#include <knot/error.h>
#include <knot/scene.h>
#include <knot/utility/mesh_helper.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void testNullShaderAndMissingFile() {
    const auto nullResult = knot::loadSceneFBX("tests/does-not-exist.fbx", nullptr);
    require(nullResult.objects.empty() && nullResult.lights.empty(), "loadSceneFBX(nullptr) should return empty result");

    knot::Scene scene;
    const auto sceneResult = scene.loadFBX("tests/does-not-exist.fbx");
    require(!sceneResult, "Scene::loadFBX before ShaderManager::init should fail");
    require(sceneResult.error().code == knot::ErrorCode::NotInitialized, "Scene::loadFBX before ShaderManager::init should return NotInitialized");
}

void testInvalidFbxFile() {
    namespace fs = std::filesystem;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path tempPath = fs::temp_directory_path() / ("knot-invalid-fbx-" + std::to_string(stamp) + ".fbx");

    {
        std::ofstream out(tempPath, std::ios::binary);
        out << "not a valid fbx file";
    }

    // Passing a non-null shader exercises ufbx_load_file() failure handling without needing an OpenGL context.
    auto dummyShader = std::make_shared<knot::Shader>(nullptr, 0u);
    const auto result = knot::loadSceneFBX(tempPath.string(), dummyShader);

    std::error_code ec;
    fs::remove(tempPath, ec);

    require(result.objects.empty() && result.lights.empty(), "invalid FBX file should return empty result");
}

} // namespace

int main() {
    try {
        testNullShaderAndMissingFile();
        testInvalidFbxFile();
        std::cout << "[PASS] Experimental FBX loader error contract tests\n";
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
    return 0;
}
