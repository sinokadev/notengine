#include <knot/texture.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

#include <ImfArray.h>
#include <ImfRgbaFile.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb/stb_image.h>
#include <stb/stb_image_write.h>

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>

#include <knot/resources.h>

namespace knot {

namespace renderer_detail {
bool isRendererContextAlive();
}

namespace {
inline bool hasActiveGLContext() {
    return glfwGetCurrentContext() != nullptr || renderer_detail::isRendererContextAlive();
}
} // namespace

struct Texture::Storage {
    unsigned int handle = 0;
    TextureDesc desc{};
    bool ownsHandle = true;
    bool fallback = false;

    ~Storage() {
        release();
    }

    void release() {
        if (ownsHandle && handle != 0) {
            if (hasActiveGLContext()) {
                glDeleteTextures(1, &handle);
            }
            handle = 0;
        }
    }
};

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

GLenum toGLTarget(TextureType type) {
    switch (type) {
    case TextureType::Texture2D:
        return GL_TEXTURE_2D;
    case TextureType::TextureCube:
        return GL_TEXTURE_CUBE_MAP;
    case TextureType::Texture2DArray:
        return GL_TEXTURE_2D_ARRAY;
    case TextureType::TextureCubeArray:
        return GL_TEXTURE_CUBE_MAP_ARRAY;
    }
    return GL_TEXTURE_2D;
}

GLenum toGLInternalFormat(TextureFormat format) {
    switch (format) {
    case TextureFormat::RGBA8:
        return GL_RGBA8;
    case TextureFormat::SRGB8_ALPHA8:
        return GL_SRGB8_ALPHA8;
    case TextureFormat::RGB8:
        return GL_RGB8;
    case TextureFormat::RG8:
        return GL_RG8;
    case TextureFormat::R8:
        return GL_R8;
    case TextureFormat::RGBA16F:
        return GL_RGBA16F;
    case TextureFormat::RGB16F:
        return GL_RGB16F;
    case TextureFormat::RG16F:
        return GL_RG16F;
    case TextureFormat::R16F:
        return GL_R16F;
    case TextureFormat::RGBA32F:
        return GL_RGBA32F;
    case TextureFormat::Depth24:
        return GL_DEPTH_COMPONENT24;
    case TextureFormat::Depth32F:
        return GL_DEPTH_COMPONENT32F;
    }
    return GL_RGBA8;
}

GLenum toGLPixelFormat(TextureFormat format) {
    switch (format) {
    case TextureFormat::RGBA8:
    case TextureFormat::SRGB8_ALPHA8:
    case TextureFormat::RGBA16F:
    case TextureFormat::RGBA32F:
        return GL_RGBA;
    case TextureFormat::RGB8:
    case TextureFormat::RGB16F:
        return GL_RGB;
    case TextureFormat::RG8:
    case TextureFormat::RG16F:
        return GL_RG;
    case TextureFormat::R8:
    case TextureFormat::R16F:
        return GL_RED;
    case TextureFormat::Depth24:
    case TextureFormat::Depth32F:
        return GL_DEPTH_COMPONENT;
    }
    return GL_RGBA;
}

GLenum toGLPixelType(TexturePixelType type) {
    switch (type) {
    case TexturePixelType::UnsignedByte:
        return GL_UNSIGNED_BYTE;
    case TexturePixelType::HalfFloat:
        return GL_HALF_FLOAT;
    case TexturePixelType::Float:
        return GL_FLOAT;
    case TexturePixelType::UnsignedInt:
        return GL_UNSIGNED_INT;
    }
    return GL_UNSIGNED_BYTE;
}

GLint toGLFilter(TextureFilter filter) {
    switch (filter) {
    case TextureFilter::Nearest:
        return GL_NEAREST;
    case TextureFilter::Linear:
        return GL_LINEAR;
    case TextureFilter::LinearMipmapLinear:
        return GL_LINEAR_MIPMAP_LINEAR;
    case TextureFilter::NearestMipmapNearest:
        return GL_NEAREST_MIPMAP_NEAREST;
    }
    return GL_LINEAR;
}

GLint toGLWrap(TextureWrap wrap) {
    switch (wrap) {
    case TextureWrap::Repeat:
        return GL_REPEAT;
    case TextureWrap::ClampToEdge:
        return GL_CLAMP_TO_EDGE;
    case TextureWrap::ClampToBorder:
        return GL_CLAMP_TO_BORDER;
    case TextureWrap::MirroredRepeat:
        return GL_MIRRORED_REPEAT;
    }
    return GL_REPEAT;
}

bool toGLImageFormat(TextureFormat format, GLenum& outFormat, const char*& outQualifier) {
    switch (format) {
    case TextureFormat::RGBA8:
    case TextureFormat::SRGB8_ALPHA8:
        outFormat = GL_RGBA8;
        outQualifier = "rgba8";
        return true;
    case TextureFormat::RG8:
        outFormat = GL_RG8;
        outQualifier = "rg8";
        return true;
    case TextureFormat::R8:
        outFormat = GL_R8;
        outQualifier = "r8";
        return true;
    case TextureFormat::RGBA16F:
        outFormat = GL_RGBA16F;
        outQualifier = "rgba16f";
        return true;
    case TextureFormat::RG16F:
        outFormat = GL_RG16F;
        outQualifier = "rg16f";
        return true;
    case TextureFormat::R16F:
        outFormat = GL_R16F;
        outQualifier = "r16f";
        return true;
    case TextureFormat::RGBA32F:
        outFormat = GL_RGBA32F;
        outQualifier = "rgba32f";
        return true;
    default:
        return false;
    }
}

void applySamplerParameters(GLenum target, const TextureDesc& desc) {
    glTexParameteri(target, GL_TEXTURE_WRAP_S, toGLWrap(desc.wrapS));
    glTexParameteri(target, GL_TEXTURE_WRAP_T, toGLWrap(desc.wrapT));
    if (desc.type == TextureType::TextureCube || desc.type == TextureType::TextureCubeArray) {
        glTexParameteri(target, GL_TEXTURE_WRAP_R, toGLWrap(desc.wrapR));
    }
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, toGLFilter(desc.minFilter));
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, toGLFilter(desc.magFilter));
    if (desc.maxAnisotropy > 1.0f && supportsAnisotropicFiltering()) {
        float maxAniso = 1.0f;
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &maxAniso);
        glTexParameterf(target, GL_TEXTURE_MAX_ANISOTROPY, std::min(maxAniso, desc.maxAnisotropy));
    }
}

