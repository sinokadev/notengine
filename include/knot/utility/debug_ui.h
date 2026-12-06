#pragma once

#include <array>
#include <string_view>

#include <GLFW/glfw3.h>

namespace knot::utility {
/**
 * @brief Draws ASCII text in framebuffer pixels using the debug UI renderer.
 *
 * Coordinates use the viewport's top-left as (0, 0). Each glyph occupies
 * 8x16 pixels and advances the cursor by 8 pixels. Newlines move down 16
 * pixels. Call after setting the desired viewport.
 *
 * @param x Horizontal pixel coordinate from the viewport's left edge.
 * @param y Vertical pixel coordinate from the viewport's top edge.
 * @param text ASCII text to draw. Unsupported characters render as '?'.
 * @param color RGBA text color, defaulting to opaque white.
 */
void drawText(int x, int y, std::string_view text, const std::array<float, 4>& color = {1.f, 1.f, 1.f, 1.f});

/**
 * @brief Draws a text button and returns true once when it is clicked.
 *
 * The button is rendered as [label] using the 8x16 font. Coordinates are
 * framebuffer pixels relative to the viewport, matching drawText().
 */
bool drawButton(GLFWwindow* window, int x, int y, std::string_view label);

/**
 * @brief Draws and updates an ASCII slider.
 *
 * The bar is quantized to 8-pixel font cells. Drag with the left mouse button
 * to update value, which is clamped to [minimum, maximum].
 */
bool drawSlider(GLFWwindow* window, int x, int y, int width, float& value, float minimum, float maximum);

} // namespace knot::utility
