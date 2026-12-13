#include <iostream>
#include <string>
#include <algorithm>

#define STB_IMAGE_IMPLEMENTATION
#include <stb/stb_image.h>

#include <glad/gl.h>
#include <glm/glm.hpp>

#include <knot/utility.h>

namespace knot {

unsigned int createSolidColorTexture(glm::vec3 color) {
    unsigned char r = static_cast<unsigned char>(color.r * 255.0f);
    unsigned char g = static_cast<unsigned char>(color.g * 255.0f);
    unsigned char b = static_cast<unsigned char>(color.b * 255.0f);
    unsigned char a = 255;
    unsigned char pixelData[] = {r, g, b, a};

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

    glBindTexture(GL_TEXTURE_2D, textureID);
    glTexImage2D(GL_TEXTURE_2D, 0, format, width, height, 0, format, GL_UNSIGNED_BYTE, data);
    glGenerateMipmap(GL_TEXTURE_2D);
    if (supportsAnisotropicFiltering()) {
        float maxAniso = 1.0f;
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &maxAniso);
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, std::min(maxAniso, 8.0f));
    }

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_MIRRORED_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_MIRRORED_REPEAT);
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

unsigned int loadHDRTexture(const std::string& path) {
    int width, height, nrComponents;
    stbi_set_flip_vertically_on_load(true);
    float* data = stbi_loadf(path.c_str(), &width, &height, &nrComponents, 3);

    if (!data) {
        std::cout << "[Error] HDR Texture failed to load at path: " << path << std::endl;
        return 0;
    }

    unsigned int textureID;
    glGenTextures(1, &textureID);
    glBindTexture(GL_TEXTURE_2D, textureID);

    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB16F, width, height, 0, GL_RGB, GL_FLOAT, data);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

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