bool hasEXRExtension(const std::string& path) {
    if (path.size() < 4) {
        return false;
    }
    std::string ext = path.substr(path.size() - 4);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".exr";
}

std::string getLowerExtension(const std::string& path) {
    const std::string ext = std::filesystem::path(path).extension().string();
    std::string lower;
    lower.reserve(ext.size());
    std::transform(ext.begin(), ext.end(), std::back_inserter(lower), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower;
}

bool isDepthFormat(TextureFormat format) {
    return format == TextureFormat::Depth24 || format == TextureFormat::Depth32F;
}

bool isFloatFormat(TextureFormat format) {
    return format == TextureFormat::RGBA16F || format == TextureFormat::RGB16F || format == TextureFormat::RG16F || format == TextureFormat::R16F ||
           format == TextureFormat::RGBA32F;
}

template <typename T> void flipRowsVertically(std::vector<T>& data, int width, int height, std::size_t components) {
    const std::size_t rowElements = static_cast<std::size_t>(width) * components;
    for (int row = 0; row < height / 2; ++row) {
        T* topRow = data.data() + static_cast<std::size_t>(row) * rowElements;
        T* bottomRow = data.data() + static_cast<std::size_t>(height - row - 1) * rowElements;
        std::swap_ranges(topRow, topRow + rowElements, bottomRow);
    }
}

unsigned char linearFloatToByte(float c) {
    const float clamped = std::isfinite(c) ? glm::clamp(c, 0.0f, 1.0f) : 0.0f;
    return static_cast<unsigned char>(std::round(clamped * 255.0f));
}

GLuint compileComputeShaderProgram(const char* source, const char* label) {
    GLuint shader = glCreateShader(GL_COMPUTE_SHADER);
    if (shader == 0) {
        return 0;
    }
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);

    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = {};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        std::cerr << "[Error] Texture compute shader compile failed (" << label << "): " << log << '\n';
        glDeleteShader(shader);
        return 0;
    }

    GLuint program = glCreateProgram();
    glAttachShader(program, shader);
    glLinkProgram(program);
    glDeleteShader(shader);

    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[1024] = {};
        glGetProgramInfoLog(program, sizeof(log), nullptr, log);
        std::cerr << "[Error] Texture compute program link failed (" << label << "): " << log << '\n';
        glDeleteProgram(program);
        return 0;
    }

    return program;
}

std::unordered_map<unsigned int, GLuint>& getMixProgramCache() {
    static std::unordered_map<unsigned int, GLuint> cache;
    return cache;
}

