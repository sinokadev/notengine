// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <iostream>

#include <knot/state.h>
#include <knot/window.h>

namespace {
const char* scanCodeName(knot::ScanCode key) {
    switch (key) {
    case knot::ScanCode::A:
        return "A";
    case knot::ScanCode::B:
        return "B";
    case knot::ScanCode::C:
        return "C";
    case knot::ScanCode::D:
        return "D";
    case knot::ScanCode::E:
        return "E";
    case knot::ScanCode::F:
        return "F";
    case knot::ScanCode::G:
        return "G";
    case knot::ScanCode::H:
        return "H";
    case knot::ScanCode::I:
        return "I";
    case knot::ScanCode::J:
        return "J";
    case knot::ScanCode::K:
        return "K";
    case knot::ScanCode::L:
        return "L";
    case knot::ScanCode::M:
        return "M";
    case knot::ScanCode::N:
        return "N";
    case knot::ScanCode::O:
        return "O";
    case knot::ScanCode::P:
        return "P";
    case knot::ScanCode::Q:
        return "Q";
    case knot::ScanCode::R:
        return "R";
    case knot::ScanCode::S:
        return "S";
    case knot::ScanCode::T:
        return "T";
    case knot::ScanCode::U:
        return "U";
    case knot::ScanCode::V:
        return "V";
    case knot::ScanCode::W:
        return "W";
    case knot::ScanCode::X:
        return "X";
    case knot::ScanCode::Y:
        return "Y";
    case knot::ScanCode::Z:
        return "Z";
    case knot::ScanCode::SEMICOLON:
        return ";";
    default:
        return "OTHER";
    }
}
} // namespace

int main() {
    knot::runtime_settings.is_colemak = true;

    knot::Window window;
    auto initResult = window.init(480, 160, "Colemak Input Check");
    if (!initResult) {
        std::cerr << initResult.error().message << std::endl;
        return 1;
    }

    auto activeResult = window.active();
    if (!activeResult) {
        std::cerr << activeResult.error().message << std::endl;
        return 1;
    }

    std::cout << "PRESS ANY KEY!" << std::endl;

    window.setKeyInputCallback([&window](knot::ScanCode key, knot::KeyState action) {
        if (action == knot::KeyState::PRESS) {
            std::cout << "Received: " << scanCodeName(key) << std::endl;
            if (key == knot::ScanCode::ESCAPE) {
                glfwSetWindowShouldClose(window.getHandle(), GLFW_TRUE);
            }
        }
    });

    while (!window.isClose()) {
        window.loop();
    }

    return 0;
}
