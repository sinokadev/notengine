// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <cmath>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <knot/renderer.h>
#include <knot/state.h>
#include <knot/texture.h>
#include <knot/utility/mesh_helper.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void runTests() {
    auto& renderer = knot::Renderer::get();
    knot::runtime_settings.auto_exposure = false;
    knot::runtime_settings.exposure = 1.0f;
    knot::runtime_settings.shadow = false;
    knot::runtime_settings.ssao = false;
    knot::runtime_settings.ssgi = false;
    knot::runtime_settings.ssr = false;
    knot::runtime_settings.skymap = false;

    const std::filesystem::path tempDir = std::filesystem::temp_directory_path() / "knot_render_to_texture_test";
    std::filesystem::remove_all(tempDir);

    // Build a simple scene with a bright red plane filling the camera view.
    knot::Scene scene;
    auto camera = std::make_shared<knot::PerspectiveCamera>(glm::vec3(0.0f, 0.0f, 2.0f));
    scene.setCamera(camera);
    auto material = std::make_shared<knot::AlphaMaterial>(knot::ShaderManager::get().getShader("alphaShader"), glm::vec3(1.0f, 0.0f, 0.0f));
    auto plane = std::make_shared<knot::Object>(knot::createPlane(20.0f, 20.0f), material);
    require(static_cast<bool>(scene.getObjectManager().registerObject(plane)), "register plane failed");

    // Validation checks for renderToTexture.
    require(!renderer.renderToTexture(scene, nullptr), "null target should fail");

    knot::TextureDesc depthDesc;
    depthDesc.width = 16;
    depthDesc.height = 16;
    depthDesc.format = knot::TextureFormat::Depth24;
    depthDesc.generateMipmaps = false;
    depthDesc.minFilter = knot::TextureFilter::Nearest;
    depthDesc.magFilter = knot::TextureFilter::Nearest;
    auto depthTex = knot::Texture::createEmpty(depthDesc);
    require(depthTex && depthTex->isValid(), "depth texture creation failed");
    require(!renderer.renderToTexture(scene, depthTex), "depth target should fail for renderToTexture");

    knot::TextureDesc cubeDesc;
    cubeDesc.type = knot::TextureType::TextureCube;
    cubeDesc.width = 8;
    cubeDesc.height = 8;
    cubeDesc.format = knot::TextureFormat::RGBA8;
    cubeDesc.generateMipmaps = false;
    auto cubeTex = knot::Texture::createEmpty(cubeDesc);
    require(cubeTex && cubeTex->isValid(), "cube texture creation failed");
    require(!renderer.renderToTexture(scene, cubeTex), "cubemap target should fail for renderToTexture");

    // Validation checks for saveToFile.
    require(!cubeTex->saveToFile((tempDir / "cube.png").string()), "cubemap saveToFile should fail");
    require(!depthTex->saveToFile((tempDir / "depth.xyz").string()), "unsupported extension should fail");
    require(!depthTex->saveToFile(""), "empty path should fail");

    // Validation checks for readFramebufferToTexture.
    require(!renderer.readFramebufferToTexture(nullptr), "null target should fail for readFramebufferToTexture");
    require(!renderer.readFramebufferToTexture(depthTex), "depth target should fail for readFramebufferToTexture");
    require(!renderer.readFramebufferToTexture(cubeTex), "cubemap target should fail for readFramebufferToTexture");

    // Render scene into the default framebuffer and read it back into a matching texture.
    renderer.beginFrame(64, 64, 0.016f);
    require(static_cast<bool>(renderer.renderScene(scene, 1.0f)), "renderScene to default framebuffer failed");

    knot::TextureDesc mismatchDesc;
    mismatchDesc.width = 32;
    mismatchDesc.height = 32;
    mismatchDesc.format = knot::TextureFormat::RGBA8;
    mismatchDesc.generateMipmaps = false;
    auto mismatchTex = knot::Texture::createEmpty(mismatchDesc);
    require(mismatchTex && mismatchTex->isValid(), "mismatch texture creation failed");
    require(!renderer.readFramebufferToTexture(mismatchTex), "dimension mismatch should fail for readFramebufferToTexture");

    knot::TextureDesc readbackDesc;
    readbackDesc.width = 64;
    readbackDesc.height = 64;
    readbackDesc.format = knot::TextureFormat::RGBA8;
    readbackDesc.generateMipmaps = false;
    readbackDesc.minFilter = knot::TextureFilter::Linear;
    readbackDesc.magFilter = knot::TextureFilter::Linear;
    auto readbackTex = knot::Texture::createEmpty(readbackDesc);
    require(readbackTex && readbackTex->isValid(), "readback texture creation failed");
    require(static_cast<bool>(renderer.readFramebufferToTexture(readbackTex)), "readFramebufferToTexture RGBA8 failed");
    require(glGetError() == GL_NO_ERROR, "GL error after readFramebufferToTexture");

    // Render scene into an RGBA8 texture at a different resolution than the window.
    renderer.beginFrame(64, 64, 0.016f);
    knot::TextureDesc targetDesc;
    targetDesc.width = 128;
    targetDesc.height = 96;
    targetDesc.format = knot::TextureFormat::RGBA8;
    targetDesc.generateMipmaps = true;
    targetDesc.minFilter = knot::TextureFilter::LinearMipmapLinear;
    targetDesc.magFilter = knot::TextureFilter::Linear;
    auto target = knot::Texture::createEmpty(targetDesc);
    require(target && target->isValid(), "RGBA8 target creation failed");

    GLint viewportBefore[4] = {};
    glGetIntegerv(GL_VIEWPORT, viewportBefore);

    const auto renderRes = renderer.renderToTexture(scene, target);
    require(static_cast<bool>(renderRes), "renderToTexture RGBA8 failed");
    require(glGetError() == GL_NO_ERROR, "GL error after renderToTexture RGBA8");

    GLint viewportAfter[4] = {};
    glGetIntegerv(GL_VIEWPORT, viewportAfter);
    require(viewportBefore[0] == viewportAfter[0] && viewportBefore[1] == viewportAfter[1] && viewportBefore[2] == viewportAfter[2] &&
                viewportBefore[3] == viewportAfter[3],
            "renderToTexture should restore viewport");

    // Export RGBA8 texture to all LDR formats.
    const std::string pngPath = (tempDir / "nested" / "out.png").string();
    const std::string jpgPath = (tempDir / "out.jpg").string();
    const std::string bmpPath = (tempDir / "out.bmp").string();
    const std::string tgaPath = (tempDir / "out.tga").string();
    require(static_cast<bool>(target->saveToFile(pngPath)), "saveToFile .png failed");
    require(static_cast<bool>(target->saveToFile(jpgPath)), "saveToFile .jpg failed");
    require(static_cast<bool>(target->saveToFile(bmpPath)), "saveToFile .bmp failed");
    require(static_cast<bool>(target->saveToFile(tgaPath)), "saveToFile .tga failed");

    for (const auto& p : {pngPath, jpgPath, bmpPath, tgaPath}) {
        require(std::filesystem::exists(p) && std::filesystem::file_size(p) > 0, "exported LDR file missing or empty");
    }

    // Verify rendered pixel content is predominantly red by reloading the PNG.
    auto reloaded = knot::Texture::fromFile(pngPath, false);
    require(reloaded && reloaded->isValid() && !reloaded->isFallback(), "failed to reload exported PNG");
    require(reloaded->getWidth() == 128 && reloaded->getHeight() == 96, "reloaded PNG dimensions mismatch");

    std::vector<unsigned char> pixels(128u * 96u * 4u);
    glBindTexture(GL_TEXTURE_2D, reloaded->getNativeHandle());
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    const std::size_t centerIdx = (static_cast<std::size_t>(48) * 128u + 64u) * 4u;
    require(pixels[centerIdx + 0] > 180 && pixels[centerIdx + 1] < 80 && pixels[centerIdx + 2] < 80,
            "exported PNG center pixel should be predominantly red");

    // Render scene into an RGBA16F texture and export to HDR & EXR.
    knot::TextureDesc hdrDesc;
    hdrDesc.width = 64;
    hdrDesc.height = 64;
    hdrDesc.format = knot::TextureFormat::RGBA16F;
    hdrDesc.generateMipmaps = false;
    hdrDesc.minFilter = knot::TextureFilter::Linear;
    hdrDesc.magFilter = knot::TextureFilter::Linear;
    auto hdrTarget = knot::Texture::createEmpty(hdrDesc);
    require(hdrTarget && hdrTarget->isValid(), "RGBA16F target creation failed");
    require(static_cast<bool>(renderer.renderToTexture(scene, hdrTarget)), "renderToTexture RGBA16F failed");

    const std::string hdrPath = (tempDir / "out.hdr").string();
    const std::string exrPath = (tempDir / "out.exr").string();
    require(static_cast<bool>(hdrTarget->saveToFile(hdrPath)), "saveToFile .hdr failed");
    require(static_cast<bool>(hdrTarget->saveToFile(exrPath)), "saveToFile .exr failed");
    require(std::filesystem::exists(hdrPath) && std::filesystem::file_size(hdrPath) > 0, "exported HDR missing or empty");
    require(std::filesystem::exists(exrPath) && std::filesystem::file_size(exrPath) > 0, "exported EXR missing or empty");

    std::filesystem::remove_all(tempDir);
}

} // namespace

int main() {
    if (!glfwInit()) {
        std::cerr << "[FAIL] GLFW initialization failed\n";
        return 1;
    }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    auto* window = glfwCreateWindow(64, 64, "Render to texture test", nullptr, nullptr);
    if (!window) {
        std::cerr << "[FAIL] OpenGL 4.3 context creation failed\n";
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(window);
    int result = 0;
    auto& renderer = knot::Renderer::get();
    try {
        require(static_cast<bool>(renderer.init(glfwGetProcAddress)), "Renderer initialization failed");
        runTests();
        std::cout << "[PASS] Render to texture and texture file export tests\n";
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        result = 1;
    }
    renderer.shutdown();
    glfwDestroyWindow(window);
    glfwTerminate();
    return result;
}