GLuint getOrCreateMixProgram(bool isCube, TextureFormat format) {
    GLenum glImgFmt = GL_RGBA8;
    const char* qualifier = nullptr;
    if (!toGLImageFormat(format, glImgFmt, qualifier)) {
        return 0;
    }

    const unsigned int key = (static_cast<unsigned int>(isCube ? 1 : 0) << 16u) | static_cast<unsigned int>(format);
    auto& cache = getMixProgramCache();
    if (auto it = cache.find(key); it != cache.end()) {
        return it->second;
    }

    std::string src;
    if (!isCube) {
        src = std::string("#version 430 core\n"
                          "layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;\n"
                          "layout(") +
              qualifier +
              ", binding = 0) readonly uniform image2D uTexA;\n"
              "layout(" +
              qualifier +
              ", binding = 1) readonly uniform image2D uTexB;\n"
              "layout(" +
              qualifier +
              ", binding = 2) writeonly uniform image2D uDst;\n"
              "uniform float uMixFactor;\n"
              "void main() {\n"
              "    ivec2 coord = ivec2(gl_GlobalInvocationID.xy);\n"
              "    ivec2 size = imageSize(uDst);\n"
              "    if (coord.x >= size.x || coord.y >= size.y) return;\n"
              "    vec4 a = imageLoad(uTexA, coord);\n"
              "    vec4 b = imageLoad(uTexB, coord);\n"
              "    imageStore(uDst, coord, mix(a, b, uMixFactor));\n"
              "}\n";
    } else {
        src = std::string("#version 430 core\n"
                          "layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;\n"
                          "layout(") +
              qualifier +
              ", binding = 0) readonly uniform imageCube uTexA;\n"
              "layout(" +
              qualifier +
              ", binding = 1) readonly uniform imageCube uTexB;\n"
              "layout(" +
              qualifier +
              ", binding = 2) writeonly uniform imageCube uDst;\n"
              "uniform float uMixFactor;\n"
              "void main() {\n"
              "    ivec3 coord = ivec3(gl_GlobalInvocationID.xyz);\n"
              "    ivec2 size = imageSize(uDst);\n"
              "    if (coord.x >= size.x || coord.y >= size.y || coord.z >= 6) return;\n"
              "    vec4 a = imageLoad(uTexA, coord);\n"
              "    vec4 b = imageLoad(uTexB, coord);\n"
              "    imageStore(uDst, coord, mix(a, b, uMixFactor));\n"
              "}\n";
    }

    const GLuint program = compileComputeShaderProgram(src.c_str(), isCube ? "texture_mix_cube" : "texture_mix_2d");
    if (program != 0) {
        cache.emplace(key, program);
    }
    return program;
}

const TextureDesc& defaultTextureDesc() {
    static const TextureDesc kDefault{};
    return kDefault;
}

} // namespace

Texture::Texture() : id(TextureManager::get().allocateId()), storage(std::make_shared<Storage>()) {
}

Texture::Texture(std::shared_ptr<Storage> s) : id(TextureManager::get().allocateId()), storage(std::move(s)) {
}

Texture::~Texture() = default;

Texture::Texture(Texture&& other) noexcept : id(other.id), storage(std::move(other.storage)) {
    other.id = 0;
}

Texture& Texture::operator=(Texture&& other) noexcept {
    if (this != &other) {
        id = other.id;
        storage = std::move(other.storage);
        other.id = 0;
    }
    return *this;
}

bool Texture::isValid() const {
    return storage && storage->handle != 0;
}

const TextureDesc& Texture::getDesc() const {
    return storage ? storage->desc : defaultTextureDesc();
}

int Texture::getWidth() const {
    return storage && storage->handle != 0 ? storage->desc.width : 0;
}

int Texture::getHeight() const {
    return storage && storage->handle != 0 ? storage->desc.height : 0;
}

TextureType Texture::getType() const {
    return storage ? storage->desc.type : TextureType::Texture2D;
}

TextureFormat Texture::getFormat() const {
    return storage ? storage->desc.format : TextureFormat::RGBA8;
}

bool Texture::isFallback() const {
    return storage && storage->fallback;
}

unsigned int Texture::getNativeHandle() const {
    return storage ? storage->handle : 0u;
}

VoidResult Texture::update(const void* data, TexturePixelType pixelType, bool rebuildMipmaps) {
    if (!isValid()) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Texture is not initialized"));
    }
    if (!data) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Texture update data is null"));
    }
    if (storage->desc.type != TextureType::Texture2D) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Texture::update() supports Texture2D only"));
    }

    auto result = updateRegion(0, 0, storage->desc.width, storage->desc.height, data, pixelType, 0);
    if (!result) {
        return result;
    }
    if (rebuildMipmaps) {
        return generateMipmaps();
    }
    return {};
}

VoidResult Texture::updateRegion(int x, int y, int width, int height, const void* data, TexturePixelType pixelType, int level) {
    if (!isValid()) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Texture is not initialized"));
    }
    if (!data || width <= 0 || height <= 0 || x < 0 || y < 0 || level < 0) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid texture update region"));
    }
    if (storage->desc.type != TextureType::Texture2D) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Texture::updateRegion() supports Texture2D only"));
    }
    if (!hasActiveGLContext()) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "No active OpenGL context"));
    }

    GLint previousTexture = 0;
    GLint previousUnpackAlignment = 4;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &previousUnpackAlignment);

    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glBindTexture(GL_TEXTURE_2D, storage->handle);
    glTexSubImage2D(GL_TEXTURE_2D, level, x, y, width, height, toGLPixelFormat(storage->desc.format), toGLPixelType(pixelType), data);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture));
    glPixelStorei(GL_UNPACK_ALIGNMENT, previousUnpackAlignment);
    return {};
}

VoidResult Texture::updateSolidColor(const glm::vec3& color) {
    if (!isValid() || storage->desc.width != 1 || storage->desc.height != 1 || storage->desc.type != TextureType::Texture2D) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "updateSolidColor() requires a valid 1x1 Texture2D"));
    }
    const unsigned char texel[4] = {linearFloatToByte(color.r), linearFloatToByte(color.g), linearFloatToByte(color.b), 255};
    return updateRegion(0, 0, 1, 1, texel, TexturePixelType::UnsignedByte, 0);
}

VoidResult Texture::generateMipmaps() {
    if (!isValid()) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Texture is not initialized"));
    }
    if (!hasActiveGLContext()) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "No active OpenGL context"));
    }

    const GLenum target = toGLTarget(storage->desc.type);
    glBindTexture(target, storage->handle);
    glGenerateMipmap(target);
    return {};
}

