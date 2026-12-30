// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#pragma once

#ifndef GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_NONE
#endif
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

namespace knot::gui {

/**
 * @brief Lightweight RAII wrapper integrating Dear ImGui into a knot::Engine render loop.
 *
 * Call init() after Engine::init(), then bracket your ImGui widget calls with
 * beginFrame() / endFrame() inside Engine::setRenderLoopCallback().
 */
class ImGuiLayer {
public:
    ImGuiLayer() = default;
    ~ImGuiLayer() {
        shutdown();
    }

    ImGuiLayer(const ImGuiLayer&) = delete;
    ImGuiLayer& operator=(const ImGuiLayer&) = delete;

    bool init(GLFWwindow* window, const char* glslVersion = "#version 430 core") {
        if (initialized || window == nullptr) {
            return initialized;
        }

        IMGUI_CHECKVERSION();
        context = ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

        ImGui::StyleColorsDark();
        ImGuiStyle& style = ImGui::GetStyle();
        style.WindowRounding = 6.0f;
        style.FrameRounding = 4.0f;
        style.GrabRounding = 4.0f;
        style.Alpha = 0.94f;

        // install_callbacks=true chains onto knot::Window's existing GLFW callbacks.
        if (!ImGui_ImplGlfw_InitForOpenGL(window, true)) {
            ImGui::DestroyContext(context);
            context = nullptr;
            return false;
        }
        if (!ImGui_ImplOpenGL3_Init(glslVersion)) {
            ImGui_ImplGlfw_Shutdown();
            ImGui::DestroyContext(context);
            context = nullptr;
            return false;
        }

        initialized = true;
        return true;
    }

    void beginFrame() {
        if (!initialized) {
            return;
        }
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
    }

    void endFrame() {
        if (!initialized) {
            return;
        }
        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    }

    bool wantsCaptureMouse() const {
        return initialized && ImGui::GetIO().WantCaptureMouse;
    }

    bool wantsCaptureKeyboard() const {
        return initialized && ImGui::GetIO().WantCaptureKeyboard;
    }

    void shutdown() {
        if (!initialized) {
            return;
        }
        // Only tear down GL/GLFW backends if the context is still alive
        // (Engine::run() calls Engine::shutdown() -> glfwTerminate() before returning).
        if (glfwGetCurrentContext() != nullptr) {
            ImGui_ImplOpenGL3_Shutdown();
            ImGui_ImplGlfw_Shutdown();
        }
        if (context != nullptr) {
            ImGui::DestroyContext(context);
            context = nullptr;
        }
        initialized = false;
    }

private:
    ImGuiContext* context = nullptr;
    bool initialized = false;
};

} // namespace knot::gui
