#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

#include <knot/audio.h>
#include <knot/engine.h>
#include <knot/error.h>
#include <knot/manager.h>
#include <knot/scene.h>
#include <knot/window.h>

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
} // namespace

int main() {
    using namespace knot;

    try {
        ObjectManager objects;
        const auto object = objects.registerObject(nullptr);
        require(!object, "registerObject(nullptr) should fail");
        require(object.error().code == ErrorCode::InvalidArgument, "registerObject(nullptr) should return InvalidArgument");

        const auto negIdObject = objects.registerObject(std::make_shared<Object>(), -2);
        require(!negIdObject, "registerObject with negative id should fail");
        require(negIdObject.error().code == ErrorCode::InvalidArgument, "registerObject with negative id should return InvalidArgument");

        const auto firstObject = objects.registerObject(std::make_shared<Object>(), 42);
        require(firstObject && *firstObject == 42, "registerObject with explicit id 42 should succeed");

        const auto duplicateObject = objects.registerObject(std::make_shared<Object>(), 42);
        require(!duplicateObject, "registerObject with duplicate id should fail");
        require(duplicateObject.error().code == ErrorCode::AlreadyExists, "registerObject with duplicate id should return AlreadyExists");

        LightManager lights;
        const auto light = lights.registerLight(nullptr);
        require(!light, "registerLight(nullptr) should fail");
        require(light.error().code == ErrorCode::InvalidArgument, "registerLight(nullptr) should return InvalidArgument");

        const auto shader = ShaderManager::get().createShader(nullptr, "tests.null_shader");
        require(!shader, "createShader(nullptr) should fail");
        require(shader.error().code == ErrorCode::InvalidArgument, "createShader(nullptr) should return InvalidArgument");

        Scene scene;
        const auto seno = scene.loadSeno("tests/does-not-exist.seno");
        require(!seno, "loadSeno missing file should fail");
        require(seno.error().code == ErrorCode::ResourceLoadFailed, "loadSeno missing file should return ResourceLoadFailed");
        require(!seno.error().message.empty(), "loadSeno missing file should include error message");

        const auto badProbe = scene.setReflectionProbe({0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, {-1.0f, -1.0f, -1.0f}, 128);
        require(!badProbe, "setReflectionProbe inverted bounds should fail");
        require(badProbe.error().code == ErrorCode::InvalidArgument, "setReflectionProbe inverted bounds should return InvalidArgument");

        const auto badProbeRes = scene.setReflectionProbe({0.0f, 0.0f, 0.0f}, {-1.0f, -1.0f, -1.0f}, {1.0f, 1.0f, 1.0f}, 100);
        require(!badProbeRes, "setReflectionProbe non-power-of-two resolution should fail");
        require(badProbeRes.error().code == ErrorCode::InvalidArgument,
                "setReflectionProbe non-power-of-two resolution should return InvalidArgument");

        const auto audioPlay = Audio::get().play("clip", "sfx");
        require(!audioPlay, "Audio::play before init should fail");
        require(audioPlay.error().code == ErrorCode::NotInitialized, "Audio::play before init should return NotInitialized");

        const auto audioEnv = Audio::get().setEnvironment(AudioEnvironment{});
        require(!audioEnv, "Audio::setEnvironment before init should fail");
        require(audioEnv.error().code == ErrorCode::NotInitialized, "Audio::setEnvironment before init should return NotInitialized");

        Window window;
        const auto windowActive = window.active();
        require(!windowActive, "Window::active before init should fail");
        require(windowActive.error().code == ErrorCode::NotInitialized, "Window::active before init should return NotInitialized");

        Engine engine;
        const auto engineRun = engine.run();
        require(!engineRun, "Engine::run before init should fail");
        require(engineRun.error().code == ErrorCode::NotInitialized, "Engine::run before init should return NotInitialized");

        const Error error = make_error(ErrorCode::NotInitialized, "not ready");
        require(error.code == ErrorCode::NotInitialized, "make_error code mismatch");
        require(error.message == "not ready", "make_error message mismatch");

        require(VoidResult{}.exitCode() == 0, "VoidResult success exitCode should be 0");
        require(engineRun.exitCode() == 1, "Engine::run error exitCode should be 1");
        require(VoidResult(std::unexpected(make_error(ErrorCode::InternalError, "boom"))).exitCode() == 1, "VoidResult failure exitCode should be 1");
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }

    return 0;
}