VoidResult Texture::saveToFile(const std::string& path, bool flipVertically) const {
    if (!isValid()) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Texture is not initialized"));
    }
    if (path.empty()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Output path is empty"));
    }
    if (!hasActiveGLContext()) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "No active OpenGL context"));
    }
    if (storage->desc.type != TextureType::Texture2D) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Texture::saveToFile() supports Texture2D only"));
    }

    const int width = storage->desc.width;
    const int height = storage->desc.height;
    if (width <= 0 || height <= 0) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Texture has invalid dimensions"));
    }

    const std::string ext = getLowerExtension(path);
    const bool isPng = ext == ".png";
    const bool isJpg = ext == ".jpg" || ext == ".jpeg";
    const bool isBmp = ext == ".bmp";
    const bool isTga = ext == ".tga";
    const bool isHdr = ext == ".hdr";
    const bool isExr = ext == ".exr";
    if (!isPng && !isJpg && !isBmp && !isTga && !isHdr && !isExr) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument,
                                          "Unsupported texture export format '" + ext + "' (supported: .png, .jpg, .jpeg, .bmp, .tga, .hdr, .exr)"));
    }

    const std::size_t pixelWidth = static_cast<std::size_t>(width);
    const std::size_t pixelHeight = static_cast<std::size_t>(height);
    if (pixelWidth > std::numeric_limits<std::size_t>::max() / 4u / pixelHeight) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Texture dimensions overflow"));
    }

    const std::filesystem::path outputPath(path);
    if (!outputPath.parent_path().empty()) {
        std::error_code error;
        std::filesystem::create_directories(outputPath.parent_path(), error);
        if (error) {
            return std::unexpected(
                make_error(ErrorCode::IoFailed, "Failed to create output directory: " + outputPath.parent_path().string() + ": " + error.message()));
        }
    }

    GLint previousTexture = 0;
    GLint previousPackAlignment = 4;
    GLint previousPixelPackBuffer = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
    glGetIntegerv(GL_PACK_ALIGNMENT, &previousPackAlignment);
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &previousPixelPackBuffer);

    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glBindTexture(GL_TEXTURE_2D, storage->handle);

    const std::size_t pixelCount = pixelWidth * pixelHeight;
    const bool depthTex = isDepthFormat(storage->desc.format);
    const bool floatTex = isFloatFormat(storage->desc.format);
    const bool writeHdr = isHdr || isExr;

    std::vector<float> floatPixels;
    std::vector<unsigned char> bytePixels;

    if (writeHdr || depthTex || floatTex) {
        floatPixels.resize(pixelCount * 4u);
        if (depthTex) {
            std::vector<float> depthValues(pixelCount);
            glGetTexImage(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, GL_FLOAT, depthValues.data());
            for (std::size_t i = 0; i < pixelCount; ++i) {
                const float d = depthValues[i];
                floatPixels[i * 4u + 0u] = d;
                floatPixels[i * 4u + 1u] = d;
                floatPixels[i * 4u + 2u] = d;
                floatPixels[i * 4u + 3u] = 1.0f;
            }
        } else {
            glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, floatPixels.data());
        }
    } else {
        bytePixels.resize(pixelCount * 4u);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, bytePixels.data());
    }

    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture));
    glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(previousPixelPackBuffer));
    glPixelStorei(GL_PACK_ALIGNMENT, previousPackAlignment);

    if (writeHdr) {
        if (flipVertically) {
            flipRowsVertically(floatPixels, width, height, 4u);
        }
        if (isExr) {
            try {
                std::vector<Imf::Rgba> exrPixels(pixelCount);
                for (std::size_t i = 0; i < pixelCount; ++i) {
                    exrPixels[i] = Imf::Rgba(floatPixels[i * 4u + 0u], floatPixels[i * 4u + 1u], floatPixels[i * 4u + 2u], floatPixels[i * 4u + 3u]);
                }
                Imf::RgbaOutputFile file(path.c_str(), width, height, Imf::WRITE_RGBA);
                file.setFrameBuffer(exrPixels.data(), 1, pixelWidth);
                file.writePixels(height);
                return {};
            } catch (const std::exception& e) {
                return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to write EXR texture '" + path + "': " + e.what()));
            }
        }
        if (stbi_write_hdr(path.c_str(), width, height, 4, floatPixels.data()) == 0) {
            return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to write HDR texture: " + path));
        }
        return {};
    }

    if (bytePixels.empty()) {
        bytePixels.resize(pixelCount * 4u);
        for (std::size_t i = 0; i < pixelCount * 4u; ++i) {
            bytePixels[i] = linearFloatToByte(floatPixels[i]);
        }
    }

    if (flipVertically) {
        flipRowsVertically(bytePixels, width, height, 4u);
    }

    int written = 0;
    if (isPng) {
        const std::size_t rowBytes = pixelWidth * 4u;
        if (rowBytes > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
            return std::unexpected(make_error(ErrorCode::InvalidArgument, "Texture row size exceeds PNG stride limit"));
        }
        written = stbi_write_png(path.c_str(), width, height, 4, bytePixels.data(), static_cast<int>(rowBytes));
    } else if (isJpg) {
        written = stbi_write_jpg(path.c_str(), width, height, 4, bytePixels.data(), 90);
    } else if (isBmp) {
        written = stbi_write_bmp(path.c_str(), width, height, 4, bytePixels.data());
    } else if (isTga) {
        written = stbi_write_tga(path.c_str(), width, height, 4, bytePixels.data());
    }

    if (written == 0) {
        return std::unexpected(make_error(ErrorCode::IoFailed, "Failed to write texture file: " + path));
    }
    return {};
}

