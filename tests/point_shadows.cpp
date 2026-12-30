// SPDX-License-Identifier: Apache-2.0

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <knot/renderer.h>
#include <knot/utility/mesh_helper.h>

#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

unsigned int addCaster(knot::Scene& scene, float x) {
    auto material = std::make_shared<knot::AlphaMaterial>(knot::ShaderManager::get().getShader("alphaShader"), glm::vec3(1.0f));
    auto object = std::make_shared<knot::Object>(knot::createCube(), material);
    object->position.x = x;

    auto light = std::make_shared<knot::PbrPointLight>(glm::vec3(x, 0.0f, 2.0f));
    light->radius = 3.0f;
    auto lightResult = scene.getLightManager().registerLight(light);
    require(static_cast<bool>(lightResult), "Failed to register point light");
    auto result = scene.getObjectManager().registerObject(object);
    return result ? *result : 0;
}

GLuint renderFrame(knot::Scene& scene) {
    auto& renderer = knot::Renderer::get();
    renderer.beginFrame(64, 64);
    GLuint query = 0;
    glGenQueries(1, &query);
    glBeginQuery(GL_PRIMITIVES_GENERATED, query);
    const auto renderResult = renderer.renderScene(scene, 1.0f);
    glEndQuery(GL_PRIMITIVES_GENERATED);
    GLuint primitives = 0;
    glGetQueryObjectuiv(query, GL_QUERY_RESULT, &primitives);
    glDeleteQueries(1, &query);
    require(static_cast<bool>(renderResult) && glGetError() == GL_NO_ERROR, "Shadow frame failed");
    return primitives;
}

void runTests() {
    knot::runtime_settings.shadow = true;
    knot::runtime_settings.skymap = false;
    knot::runtime_settings.ssao = false;
    auto camera = std::make_shared<knot::PerspectiveCamera>(glm::vec3(0.0f, 0.0f, 12.0f));

    // Prepare the next scene before releasing any models so their addresses cannot be reused.
    knot::Scene next;
    next.setCamera(camera);
    addCaster(next, 3.0f);
    GLuint survivingFrame = 0;
    {
        knot::Scene scene;
        scene.setCamera(camera);
        // Each light sees only its own cube. The second light must still draw after removal.
        const auto removed = addCaster(scene, -3.0f);
        addCaster(scene, 3.0f);
        const auto both = renderFrame(scene);

        auto& objects = scene.getObjectManager();
        {
            const auto* object = objects.getObject(removed);
            require(object && object->model, "Missing shadow caster");
            std::weak_ptr<knot::Model> model = object->model;
            require(objects.removeObject(removed) && model.expired(), "Removed model still owned");
        }
        // Run with AddressSanitizer to catch stale model reads during the following passes.
        survivingFrame = renderFrame(scene);
        require(survivingFrame < both, "Removed caster was still drawn");
    }

    const auto nextFirst = renderFrame(next);
    require(nextFirst > survivingFrame, "Cached surviving light should skip redraw before scene switch");
    // Second identical frame on the same scene should reuse the cached point shadow map.
    const auto nextCached = renderFrame(next);
    require(nextCached < nextFirst, "Static point shadow map was not cached");
    // Moving the caster must dirty Transform and trigger a point shadow redraw.
    for (const auto& object : next.getObjectManager().getObjects()) {
        if (object) {
            object->position.y += 0.5f;
        }
    }
    const auto nextMoved = renderFrame(next);
    require(nextMoved == nextFirst, "Moving a caster did not invalidate the point shadow cache");
    next.getLightManager().clear();
    require(renderFrame(next) < nextFirst, "Point shadow pass did not draw the surviving caster");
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
    auto* window = glfwCreateWindow(64, 64, "Point shadow test", nullptr, nullptr);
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
        std::cout << "[PASS] Point shadows after object removal and scene replacement\n";
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        result = 1;
    }
    renderer.shutdown();
    glfwDestroyWindow(window);
    glfwTerminate();
    return result;
}
