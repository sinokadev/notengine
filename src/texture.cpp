#include <algorithm>
#include <cctype>
#include <cmath>
#include <exception>
#include <iostream>
#include <string>
#include <vector>

#include <ImfArray.h>
#include <ImfRgbaFile.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb/stb_image.h>

#include <glad/gl.h>
#include <glm/glm.hpp>

#include <knot/utility.h>

namespace knot {

unsigned int createSolidColorTexture(glm::vec3 color) {
    const auto toByte = [](float c) -> unsigned char {
        const float clamped = std::isfinite(c) ? glm::clamp(c, 0.0f, 1.0f) : 0.0f;
        return static_cast<unsigned char>(std::round(clamped * 255.0f));
    };
    unsigned char pixelData[] = {toByte(color.r), toByte(color.g), toByte(color.b), 255};

    return createTexture(pixelData, 1, 1, GL_RGBA);
}

namespace {
bool supportsAnisotropicFiltering() {
    static const bool supported = [] {
        GLint extensionCount = 0;
        glGetIntegerv(GL_NUM_EXTENSIONS, &extensionCount);
        for (GLint i = 0; i < extensionCount; ++i) {
            const auto* extension = glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i));
            if (extension && std::string(reinterpret_cast<const char*>(extension)) == "GL_EXT_texture_filter_anisotropic") {
                return true;
            }
        }
        return false;
    }();
    return supported;
}
} // namespace

unsigned int createTexture(unsigned char* data, int width, int height, GLenum format) {
    unsigned int textureID;
    glGenTextures(1, &textureID);

    GLint previousUnpackAlignment = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &previousUnpackAlignment);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    glBindTexture(GL_TEXTURE_2D, textureID);
    glTexImage2D(GL_TEXTURE_2D, 0, format, width, height, 0, format, GL_UNSIGNED_BYTE, data);
    glPixelStorei(GL_UNPACK_ALIGNMENT, previousUnpackAlignment);
    glGenerateMipmap(GL_TEXTURE_2D);
    if (supportsAnisotropicFiltering()) {
        float maxAniso = 1.0f;
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &maxAniso);
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, std::min(maxAniso, 8.0f));
    }

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    return textureID;
}

unsigned int loadTextureFromFile(const std::string& path) {
    int width, height, nrComponents;
    stbi_set_flip_vertically_on_load(true);
    unsigned char* data = stbi_load(path.c_str(), &width, &height, &nrComponents, 4);

    if (!data) {
        std::cout << "[Error] Texture failed to load at path: " << path << std::endl;
        return createSolidColorTexture(glm::vec3(1.0f, 0.0f, 1.0f));
    }

    unsigned int textureID = createTexture(data, width, height, GL_RGBA);

    stbi_image_free(data);
    return textureID;
}

namespace {
bool hasEXRExtension(const std::string& path) {
    if (path.size() < 4) {
        return false;
    }
    std::string ext = path.substr(path.size() - 4);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".exr";
}

unsigned int createHDRTexture2D(int width, int height, GLenum format, GLenum type, const void* data) {
    unsigned int textureID;
    glGenTextures(1, &textureID);
    glBindTexture(GL_TEXTURE_2D, textureID);

    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0, format, type, data);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    return textureID;
}

unsigned int loadEXRTexture(const std::string& path) {
    try {
        Imf::RgbaInputFile file(path.c_str());
        const Imath::Box2i dw = file.dataWindow();
        const int width = dw.max.x - dw.min.x + 1;
        const int height = dw.max.y - dw.min.y + 1;
        if (width <= 0 || height <= 0) {
            std::cout << "[Error] EXR Texture has invalid dimensions at path: " << path << std::endl;
            return 0;
        }

        Imf::Array2D<Imf::Rgba> pixels(height, width);
        const std::ptrdiff_t baseOffset =
            -static_cast<std::ptrdiff_t>(dw.min.x) - static_cast<std::ptrdiff_t>(dw.min.y) * static_cast<std::ptrdiff_t>(width);
        file.setFrameBuffer(&pixels[0][0] + baseOffset, 1, static_cast<std::size_t>(width));
        file.readPixels(dw.min.y, dw.max.y);

        // Flip vertically to match OpenGL's bottom-left origin (like stbi_set_flip_vertically_on_load).
        std::vector<Imf::Rgba> flipped(static_cast<size_t>(width) * static_cast<size_t>(height));
        for (int y = 0; y < height; ++y) {
            const Imf::Rgba* srcRow = pixels[height - 1 - y];
            std::copy(srcRow, srcRow + width, flipped.data() + static_cast<size_t>(y) * width);
        }

        return createHDRTexture2D(width, height, GL_RGBA, GL_HALF_FLOAT, flipped.data());
    } catch (const std::exception& e) {
        std::cout << "[Error] EXR Texture failed to load at path: " << path << " (" << e.what() << ")" << std::endl;
        return 0;
    }
}
} // namespace

unsigned int loadHDRTexture(const std::string& path) {
    if (hasEXRExtension(path)) {
        return loadEXRTexture(path);
    }

    int width, height, nrComponents;
    stbi_set_flip_vertically_on_load(true);
    float* data = stbi_loadf(path.c_str(), &width, &height, &nrComponents, 4);

    if (!data) {
        std::cout << "[Error] HDR Texture failed to load at path: " << path << std::endl;
        return 0;
    }

    unsigned int textureID = createHDRTexture2D(width, height, GL_RGBA, GL_FLOAT, data);

    stbi_image_free(data);
    return textureID;
}

unsigned int createSolidColorCubeMap(glm::vec3 color) {
    unsigned int cubeMapID;
    glGenTextures(1, &cubeMapID);
    glBindTexture(GL_TEXTURE_CUBE_MAP, cubeMapID);

    float pixelData[3] = {color.r, color.g, color.b};

    for (unsigned int i = 0; i < 6; ++i) {
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGB16F, 1, 1, 0, GL_RGB, GL_FLOAT, pixelData);
    }

    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    return cubeMapID;
}
} // namespace knot