VoidResult Texture::replaceWith(const std::shared_ptr<Texture>& other) {
    if (!other || !other->isValid()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Source texture is null or invalid"));
    }
    // O(1) shared storage swap: zero GPU reallocation and zero pixel upload.
    storage = other->storage;
    return {};
}

void Texture::swapWith(Texture& other) noexcept {
    storage.swap(other.storage);
}

VoidResult Texture::mixFrom(const std::shared_ptr<Texture>& a, const std::shared_ptr<Texture>& b, float t, bool rebuildMipmaps) {
    if (!isValid()) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Destination texture is not initialized"));
    }
    if (!a || !a->isValid() || !b || !b->isValid()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Source textures for mix must be valid"));
    }
    if (!hasActiveGLContext()) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "No active OpenGL context"));
    }

    const TextureDesc& da = a->getDesc();
    const TextureDesc& db = b->getDesc();
    const TextureDesc& dd = storage->desc;

    if (da.type != db.type || da.type != dd.type) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Texture::mix requires matching texture types"));
    }
    if (da.type != TextureType::Texture2D && da.type != TextureType::TextureCube) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Texture::mix supports Texture2D and TextureCube"));
    }
    if (da.width != db.width || da.height != db.height || da.width != dd.width || da.height != dd.height) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Texture::mix requires matching dimensions"));
    }
    if (da.format != db.format || da.format != dd.format) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Texture::mix requires matching formats"));
    }

    GLenum glImgFmt = GL_RGBA8;
    const char* qualifier = nullptr;
    if (!toGLImageFormat(da.format, glImgFmt, qualifier)) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Texture format is not supported by GPU compute mix"));
    }

    const bool isCube = (da.type == TextureType::TextureCube);
    const GLuint program = getOrCreateMixProgram(isCube, da.format);
    if (program == 0) {
        return std::unexpected(make_error(ErrorCode::OpenGLError, "Failed to create texture mix compute program"));
    }

    glUseProgram(program);
    const GLint mixLoc = glGetUniformLocation(program, "uMixFactor");
    if (mixLoc >= 0) {
        glUniform1f(mixLoc, glm::clamp(t, 0.0f, 1.0f));
    }

    const GLboolean layered = isCube ? GL_TRUE : GL_FALSE;
    glBindImageTexture(0, a->getNativeHandle(), 0, layered, 0, GL_READ_ONLY, glImgFmt);
    glBindImageTexture(1, b->getNativeHandle(), 0, layered, 0, GL_READ_ONLY, glImgFmt);
    glBindImageTexture(2, storage->handle, 0, layered, 0, GL_WRITE_ONLY, glImgFmt);

    const GLuint groupsX = static_cast<GLuint>((da.width + 7) / 8);
    const GLuint groupsY = static_cast<GLuint>((da.height + 7) / 8);
    const GLuint groupsZ = isCube ? 6u : 1u;

    glDispatchCompute(groupsX, groupsY, groupsZ);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);

    if (rebuildMipmaps) {
        return generateMipmaps();
    }
    return {};
}

VoidResult Texture::mix(const std::shared_ptr<Texture>& a, const std::shared_ptr<Texture>& b, float t, const std::shared_ptr<Texture>& dst,
                        bool rebuildMipmaps) {
    if (!dst) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Destination texture is null"));
    }
    return dst->mixFrom(a, b, t, rebuildMipmaps);
}

std::shared_ptr<Texture> Texture::createMixed(const std::shared_ptr<Texture>& a, const std::shared_ptr<Texture>& b, float t, bool rebuildMipmaps) {
    if (!a || !a->isValid() || !b || !b->isValid()) {
        return nullptr;
    }
    TextureDesc desc = a->getDesc();
    desc.generateMipmaps = rebuildMipmaps;
    auto dst = Texture::createEmpty(desc);
    if (!dst) {
        return nullptr;
    }
    if (!dst->mixFrom(a, b, t, rebuildMipmaps)) {
        return nullptr;
    }
    return dst;
}

