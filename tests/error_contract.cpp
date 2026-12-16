#include <cassert>
#include <memory>
#include <string>

#include <knot/audio.h>
#include <knot/engine.h>
#include <knot/error.h>
#include <knot/manager.h>
#include <knot/scene.h>
#include <knot/window.h>

int main() {
    using namespace knot;

    ObjectManager objects;
    const auto object = objects.registerObject(nullptr);
    assert(!object);
    assert(object.error().code == ErrorCode::InvalidArgument);

    const auto negIdObject = objects.registerObject(std::make_shared<Object>(), -2);
    assert(!negIdObject);
    assert(negIdObject.error().code == ErrorCode::InvalidArgument);

    const auto firstObject = objects.registerObject(std::make_shared<Object>(), 42);
    assert(firstObject && *firstObject == 42);

    const auto duplicateObject = objects.registerObject(std::make_shared<Object>(), 42);
    assert(!duplicateObject);
    assert(duplicateObject.error().code == ErrorCode::AlreadyExists);

    LightManager lights;
    const auto light = lights.registerLight(nullptr);
    assert(!light);
    assert(light.error().code == ErrorCode::InvalidArgument);

    const auto shader = ShaderManager::get().createShader(nullptr, "tests.null_shader");
    assert(!shader);
    assert(shader.error().code == ErrorCode::InvalidArgument);

    Scene scene;
    const auto seno = scene.loadSeno("tests/does-not-exist.seno");
    assert(!seno);
    assert(seno.error().code == ErrorCode::ResourceLoadFailed);
    assert(!seno.error().message.empty());

    const auto badProbe = scene.setReflectionProbe({0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, {-1.0f, -1.0f, -1.0f}, 128);
    assert(!badProbe);
    assert(badProbe.error().code == ErrorCode::InvalidArgument);

    const auto badProbeRes = scene.setReflectionProbe({0.0f, 0.0f, 0.0f}, {-1.0f, -1.0f, -1.0f}, {1.0f, 1.0f, 1.0f}, 100);
    assert(!badProbeRes);
    assert(badProbeRes.error().code == ErrorCode::InvalidArgument);

    const auto audioPlay = Audio::get().play("clip", "sfx");
    assert(!audioPlay);
    assert(audioPlay.error().code == ErrorCode::NotInitialized);

    const auto audioEnv = Audio::get().setEnvironment(AudioEnvironment{});
    assert(!audioEnv);
    assert(audioEnv.error().code == ErrorCode::NotInitialized);

    Window window;
    const auto windowActive = window.active();
    assert(!windowActive);
    assert(windowActive.error().code == ErrorCode::NotInitialized);

    Engine engine;
    const auto engineRun = engine.run();
    assert(!engineRun);
    assert(engineRun.error().code == ErrorCode::NotInitialized);

    const Error error = make_error(ErrorCode::NotInitialized, "not ready");
    assert(error.code == ErrorCode::NotInitialized);
    assert(error.message == "not ready");

    return 0;
}