std::shared_ptr<Texture> Texture::createEmpty(const TextureDesc& desc) {
    if (desc.width <= 0 || desc.height <= 0 || !hasActiveGLContext()) {
        return nullptr;
    }

    GLuint handle = 0;
    glGenTextures(1, &handle);
    if (handle == 0) {
        return nullptr;
    }

    const GLenum target = toGLTarget(desc.type);
    const GLenum internalFormat = toGLInternalFormat(desc.format);
    const GLenum pixelFormat = toGLPixelFormat(desc.format);
    const GLenum pixelType = (desc.format == TextureFormat::RGBA16F || desc.format == TextureFormat::RGB16F || desc.format == TextureFormat::RG16F ||
                              desc.format == TextureFormat::R16F || desc.format == TextureFormat::RGBA32F)
                                 ? GL_FLOAT
                                 : GL_UNSIGNED_BYTE;

    glBindTexture(target, handle);
    if (desc.type == TextureType::TextureCube) {
        for (int face = 0; face < 6; ++face) {
            glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, static_cast<GLint>(internalFormat), desc.width, desc.height, 0, pixelFormat,
                         pixelType, nullptr);
        }
    } else if (desc.type == TextureType::Texture2DArray) {
        glTexImage3D(target, 0, static_cast<GLint>(internalFormat), desc.width, desc.height, std::max(1, desc.layers), 0, pixelFormat, pixelType,
                     nullptr);
    } else {
        glTexImage2D(target, 0, static_cast<GLint>(internalFormat), desc.width, desc.height, 0, pixelFormat, pixelType, nullptr);
    }

    applySamplerParameters(target, desc);
    if (desc.generateMipmaps) {
        glGenerateMipmap(target);
    }

    auto storage = std::make_shared<Storage>();
    storage->handle = handle;
    storage->desc = desc;
    storage->ownsHandle = true;
    return std::shared_ptr<Texture>(new Texture(std::move(storage)));
}

std::shared_ptr<Texture> Texture::fromMemory(const void* data, const TextureDesc& desc, TexturePixelType pixelType) {
    if (!data || desc.width <= 0 || desc.height <= 0 || !hasActiveGLContext()) {
        return nullptr;
    }

    GLuint handle = 0;
    glGenTextures(1, &handle);
    if (handle == 0) {
        return nullptr;
    }

    GLint previousUnpackAlignment = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &previousUnpackAlignment);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    const GLenum target = toGLTarget(desc.type);
    glBindTexture(target, handle);
    glTexImage2D(target, 0, static_cast<GLint>(toGLInternalFormat(desc.format)), desc.width, desc.height, 0, toGLPixelFormat(desc.format),
                 toGLPixelType(pixelType), data);
    glPixelStorei(GL_UNPACK_ALIGNMENT, previousUnpackAlignment);

    if (desc.generateMipmaps) {
        glGenerateMipmap(target);
    }
    applySamplerParameters(target, desc);

    auto storage = std::make_shared<Storage>();
    storage->handle = handle;
    storage->desc = desc;
    storage->ownsHandle = true;
    return std::shared_ptr<Texture>(new Texture(std::move(storage)));
}

Result<StagedTexture> Texture::stageFromFile(const std::string& path, bool generateMipmaps) {
    if (path.empty()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Texture path is empty"));
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_set_flip_vertically_on_load(true);
    unsigned char* raw = stbi_load(path.c_str(), &width, &height, &channels, 4);
    if (!raw || width <= 0 || height <= 0) {
        if (raw) {
            stbi_image_free(raw);
        }
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "Failed to decode texture file: " + path));
    }

    StagedTexture staged;
    staged.width = width;
    staged.height = height;
    staged.format = TextureFormat::RGBA8;
    staged.generateMipmaps = generateMipmaps;
    const std::size_t byteCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    staged.pixels.assign(raw, raw + byteCount);
    stbi_image_free(raw);
    return staged;
}

std::shared_ptr<Texture> Texture::fromStaged(const StagedTexture& staged) {
    if (!staged.isValid()) {
        return nullptr;
    }
    return fromMemory(staged.pixels.data(), staged.width, staged.height, staged.format, staged.generateMipmaps);
}

std::shared_ptr<Texture> Texture::fromMemory(const void* data, int width, int height, TextureFormat format, bool generateMipmaps) {
    TextureDesc desc;
    desc.type = TextureType::Texture2D;
    desc.format = format;
    desc.width = width;
    desc.height = height;
    desc.generateMipmaps = generateMipmaps;
    desc.minFilter = generateMipmaps ? TextureFilter::LinearMipmapLinear : TextureFilter::Linear;
    desc.magFilter = TextureFilter::Linear;
    desc.wrapS = TextureWrap::Repeat;
    desc.wrapT = TextureWrap::Repeat;
    return fromMemory(data, desc, TexturePixelType::UnsignedByte);
}

std::shared_ptr<Texture> Texture::solidColor(const glm::vec3& color) {
    const unsigned char pixelData[4] = {linearFloatToByte(color.r), linearFloatToByte(color.g), linearFloatToByte(color.b), 255};
    TextureDesc desc;
    desc.type = TextureType::Texture2D;
    desc.format = TextureFormat::RGBA8;
    desc.width = 1;
    desc.height = 1;
    desc.generateMipmaps = true;
    desc.minFilter = TextureFilter::LinearMipmapLinear;
    desc.magFilter = TextureFilter::Linear;
    desc.wrapS = TextureWrap::Repeat;
    desc.wrapT = TextureWrap::Repeat;

    auto tex = fromMemory(pixelData, desc, TexturePixelType::UnsignedByte);
    if (tex && tex->storage) {
        tex->storage->fallback = true;
    }
    return tex;
}

std::shared_ptr<Texture> Texture::solidCubeMap(const glm::vec3& color) {
    if (!hasActiveGLContext()) {
        return nullptr;
    }

    GLuint handle = 0;
    glGenTextures(1, &handle);
    if (handle == 0) {
        return nullptr;
    }

    TextureDesc desc;
    desc.type = TextureType::TextureCube;
    desc.format = TextureFormat::RGBA16F;
    desc.width = 1;
    desc.height = 1;
    desc.minFilter = TextureFilter::Linear;
    desc.magFilter = TextureFilter::Linear;
    desc.wrapS = TextureWrap::ClampToEdge;
    desc.wrapT = TextureWrap::ClampToEdge;
    desc.wrapR = TextureWrap::ClampToEdge;
    desc.generateMipmaps = false;
    desc.maxAnisotropy = 1.0f;

    const float pixelData[4] = {color.r, color.g, color.b, 1.0f};
    glBindTexture(GL_TEXTURE_CUBE_MAP, handle);
    for (int i = 0; i < 6; ++i) {
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, pixelData);
    }
    applySamplerParameters(GL_TEXTURE_CUBE_MAP, desc);

    auto storage = std::make_shared<Storage>();
    storage->handle = handle;
    storage->desc = desc;
    storage->ownsHandle = true;
    storage->fallback = true;
    return std::shared_ptr<Texture>(new Texture(std::move(storage)));
}

std::shared_ptr<Texture> Texture::fromFile(const std::string& path, bool generateMipmaps) {
    int width = 0;
    int height = 0;
    int nrComponents = 0;
    stbi_set_flip_vertically_on_load(true);
    unsigned char* data = stbi_load(path.c_str(), &width, &height, &nrComponents, 4);

    if (!data) {
        std::cout << "[Error] Texture failed to load at path: " << path << std::endl;
        return solidColor(glm::vec3(1.0f, 0.0f, 1.0f));
    }

    auto tex = fromMemory(data, width, height, TextureFormat::RGBA8, generateMipmaps);
    stbi_image_free(data);
    return tex;
}

std::shared_ptr<Texture> Texture::fromHDRFile(const std::string& path) {
    if (!hasActiveGLContext()) {
        return nullptr;
    }

    TextureDesc desc;
    desc.type = TextureType::Texture2D;
    desc.format = TextureFormat::RGBA16F;
    desc.minFilter = TextureFilter::Linear;
    desc.magFilter = TextureFilter::Linear;
    desc.wrapS = TextureWrap::ClampToEdge;
    desc.wrapT = TextureWrap::ClampToEdge;
    desc.generateMipmaps = false;
    desc.maxAnisotropy = 1.0f;

    if (hasEXRExtension(path)) {
        try {
            Imf::RgbaInputFile file(path.c_str());
            const Imath::Box2i dw = file.dataWindow();
            constexpr std::int64_t kMaxSafeExrDim = 16384;
            const std::int64_t width64 = static_cast<std::int64_t>(dw.max.x) - static_cast<std::int64_t>(dw.min.x) + 1;
            const std::int64_t height64 = static_cast<std::int64_t>(dw.max.y) - static_cast<std::int64_t>(dw.min.y) + 1;
            GLint maxTextureSize = 0;
            glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTextureSize);
            const std::int64_t maxDim = (maxTextureSize > 0) ? std::min<std::int64_t>(maxTextureSize, kMaxSafeExrDim) : kMaxSafeExrDim;
            if (width64 <= 0 || height64 <= 0 || width64 > maxDim || height64 > maxDim) {
                std::cout << "[Error] EXR Texture has invalid dimensions at path: " << path << std::endl;
                return nullptr;
            }
            const int width = static_cast<int>(width64);
            const int height = static_cast<int>(height64);
            const std::size_t pixelCount = static_cast<std::size_t>(width64) * static_cast<std::size_t>(height64);
            if (pixelCount > static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max()) / sizeof(Imf::Rgba)) {
                std::cout << "[Error] EXR Texture dimensions overflow at path: " << path << std::endl;
                return nullptr;
            }
            const std::int64_t minX = static_cast<std::int64_t>(dw.min.x);
            const std::int64_t minY = static_cast<std::int64_t>(dw.min.y);
            const std::int64_t yTerm = minY * width64;
            if ((minX < 0 && yTerm < std::numeric_limits<std::ptrdiff_t>::min() - minX + 1) ||
                (minX > 0 && yTerm > std::numeric_limits<std::ptrdiff_t>::max() - minX)) {
                std::cout << "[Error] EXR Texture dataWindow offset overflows at path: " << path << std::endl;
                return nullptr;
            }

            Imf::Array2D<Imf::Rgba> pixels(height, width);
            const std::ptrdiff_t baseOffset = static_cast<std::ptrdiff_t>(-(minX + yTerm));
            file.setFrameBuffer(&pixels[0][0] + baseOffset, 1, static_cast<std::size_t>(width));
            file.readPixels(dw.min.y, dw.max.y);

            std::vector<Imf::Rgba> flipped(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
            for (int y = 0; y < height; ++y) {
                const Imf::Rgba* srcRow = pixels[height - 1 - y];
                std::copy(srcRow, srcRow + width, flipped.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width));
            }

            desc.width = width;
            desc.height = height;
            return fromMemory(flipped.data(), desc, TexturePixelType::HalfFloat);
        } catch (const std::exception& e) {
            std::cout << "[Error] EXR Texture failed to load at path: " << path << " (" << e.what() << ")" << std::endl;
            return nullptr;
        }
    }

    int width = 0;
    int height = 0;
    int nrComponents = 0;
    stbi_set_flip_vertically_on_load(true);
    float* data = stbi_loadf(path.c_str(), &width, &height, &nrComponents, 4);
    if (!data) {
        std::cout << "[Error] HDR Texture failed to load at path: " << path << std::endl;
        return nullptr;
    }

    desc.width = width;
    desc.height = height;
    auto tex = fromMemory(data, desc, TexturePixelType::Float);
    stbi_image_free(data);
    return tex;
}

std::shared_ptr<Texture> Texture::wrapNative(unsigned int nativeHandle, const TextureDesc& desc, bool ownsHandle) {
    if (nativeHandle == 0) {
        return nullptr;
    }
    auto storage = std::make_shared<Storage>();
    storage->handle = nativeHandle;
    storage->desc = desc;
    storage->ownsHandle = ownsHandle;
    return std::shared_ptr<Texture>(new Texture(std::move(storage)));
}

TextureManager& TextureManager::get() {
    static TextureManager instance;
    return instance;
}

TextureId TextureManager::allocateId() {
    return nextId++;
}

void TextureManager::beginMaterialBindings() {
    usedSlotMask = 0;
}

int TextureManager::allocateMaterialSlot(TextureId textureId, int preferredUnit) {
    // Check already-assigned slots (typically only 0..4 are occupied).
    unsigned int mask = usedSlotMask;
    for (int slot = 0; mask != 0u && slot < 32; ++slot) {
        const unsigned int bit = 1u << static_cast<unsigned int>(slot);
        if ((mask & bit) != 0u) {
            if (activeMaterialSlotIds[static_cast<std::size_t>(slot)] == textureId) {
                return slot;
            }
            mask &= ~bit;
        }
    }

    if (preferredUnit >= 0 && preferredUnit < kFirstEngineReservedUnit) {
        const unsigned int bit = 1u << static_cast<unsigned int>(preferredUnit);
        if ((usedSlotMask & bit) == 0u) {
            usedSlotMask |= bit;
            activeMaterialSlotIds[static_cast<std::size_t>(preferredUnit)] = textureId;
            return preferredUnit;
        }
    }

    for (int slot = 0; slot < kFirstEngineReservedUnit; ++slot) {
        const unsigned int bit = 1u << static_cast<unsigned int>(slot);
        if ((usedSlotMask & bit) == 0u) {
            usedSlotMask |= bit;
            activeMaterialSlotIds[static_cast<std::size_t>(slot)] = textureId;
            return slot;
        }
    }

    // Overflow beyond material slots 0..4 into units 20..31 so engine reserved slots 5..19 never collide.
    for (int slot = 20; slot < 32; ++slot) {
        const unsigned int bit = 1u << static_cast<unsigned int>(slot);
        if ((usedSlotMask & bit) == 0u) {
            usedSlotMask |= bit;
            activeMaterialSlotIds[static_cast<std::size_t>(slot)] = textureId;
            return slot;
        }
    }

    return -1;
}

int TextureManager::bindTexture(const std::shared_ptr<Texture>& texture, int preferredUnit) {
    if (!texture || !texture->isValid()) {
        return -1;
    }

    int unit = -1;
    if (preferredUnit >= kFirstEngineReservedUnit) {
        unit = preferredUnit;
    } else {
        unit = allocateMaterialSlot(texture->getId(), preferredUnit);
    }

    if (unit < 0) {
        return -1;
    }

    glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(unit));
    glBindTexture(toGLTarget(texture->getType()), texture->getNativeHandle());
    return unit;
}

int TextureManager::bindTexture(const Shader& shader, const std::string& samplerName, const std::shared_ptr<Texture>& texture, int preferredUnit) {
    const int unit = bindTexture(texture, preferredUnit);
    if (unit >= 0) {
        shader.set(samplerName, unit);
    }
    return unit;
}

unsigned int TextureManager::getMix2DProgram() {
    if (mix2DProgram == 0) {
        mix2DProgram = getOrCreateMixProgram(false, TextureFormat::RGBA8);
    }
    return mix2DProgram;
}

unsigned int TextureManager::getMixCubeProgram() {
    if (mixCubeProgram == 0) {
        mixCubeProgram = getOrCreateMixProgram(true, TextureFormat::RGBA16F);
    }
    return mixCubeProgram;
}

void TextureManager::shutdown() {
    const bool hasContext = hasActiveGLContext();
    auto& cache = getMixProgramCache();
    if (hasContext) {
        for (auto& [key, program] : cache) {
            (void)key;
            if (program != 0) {
                glDeleteProgram(program);
            }
        }
    }
    cache.clear();
    mix2DProgram = 0;
    mixCubeProgram = 0;
    activeMaterialSlotIds.fill(0);
    usedSlotMask = 0;
}

} // namespace knot
