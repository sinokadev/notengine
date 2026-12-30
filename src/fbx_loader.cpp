// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev
//
// Experimental temporary FBX scene loader backed by ufbx.

#include <knot/loading.h>
#include <knot/utility/mesh_helper.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <glad/gl.h>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <stb/stb_image.h>
#include <ufbx.h>

#include <knot/resources.h>
#include "scene_asset_path.h"

namespace knot {
namespace {

namespace fs = std::filesystem;

constexpr uint32_t kDdsMagic = 0x20534444u; // "DDS "
constexpr uint32_t kDdpfFourCC = 0x4u;
constexpr uint32_t kDdpfRgb = 0x40u;
constexpr uint32_t kFourCcDxt1 = 0x31545844u; // "DXT1"
constexpr uint32_t kFourCcDxt5 = 0x35545844u; // "DXT5"
constexpr uint32_t kFourCcAti2 = 0x32495441u; // "ATI2"
constexpr uint32_t kMaxDdsDimension = 1024u;
constexpr uint32_t kMaxDdsRawDimension = 8192u;

using TexturePtr = std::shared_ptr<Texture>;

bool checkedMul(size_t a, size_t b, size_t& out) {
    if (a != 0 && b > std::numeric_limits<size_t>::max() / a) {
        return false;
    }
    out = a * b;
    return true;
}

enum class TextureMode {
    AlbedoCutout,
    AlbedoTranslucent,
    NormalRGB,
    ChannelR,
    ChannelG,
    ChannelB,
};

struct DecodedImage {
    uint32_t width = 0;
    uint32_t height = 0;
    bool isBC5Normal = false;
    std::vector<uint8_t> rgba; // tightly packed width * height * 4
};

uint32_t readU32LE(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

uint16_t readU16LE(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | static_cast<uint16_t>(p[1] << 8);
}

std::string toLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string normalizePathSeparators(std::string s) {
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
}

bool hasDdsExtension(const std::string& path) {
    const std::string ext = toLowerAscii(fs::path(path).extension().string());
    return ext == ".dds";
}

bool supportsAnisotropicFiltering() {
    static const bool supported = [] {
        GLint count = 0;
        glGetIntegerv(GL_NUM_EXTENSIONS, &count);
        for (GLint i = 0; i < count; ++i) {
            const auto* ext = glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i));
            if (ext && std::string(reinterpret_cast<const char*>(ext)) == "GL_EXT_texture_filter_anisotropic") {
                return true;
            }
        }
        return false;
    }();
    return supported;
}

// ---------------------------------------------------------------------------
// Minimal self-contained DDS decoder (DXT1, DXT5, ATI2/BC5, raw RGBA/BGRA)
// ---------------------------------------------------------------------------

void decodeRgb565(uint16_t c, uint8_t out[3]) {
    const uint32_t r = (c >> 11) & 0x1Fu;
    const uint32_t g = (c >> 5) & 0x3Fu;
    const uint32_t b = c & 0x1Fu;
    out[0] = static_cast<uint8_t>((r << 3) | (r >> 2));
    out[1] = static_cast<uint8_t>((g << 2) | (g >> 4));
    out[2] = static_cast<uint8_t>((b << 3) | (b >> 2));
}

void decodeBcColorBlock(const uint8_t* block, uint8_t colors[4][4], bool dxt1Mode) {
    const uint16_t c0 = readU16LE(block);
    const uint16_t c1 = readU16LE(block + 2);
    decodeRgb565(c0, colors[0]);
    decodeRgb565(c1, colors[1]);
    colors[0][3] = 255;
    colors[1][3] = 255;

    if (!dxt1Mode || c0 > c1) {
        for (int i = 0; i < 3; ++i) {
            colors[2][i] = static_cast<uint8_t>((2 * colors[0][i] + colors[1][i]) / 3);
            colors[3][i] = static_cast<uint8_t>((colors[0][i] + 2 * colors[1][i]) / 3);
        }
        colors[2][3] = 255;
        colors[3][3] = 255;
    } else {
        for (int i = 0; i < 3; ++i) {
            colors[2][i] = static_cast<uint8_t>((colors[0][i] + colors[1][i]) / 2);
            colors[3][i] = 0;
        }
        colors[2][3] = 255;
        colors[3][3] = 0;
    }
}

void decodeBcAlphaBlock(const uint8_t* block, uint8_t alphas[8]) {
    const uint8_t a0 = block[0];
    const uint8_t a1 = block[1];
    alphas[0] = a0;
    alphas[1] = a1;
    if (a0 > a1) {
        for (int i = 1; i <= 6; ++i) {
            alphas[i + 1] = static_cast<uint8_t>(((7 - i) * a0 + i * a1) / 7);
        }
    } else {
        for (int i = 1; i <= 4; ++i) {
            alphas[i + 1] = static_cast<uint8_t>(((5 - i) * a0 + i * a1) / 5);
        }
        alphas[6] = 0;
        alphas[7] = 255;
    }
}

uint64_t readU48LE(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 6; ++i) {
        v |= static_cast<uint64_t>(p[i]) << (8 * i);
    }
    return v;
}

bool decodeDDSMemory(const uint8_t* rawData, size_t dataSize, DecodedImage& out) {
    if (!rawData || dataSize < 128) {
        return false;
    }

    if (readU32LE(rawData) != kDdsMagic) {
        return false;
    }

    const uint32_t headerSize = readU32LE(rawData + 4);
    if (headerSize != 124) {
        return false;
    }

    uint32_t height = readU32LE(rawData + 12);
    uint32_t width = readU32LE(rawData + 16);
    uint32_t mipCount = readU32LE(rawData + 28);
    if (width == 0 || height == 0 || width > kMaxDdsRawDimension || height > kMaxDdsRawDimension) {
        return false;
    }
    if (mipCount == 0) {
        mipCount = 1;
    }

    const uint32_t pfFlags = readU32LE(rawData + 80);
    const uint32_t fourCC = readU32LE(rawData + 84);
    const uint32_t rgbBitCount = readU32LE(rawData + 88);
    const uint32_t rMask = readU32LE(rawData + 92);

    size_t dataOffset = 128;
    const bool isCompressed = (pfFlags & kDdpfFourCC) != 0;

    if (isCompressed) {
        size_t blockBytes = 0;
        if (fourCC == kFourCcDxt1) {
            blockBytes = 8;
        } else if (fourCC == kFourCcDxt5 || fourCC == kFourCcAti2) {
            blockBytes = 16;
        } else {
            return false;
        }

        // Skip top mip levels when embedded mips exist so 2048x2048 Bistro maps decode at <= 1024x1024.
        uint32_t mipIdx = 0;
        while (mipIdx + 1 < mipCount && (width > kMaxDdsDimension || height > kMaxDdsDimension)) {
            const size_t bx = std::max<size_t>(1, (static_cast<size_t>(width) + 3u) / 4u);
            const size_t by = std::max<size_t>(1, (static_cast<size_t>(height) + 3u) / 4u);
            size_t blockCount = 0;
            size_t mipBytes = 0;
            if (!checkedMul(bx, by, blockCount) || !checkedMul(blockCount, blockBytes, mipBytes) || mipBytes >= dataSize - dataOffset) {
                break;
            }
            dataOffset += mipBytes;
            width = std::max<uint32_t>(1, width / 2);
            height = std::max<uint32_t>(1, height / 2);
            ++mipIdx;
        }

        const size_t blocksX = std::max<size_t>(1, (static_cast<size_t>(width) + 3u) / 4u);
        const size_t blocksY = std::max<size_t>(1, (static_cast<size_t>(height) + 3u) / 4u);
        size_t blockCount = 0;
        size_t requiredBytes = 0;
        size_t pixelCount = 0;
        size_t rgbaBytes = 0;
        if (!checkedMul(blocksX, blocksY, blockCount) || !checkedMul(blockCount, blockBytes, requiredBytes) ||
            requiredBytes > dataSize - dataOffset || !checkedMul(static_cast<size_t>(width), static_cast<size_t>(height), pixelCount) ||
            !checkedMul(pixelCount, 4u, rgbaBytes)) {
            return false;
        }

        out.width = width;
        out.height = height;
        out.isBC5Normal = (fourCC == kFourCcAti2);
        out.rgba.assign(rgbaBytes, 255);

        const uint8_t* src = rawData + dataOffset;
        for (size_t by = 0; by < blocksY; ++by) {
            for (size_t bx = 0; bx < blocksX; ++bx) {
                const uint8_t* block = src + (by * blocksX + bx) * blockBytes;

                if (fourCC == kFourCcDxt1) {
                    uint8_t colors[4][4];
                    decodeBcColorBlock(block, colors, true);
                    const uint32_t bits = readU32LE(block + 4);
                    for (uint32_t py = 0; py < 4; ++py) {
                        const uint32_t y = static_cast<uint32_t>(by * 4 + py);
                        if (y >= height)
                            continue;
                        const uint32_t dstY = height - 1 - y; // Flip DirectX top-left to OpenGL bottom-left
                        for (uint32_t px = 0; px < 4; ++px) {
                            const uint32_t x = static_cast<uint32_t>(bx * 4 + px);
                            if (x >= width)
                                continue;
                            const uint32_t idx = (bits >> (2 * (py * 4 + px))) & 0x3u;
                            uint8_t* dst = out.rgba.data() + (static_cast<size_t>(dstY) * width + x) * 4;
                            dst[0] = colors[idx][0];
                            dst[1] = colors[idx][1];
                            dst[2] = colors[idx][2];
                            dst[3] = colors[idx][3];
                        }
                    }
                } else if (fourCC == kFourCcDxt5) {
                    uint8_t alphas[8];
                    decodeBcAlphaBlock(block, alphas);
                    const uint64_t aBits = readU48LE(block + 2);
                    uint8_t colors[4][4];
                    decodeBcColorBlock(block + 8, colors, false);
                    const uint32_t cBits = readU32LE(block + 12);
                    for (uint32_t py = 0; py < 4; ++py) {
                        const uint32_t y = static_cast<uint32_t>(by * 4 + py);
                        if (y >= height)
                            continue;
                        const uint32_t dstY = height - 1 - y;
                        for (uint32_t px = 0; px < 4; ++px) {
                            const uint32_t x = static_cast<uint32_t>(bx * 4 + px);
                            if (x >= width)
                                continue;
                            const uint32_t pixelIdx = py * 4 + px;
                            const uint32_t cIdx = (cBits >> (2 * pixelIdx)) & 0x3u;
                            const uint32_t aIdx = static_cast<uint32_t>((aBits >> (3 * pixelIdx)) & 0x7u);
                            uint8_t* dst = out.rgba.data() + (static_cast<size_t>(dstY) * width + x) * 4;
                            dst[0] = colors[cIdx][0];
                            dst[1] = colors[cIdx][1];
                            dst[2] = colors[cIdx][2];
                            dst[3] = alphas[aIdx];
                        }
                    }
                } else { // ATI2 / BC5 (two-channel tangent-space normal map, DirectX Y-down)
                    uint8_t reds[8];
                    uint8_t greens[8];
                    decodeBcAlphaBlock(block, reds);
                    decodeBcAlphaBlock(block + 8, greens);
                    const uint64_t rBits = readU48LE(block + 2);
                    const uint64_t gBits = readU48LE(block + 10);
                    for (uint32_t py = 0; py < 4; ++py) {
                        const uint32_t y = static_cast<uint32_t>(by * 4 + py);
                        if (y >= height)
                            continue;
                        const uint32_t dstY = height - 1 - y;
                        for (uint32_t px = 0; px < 4; ++px) {
                            const uint32_t x = static_cast<uint32_t>(bx * 4 + px);
                            if (x >= width)
                                continue;
                            const uint32_t pixelIdx = py * 4 + px;
                            const uint8_t rx = reds[(rBits >> (3 * pixelIdx)) & 0x7u];
                            const uint8_t gy = greens[(gBits >> (3 * pixelIdx)) & 0x7u];
                            const float nx = (static_cast<float>(rx) / 255.0f) * 2.0f - 1.0f;
                            const float ny = -((static_cast<float>(gy) / 255.0f) * 2.0f - 1.0f); // DirectX -> OpenGL
                            const float nz = std::sqrt(std::max(0.0f, 1.0f - nx * nx - ny * ny));
                            uint8_t* dst = out.rgba.data() + (static_cast<size_t>(dstY) * width + x) * 4;
                            dst[0] = static_cast<uint8_t>(std::clamp((nx * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                            dst[1] = static_cast<uint8_t>(std::clamp((ny * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                            dst[2] = static_cast<uint8_t>(std::clamp((nz * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                            dst[3] = 255;
                        }
                    }
                }
            }
        }
        return true;
    }

    if ((pfFlags & kDdpfRgb) != 0 && rgbBitCount == 32) {
        size_t pixelCount = 0;
        size_t requiredBytes = 0;
        if (!checkedMul(static_cast<size_t>(width), static_cast<size_t>(height), pixelCount) || !checkedMul(pixelCount, 4u, requiredBytes) ||
            requiredBytes > dataSize - dataOffset) {
            return false;
        }
        out.width = width;
        out.height = height;
        out.isBC5Normal = false;
        out.rgba.resize(requiredBytes);
        const bool isBGRA = (rMask == 0x00FF0000u);
        const uint8_t* src = rawData + dataOffset;
        for (uint32_t y = 0; y < height; ++y) {
            const uint32_t dstY = height - 1 - y;
            for (uint32_t x = 0; x < width; ++x) {
                const uint8_t* s = src + (static_cast<size_t>(y) * width + x) * 4;
                uint8_t* d = out.rgba.data() + (static_cast<size_t>(dstY) * width + x) * 4;
                if (isBGRA) {
                    d[0] = s[2];
                    d[1] = s[1];
                    d[2] = s[0];
                    d[3] = s[3];
                } else {
                    d[0] = s[0];
                    d[1] = s[1];
                    d[2] = s[2];
                    d[3] = s[3];
                }
            }
        }
        return true;
    }

    return false;
}

bool decodeDDSFile(const std::string& path, DecodedImage& out) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        return false;
    }
    const std::streamsize fileSize = file.tellg();
    constexpr std::streamsize kMaxDdsFileSize = 256ll * 1024 * 1024;
    if (fileSize < 128 || fileSize > kMaxDdsFileSize) {
        return false;
    }
    file.seekg(0, std::ios::beg);
    std::vector<uint8_t> data(static_cast<size_t>(fileSize));
    if (!file.read(reinterpret_cast<char*>(data.data()), fileSize)) {
        return false;
    }
    return decodeDDSMemory(data.data(), data.size(), out);
}

// ---------------------------------------------------------------------------
// Case-insensitive texture resolver & cached GPU uploader
// ---------------------------------------------------------------------------

class TextureRegistry {
public:
    explicit TextureRegistry(const fs::path& fbxDir, LoadingTask* task = nullptr) : fbxDir_(fbxDir), task_(task) {
        indexDirectory(fbxDir);
        const fs::path texDir = fbxDir / "Textures";
        std::error_code ec;
        if (fs::exists(texDir, ec) && fs::is_directory(texDir, ec)) {
            indexDirectory(texDir);
        }
    }

    TexturePtr get(const ufbx_texture* tex, TextureMode mode) {
        if (!tex) {
            return nullptr;
        }

        const std::string key = resolveTextureKey(tex);
        if (key.empty()) {
            return nullptr;
        }

        const std::string cacheKey = key + "#" + std::to_string(static_cast<int>(mode));
        if (auto it = glCache_.find(cacheKey); it != glCache_.end()) {
            return it->second;
        }

        const DecodedImage* img = decodeCached(tex, key);
        if (!img || img->width == 0 || img->height == 0 || img->rgba.empty()) {
            glCache_.emplace(cacheKey, nullptr);
            return nullptr;
        }

        TexturePtr texture = upload(*img, mode, task_);
        glCache_.emplace(cacheKey, texture);
        return texture;
    }

    bool hasNonZeroChannel(const ufbx_texture* tex, int channel) {
        if (!tex || channel < 0 || channel >= 4) {
            return false;
        }
        const std::string key = resolveTextureKey(tex);
        if (key.empty()) {
            return false;
        }
        const DecodedImage* img = decodeCached(tex, key);
        if (!img || img->rgba.empty()) {
            return false;
        }
        const size_t pixelCount = static_cast<size_t>(img->width) * img->height;
        for (size_t i = 0; i < pixelCount; ++i) {
            if (img->rgba[i * 4 + channel] > 0) {
                return true;
            }
        }
        return false;
    }

    bool hasPartialAlpha(const ufbx_texture* tex) {
        if (!tex) {
            return false;
        }
        const std::string key = resolveTextureKey(tex);
        if (key.empty()) {
            return false;
        }
        const DecodedImage* img = decodeCached(tex, key);
        if (!img || img->rgba.empty()) {
            return false;
        }
        uint8_t minA = 255;
        uint8_t maxA = 0;
        const size_t pixelCount = static_cast<size_t>(img->width) * img->height;
        for (size_t i = 0; i < pixelCount; ++i) {
            const uint8_t a = img->rgba[i * 4 + 3];
            minA = std::min(minA, a);
            maxA = std::max(maxA, a);
        }
        return maxA > 0 && minA < 250;
    }

    // Clear CPU-side decoded image buffers once all materials are built.
    void clearCpuCache() {
        cpuCache_.clear();
    }

private:
    void indexDirectory(const fs::path& dir) {
        std::error_code ec;
        if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) {
            return;
        }
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (entry.is_regular_file(ec)) {
                const std::string key = toLowerAscii(entry.path().filename().string());
                basenameLookup_.emplace(key, entry.path().string());
            }
        }
    }

    std::string resolvePath(const ufbx_texture* tex) const {
        const char* candidates[2] = {
            tex->filename.data ? tex->filename.data : "",
            tex->relative_filename.data ? tex->relative_filename.data : "",
        };

        const fs::path allowedRoot = fs::path(getSourceRoot());

        for (const char* raw : candidates) {
            if (!raw[0])
                continue;
            const std::string normalized = normalizePathSeparators(raw);
            const fs::path p(normalized);
            if (!p.is_absolute() && !p.has_root_name()) {
                if (auto resolved = resolveContained(normalized, fbxDir_, allowedRoot)) {
                    return resolved->string();
                }
            }
            const std::string baseLower = toLowerAscii(p.filename().string());
            if (auto it = basenameLookup_.find(baseLower); it != basenameLookup_.end()) {
                std::error_code ec;
                const fs::path candidate = fs::weakly_canonical(it->second, ec);
                const fs::path rootC = fs::weakly_canonical(allowedRoot, ec);
                if (!ec && !candidate.empty() && !rootC.empty()) {
                    const fs::path rel = candidate.lexically_relative(rootC);
                    if (!rel.empty() && *rel.begin() != ".." && fs::is_regular_file(candidate, ec) && !ec) {
                        return candidate.string();
                    }
                }
            }
        }
        return {};
    }

    std::string resolveTextureKey(const ufbx_texture* tex) const {
        const std::string resolved = resolvePath(tex);
        if (!resolved.empty()) {
            return resolved;
        }
        if (tex && tex->content.data && tex->content.size > 0) {
            return "embedded://" + std::to_string(reinterpret_cast<uintptr_t>(tex->content.data)) + ":" + std::to_string(tex->content.size);
        }
        return {};
    }

    const DecodedImage* decodeCached(const ufbx_texture* tex, const std::string& key) {
        if (auto it = cpuCache_.find(key); it != cpuCache_.end()) {
            return &it->second;
        }

        DecodedImage img;
        bool ok = false;
        if (key.rfind("embedded://", 0) == 0) {
            if (tex && tex->content.data && tex->content.size > 0) {
                const auto* bytes = static_cast<const uint8_t*>(tex->content.data);
                const size_t size = tex->content.size;
                if (size >= 4 && readU32LE(bytes) == kDdsMagic) {
                    ok = decodeDDSMemory(bytes, size, img);
                } else if (size <= static_cast<size_t>(std::numeric_limits<int>::max())) {
                    stbi_set_flip_vertically_on_load(true);
                    int w = 0;
                    int h = 0;
                    int comp = 0;
                    unsigned char* pixels = stbi_load_from_memory(bytes, static_cast<int>(size), &w, &h, &comp, 4);
                    if (pixels && w > 0 && h > 0) {
                        img.width = static_cast<uint32_t>(w);
                        img.height = static_cast<uint32_t>(h);
                        img.rgba.assign(pixels, pixels + static_cast<size_t>(w) * h * 4);
                        stbi_image_free(pixels);
                        ok = true;
                    }
                }
            }
        } else if (hasDdsExtension(key)) {
            ok = decodeDDSFile(key, img);
        } else {
            stbi_set_flip_vertically_on_load(true);
            int w = 0;
            int h = 0;
            int comp = 0;
            unsigned char* pixels = stbi_load(key.c_str(), &w, &h, &comp, 4);
            if (pixels && w > 0 && h > 0) {
                img.width = static_cast<uint32_t>(w);
                img.height = static_cast<uint32_t>(h);
                img.rgba.assign(pixels, pixels + static_cast<size_t>(w) * h * 4);
                stbi_image_free(pixels);
                ok = true;
            }
        }

        if (!ok) {
            std::cerr << "[Warning] FBX: failed to decode texture: " << key << '\n';
            return nullptr;
        }

        auto [it, inserted] = cpuCache_.emplace(key, std::move(img));
        return &it->second;
    }

    static TexturePtr finishUpload(std::vector<uint8_t> bytes, int w, int h, TextureFormat format, LoadingTask* task) {
        if (!task) {
            return Texture::fromMemory(bytes.data(), w, h, format, true);
        }
        auto tex = std::make_shared<Texture>();
        task->enqueueMainThread([tex, data = std::move(bytes), w, h, format]() -> VoidResult {
            if (auto uploaded = Texture::fromMemory(data.data(), w, h, format, true)) {
                tex->swapWith(*uploaded);
            }
            return {};
        });
        return tex;
    }

    static TexturePtr upload(const DecodedImage& img, TextureMode mode, LoadingTask* task) {
        const size_t pixelCount = static_cast<size_t>(img.width) * img.height;
        const int w = static_cast<int>(img.width);
        const int h = static_cast<int>(img.height);

        if (mode == TextureMode::AlbedoCutout || mode == TextureMode::AlbedoTranslucent) {
            uint8_t maxAlpha = 0;
            for (size_t i = 0; i < pixelCount; ++i) {
                maxAlpha = std::max(maxAlpha, img.rgba[i * 4 + 3]);
            }

            if (maxAlpha == 0) {
                // Solid Bistro assets (e.g., tablecloths, labels) sometimes store all-zero alpha in DXT5.
                std::vector<uint8_t> opaque(img.rgba);
                for (size_t i = 0; i < pixelCount; ++i) {
                    opaque[i * 4 + 3] = 255;
                }
                return finishUpload(std::move(opaque), w, h, TextureFormat::RGBA8, task);
            }
            if (mode == TextureMode::AlbedoCutout) {
                // Binarize cutout alpha so foliage/ironwork/curtains stay in the opaque pass with depth, shadows, and SSAO.
                std::vector<uint8_t> cutout(img.rgba);
                for (size_t i = 0; i < pixelCount; ++i) {
                    cutout[i * 4 + 3] = (cutout[i * 4 + 3] >= 128) ? 255 : 0;
                }
                return finishUpload(std::move(cutout), w, h, TextureFormat::RGBA8, task);
            }
            return finishUpload(std::vector<uint8_t>(img.rgba), w, h, TextureFormat::RGBA8, task);
        }
        if (mode == TextureMode::NormalRGB) {
            std::vector<uint8_t> rgb(pixelCount * 3);
            for (size_t i = 0; i < pixelCount; ++i) {
                rgb[i * 3 + 0] = img.rgba[i * 4 + 0];
                rgb[i * 3 + 1] = img.rgba[i * 4 + 1];
                rgb[i * 3 + 2] = img.rgba[i * 4 + 2];
            }
            return finishUpload(std::move(rgb), w, h, TextureFormat::RGB8, task);
        }

        const int ch = (mode == TextureMode::ChannelR) ? 0 : (mode == TextureMode::ChannelG ? 1 : 2);
        std::vector<uint8_t> single(pixelCount);
        for (size_t i = 0; i < pixelCount; ++i) {
            single[i] = img.rgba[i * 4 + ch];
        }
        return finishUpload(std::move(single), w, h, TextureFormat::R8, task);
    }

    fs::path fbxDir_;
    LoadingTask* task_ = nullptr;
    std::unordered_map<std::string, std::string> basenameLookup_;
    std::unordered_map<std::string, DecodedImage> cpuCache_;
    std::unordered_map<std::string, TexturePtr> glCache_;
};

// ---------------------------------------------------------------------------
// Conversion helpers
// ---------------------------------------------------------------------------

glm::mat4 toGlmMat4(const ufbx_matrix& m) {
    glm::mat4 out(1.0f);
    for (int col = 0; col < 3; ++col) {
        out[col][0] = static_cast<float>(m.cols[col].x);
        out[col][1] = static_cast<float>(m.cols[col].y);
        out[col][2] = static_cast<float>(m.cols[col].z);
        out[col][3] = 0.0f;
    }
    out[3][0] = static_cast<float>(m.cols[3].x);
    out[3][1] = static_cast<float>(m.cols[3].y);
    out[3][2] = static_cast<float>(m.cols[3].z);
    out[3][3] = 1.0f;
    return out;
}

void decomposeTransform(const glm::mat4& m, glm::vec3& pos, glm::quat& rot, glm::vec3& scale) {
    pos = glm::vec3(m[3]);
    glm::vec3 col0(m[0]);
    glm::vec3 col1(m[1]);
    glm::vec3 col2(m[2]);

    scale = glm::vec3(glm::length(col0), glm::length(col1), glm::length(col2));
    if (scale.x < 1e-6f || scale.y < 1e-6f || scale.z < 1e-6f) {
        rot = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    glm::mat3 rotMat(col0 / scale.x, col1 / scale.y, col2 / scale.z);
    if (glm::determinant(rotMat) < 0.0f) {
        scale.x = -scale.x;
        rotMat[0] = -rotMat[0];
    }
    rot = glm::normalize(glm::quat_cast(rotMat));
}

TexturePtr makeDeferredSolidColor(LoadingTask* task, const glm::vec3& color) {
    if (!task) {
        return nullptr;
    }
    auto tex = std::make_shared<Texture>();
    task->enqueueMainThread([tex, color]() -> VoidResult {
        if (auto solid = Texture::solidColor(color)) {
            tex->swapWith(*solid);
        }
        return {};
    });
    return tex;
}

std::shared_ptr<PbrMaterial> buildMaterial(const ufbx_material* mat, TextureRegistry& textures, const std::shared_ptr<Shader>& shader,
                                           LoadingTask* task) {
    if (!mat) {
        if (task) {
            return std::make_shared<PbrMaterial>(shader, glm::vec3(0.8f), 0.0f, 0.7f, 1.0f, makeDeferredSolidColor(task, glm::vec3(0.8f)),
                                                 makeDeferredSolidColor(task, glm::vec3(0.0f)), makeDeferredSolidColor(task, glm::vec3(0.7f)),
                                                 makeDeferredSolidColor(task, glm::vec3(1.0f)),
                                                 makeDeferredSolidColor(task, glm::vec3(0.5f, 0.5f, 1.0f)));
        }
        return std::make_shared<PbrMaterial>(shader, glm::vec3(0.8f), 0.0f, 0.7f);
    }

    glm::vec3 albedoColor(1.0f);
    if (mat->pbr.base_color.has_value) {
        albedoColor = glm::vec3(static_cast<float>(mat->pbr.base_color.value_vec4.x), static_cast<float>(mat->pbr.base_color.value_vec4.y),
                                static_cast<float>(mat->pbr.base_color.value_vec4.z));
    } else if (mat->fbx.diffuse_color.has_value) {
        albedoColor = glm::vec3(static_cast<float>(mat->fbx.diffuse_color.value_vec4.x), static_cast<float>(mat->fbx.diffuse_color.value_vec4.y),
                                static_cast<float>(mat->fbx.diffuse_color.value_vec4.z));
    }

    const std::string lowerName =
        (mat->name.data && mat->name.length > 0) ? toLowerAscii(std::string(mat->name.data, mat->name.length)) : std::string{};
    const bool isGlass =
        lowerName.find("glass") != std::string::npos || lowerName.find("window") != std::string::npos || lowerName.find("wine") != std::string::npos;

    const ufbx_texture* albedoTex = mat->pbr.base_color.texture ? mat->pbr.base_color.texture : mat->fbx.diffuse_color.texture;
    const ufbx_texture* normalTex = mat->pbr.normal_map.texture ? mat->pbr.normal_map.texture
                                                                : (mat->fbx.normal_map.texture ? mat->fbx.normal_map.texture : mat->fbx.bump.texture);
    const ufbx_texture* specTex = mat->fbx.specular_color.texture ? mat->fbx.specular_color.texture : mat->pbr.specular_color.texture;

    const TextureMode albedoMode = isGlass ? TextureMode::AlbedoTranslucent : TextureMode::AlbedoCutout;
    TexturePtr albedoTexObj = textures.get(albedoTex, albedoMode);
    TexturePtr normalTexObj = textures.get(normalTex, TextureMode::NormalRGB);

    // Bistro convention: *_Specular.dds packs R=AO, G=Roughness, B=Metalness.
    TexturePtr aoTexObj = mat->pbr.ambient_occlusion.texture ? textures.get(mat->pbr.ambient_occlusion.texture, TextureMode::ChannelR) : nullptr;
    TexturePtr roughnessTexObj = mat->pbr.roughness.texture ? textures.get(mat->pbr.roughness.texture, TextureMode::ChannelR) : nullptr;
    TexturePtr metallicTexObj = mat->pbr.metalness.texture ? textures.get(mat->pbr.metalness.texture, TextureMode::ChannelR) : nullptr;

    if (specTex) {
        // Bistro's *_Specular.dds files have an unbaked all-zero R channel; keep white AO fallback in that case.
        if (!aoTexObj && textures.hasNonZeroChannel(specTex, 0))
            aoTexObj = textures.get(specTex, TextureMode::ChannelR);
        if (!roughnessTexObj)
            roughnessTexObj = textures.get(specTex, TextureMode::ChannelG);
        if (!metallicTexObj)
            metallicTexObj = textures.get(specTex, TextureMode::ChannelB);
    }

    const float roughnessFactor = mat->pbr.roughness.has_value ? static_cast<float>(mat->pbr.roughness.value_real) : 0.6f;
    const float metallicFactor = mat->pbr.metalness.has_value ? static_cast<float>(mat->pbr.metalness.value_real) : 0.0f;

    // Maya/FBX Bistro sets fbx.transparency_factor = 1.0 even on opaque surfaces,
    // so only honour explicit PBR opacity values or non-zero fbx.transparency_color
    // (alpha cutout/translucency can also come from albedo.a).
    float opacity = 1.0f;
    if (mat->pbr.opacity.has_value && !mat->pbr.opacity.texture) {
        opacity = glm::clamp(static_cast<float>(mat->pbr.opacity.value_real), 0.0f, 1.0f);
    } else if (mat->fbx.transparency_color.has_value) {
        const float factor =
            mat->fbx.transparency_factor.has_value ? glm::clamp(static_cast<float>(mat->fbx.transparency_factor.value_real), 0.0f, 1.0f) : 1.0f;
        const glm::vec3 transColor(static_cast<float>(mat->fbx.transparency_color.value_vec4.x),
                                   static_cast<float>(mat->fbx.transparency_color.value_vec4.y),
                                   static_cast<float>(mat->fbx.transparency_color.value_vec4.z));
        const float transLum = glm::dot(transColor, glm::vec3(0.2126f, 0.7152f, 0.0722f)) * factor;
        if (transLum > 0.001f) {
            opacity = glm::clamp(1.0f - transLum, 0.0f, 1.0f);
        }
    }

    const bool thinSurface = lowerName.find("foliage") != std::string::npos || lowerName.find("leaf") != std::string::npos ||
                             lowerName.find("leaves") != std::string::npos || lowerName.find("flower") != std::string::npos ||
                             lowerName.find("ivy") != std::string::npos || lowerName.find("plant") != std::string::npos ||
                             lowerName.find("tree") != std::string::npos || lowerName.find("curtain") != std::string::npos ||
                             lowerName.find("banner") != std::string::npos || lowerName.find("awning") != std::string::npos;
    const bool doubleSided = ufbx_find_bool(&mat->props, "DoubleSided", false) || thinSurface || isGlass || textures.hasPartialAlpha(albedoTex);

    if (task) {
        if (!albedoTexObj)
            albedoTexObj = makeDeferredSolidColor(task, albedoColor);
        if (!metallicTexObj)
            metallicTexObj = makeDeferredSolidColor(task, glm::vec3(metallicFactor));
        if (!roughnessTexObj)
            roughnessTexObj = makeDeferredSolidColor(task, glm::vec3(roughnessFactor));
        if (!aoTexObj)
            aoTexObj = makeDeferredSolidColor(task, glm::vec3(1.0f));
        if (!normalTexObj)
            normalTexObj = makeDeferredSolidColor(task, glm::vec3(0.5f, 0.5f, 1.0f));
    }

    return std::make_shared<PbrMaterial>(shader, albedoColor, metallicFactor, roughnessFactor, 1.0f, std::move(albedoTexObj),
                                         std::move(metallicTexObj), std::move(roughnessTexObj), std::move(aoTexObj), std::move(normalTexObj), opacity,
                                         1.0f, doubleSided);
}

std::shared_ptr<Mesh> buildMeshFromPart(const ufbx_mesh* fbxMesh, const ufbx_mesh_part& part, LoadingTask* task) {
    if (part.num_triangles == 0) {
        return nullptr;
    }

    const size_t maxTriIndices = fbxMesh->max_face_triangles * 3;
    std::vector<uint32_t> triIndices(maxTriIndices);

    std::vector<Vertex> expanded;
    expanded.reserve(part.num_triangles * 3);

    const bool hasNormal = fbxMesh->vertex_normal.exists;
    const bool hasUv = fbxMesh->vertex_uv.exists;
    const bool hasTangent = fbxMesh->vertex_tangent.exists;

    for (size_t fi = 0; fi < part.face_indices.count; ++fi) {
        const ufbx_face face = fbxMesh->faces.data[part.face_indices.data[fi]];
        const uint32_t numTris = ufbx_triangulate_face(triIndices.data(), maxTriIndices, fbxMesh, face);
        for (uint32_t i = 0; i < numTris * 3; ++i) {
            const uint32_t corner = triIndices[i];
            Vertex v{};
            const ufbx_vec3 p = ufbx_get_vertex_vec3(&fbxMesh->vertex_position, corner);
            v.Position = glm::vec3(static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z));

            if (hasNormal) {
                const ufbx_vec3 n = ufbx_get_vertex_vec3(&fbxMesh->vertex_normal, corner);
                v.Normal = glm::vec3(static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z));
            } else {
                v.Normal = glm::vec3(0.0f, 1.0f, 0.0f);
            }

            if (hasUv) {
                const ufbx_vec2 uv = ufbx_get_vertex_vec2(&fbxMesh->vertex_uv, corner);
                v.TexCoords = glm::vec2(static_cast<float>(uv.x), static_cast<float>(uv.y));
            }

            if (hasTangent) {
                const ufbx_vec3 t = ufbx_get_vertex_vec3(&fbxMesh->vertex_tangent, corner);
                v.Tangent = glm::vec3(static_cast<float>(t.x), static_cast<float>(t.y), static_cast<float>(t.z));
            }
            expanded.push_back(v);
        }
    }

    if (expanded.empty()) {
        return nullptr;
    }

    auto mesh = std::make_shared<Mesh>();
    mesh->indices.resize(expanded.size());

    ufbx_vertex_stream streams[1] = {{expanded.data(), expanded.size(), sizeof(Vertex)}};
    ufbx_error indexErr{};
    const size_t numUnique = ufbx_generate_indices(streams, 1, mesh->indices.data(), mesh->indices.size(), nullptr, &indexErr);
    if (numUnique == 0) {
        return nullptr;
    }

    mesh->vertices.assign(expanded.begin(), expanded.begin() + static_cast<std::ptrdiff_t>(numUnique));

    if (!isValidTriangleList(mesh->indices, mesh->vertices.size())) {
        return nullptr;
    }

    if (!hasTangent) {
        calculateMeshTangents(mesh->vertices, mesh->indices);
    }

    mesh->indexCount = static_cast<unsigned int>(mesh->indices.size());
    if (task) {
        task->enqueueMainThread([mesh]() -> VoidResult {
            mesh->setup();
            return {};
        });
    } else {
        mesh->setup();
    }
    return mesh;
}

struct ModelCacheKey {
    const ufbx_mesh* mesh;
    std::vector<const ufbx_material*> materials;

    bool operator==(const ModelCacheKey& other) const {
        return mesh == other.mesh && materials == other.materials;
    }
};

struct ModelCacheKeyHash {
    size_t operator()(const ModelCacheKey& key) const {
        size_t h = std::hash<const void*>{}(key.mesh);
        for (const auto* mat : key.materials) {
            h ^= std::hash<const void*>{}(mat) + 0x9e3779b9u + (h << 6) + (h >> 2);
        }
        return h;
    }
};

struct UfbxSceneDeleter {
    void operator()(ufbx_scene* scene) const {
        if (scene) {
            ufbx_free_scene(scene);
        }
    }
};

} // namespace

FBXParseResult loadSceneFBXImpl(const std::string& filePath, std::shared_ptr<Shader> pbrShader, LoadingTask* task) {
    FBXParseResult result;

    if (!pbrShader) {
        std::cerr << "[Error] FBX: A PBR shader is required\n";
        return result;
    }

    std::error_code existsEc;
    if (!fs::exists(filePath, existsEc) || existsEc) {
        std::cerr << "[Error] FBX: File not found: " << filePath << '\n';
        return result;
    }

    if (task) {
        task->setStage("Parsing FBX");
        task->setCurrentAsset(fs::path(filePath).filename().string());
    }

    ufbx_load_opts opts{};
    opts.target_axes = ufbx_axes_right_handed_y_up;
    opts.target_unit_meters = 1.0f;
    opts.space_conversion = UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY;
    opts.generate_missing_normals = true;
    opts.ignore_animation = true;

    ufbx_error error{};
    std::unique_ptr<ufbx_scene, UfbxSceneDeleter> scene(ufbx_load_file(filePath.c_str(), &opts, &error));
    if (!scene) {
        std::cerr << "[Error] FBX: Failed to load '" << filePath << "': " << error.description.data << '\n';
        return result;
    }

    TextureRegistry textures(fs::path(filePath).parent_path(), task);
    std::unordered_map<const ufbx_material*, std::shared_ptr<PbrMaterial>> materialCache;
    std::shared_ptr<PbrMaterial> defaultMaterial;
    std::unordered_map<ModelCacheKey, std::shared_ptr<Model>, ModelCacheKeyHash> modelCache;

    auto getMaterial = [&](const ufbx_material* mat) -> std::shared_ptr<PbrMaterial> {
        if (!mat) {
            if (!defaultMaterial) {
                defaultMaterial = buildMaterial(nullptr, textures, pbrShader, task);
            }
            return defaultMaterial;
        }
        if (auto it = materialCache.find(mat); it != materialCache.end()) {
            return it->second;
        }
        auto created = buildMaterial(mat, textures, pbrShader, task);
        materialCache.emplace(mat, created);
        return created;
    };

    const int totalNodes = static_cast<int>(scene->nodes.count);
    for (size_t ni = 0; ni < scene->nodes.count; ++ni) {
        if (task) {
            if (task->isCancelled()) {
                textures.clearCpuCache();
                return {};
            }
            if ((ni & 31u) == 0u) {
                task->setStage("Loading FBX meshes & textures");
                task->setItemCounts(static_cast<int>(ni), std::max(1, totalNodes));
            }
        }
        const ufbx_node* node = scene->nodes.data[ni];
        if (!node || !node->visible) {
            continue;
        }

        if (node->mesh) {
            const ufbx_mesh* fbxMesh = node->mesh;

            ModelCacheKey cacheKey;
            cacheKey.mesh = fbxMesh;
            cacheKey.materials.reserve(node->materials.count);
            for (size_t mi = 0; mi < node->materials.count; ++mi) {
                cacheKey.materials.push_back(node->materials.data[mi]);
            }

            std::shared_ptr<Model> model;
            if (auto it = modelCache.find(cacheKey); it != modelCache.end()) {
                model = it->second;
            } else {
                std::vector<SubMesh> subMeshes;
                for (size_t pi = 0; pi < fbxMesh->material_parts.count; ++pi) {
                    const ufbx_mesh_part& part = fbxMesh->material_parts.data[pi];
                    auto mesh = buildMeshFromPart(fbxMesh, part, task);
                    if (!mesh) {
                        continue;
                    }

                    const ufbx_material* fbxMat = nullptr;
                    if (part.index < node->materials.count) {
                        fbxMat = node->materials.data[part.index];
                    } else if (part.index < fbxMesh->materials.count) {
                        fbxMat = fbxMesh->materials.data[part.index];
                    }

                    subMeshes.emplace_back(std::move(mesh), getMaterial(fbxMat));
                }

                if (!subMeshes.empty()) {
                    model = std::make_shared<Model>(std::move(subMeshes));
                    model->calculateBounds();
                    modelCache.emplace(std::move(cacheKey), model);
                }
            }

            if (model) {
                auto obj = std::make_shared<Object>(std::move(model));
                decomposeTransform(toGlmMat4(node->geometry_to_world), obj->position, obj->rotation, obj->scale);
                if (node->name.data && node->name.length > 0) {
                    obj->setName(std::string(node->name.data, node->name.length));
                    obj->addGroup(obj->getName());
                }
                result.objects.push_back(std::move(obj));
            }
        }

        if (node->light) {
            const ufbx_light* lightData = node->light;
            const glm::vec3 color(static_cast<float>(lightData->color.x), static_cast<float>(lightData->color.y),
                                  static_cast<float>(lightData->color.z));
            const float intensity = static_cast<float>(lightData->intensity);

            glm::vec3 pos(0.0f);
            glm::quat rot(1.0f, 0.0f, 0.0f, 0.0f);
            glm::vec3 scale(1.0f);
            decomposeTransform(toGlmMat4(node->node_to_world), pos, rot, scale);

            if (lightData->type == UFBX_LIGHT_DIRECTIONAL) {
                const ufbx_vec3 worldDir = ufbx_transform_direction(&node->node_to_world, lightData->local_direction);
                glm::vec3 dir(static_cast<float>(worldDir.x), static_cast<float>(worldDir.y), static_cast<float>(worldDir.z));
                auto dirLight = std::make_shared<DirLight>();
                dirLight->position = pos;
                dirLight->rotation = (glm::length(dir) > 1e-6f) ? lookRotation(glm::normalize(dir)) : rot;
                dirLight->color = color;
                dirLight->diffuse = color;
                dirLight->intensity = intensity;
                result.lights.push_back(std::move(dirLight));
            } else if (lightData->type == UFBX_LIGHT_POINT) {
                auto pointLight = std::make_shared<PbrPointLight>(pos, color, intensity);
                result.lights.push_back(std::move(pointLight));
            }
        }
    }

    textures.clearCpuCache();
    return result;
}

FBXParseResult loadSceneFBX(const std::string& filePath, std::shared_ptr<Shader> pbrShader) {
    return loadSceneFBXImpl(filePath, std::move(pbrShader), nullptr);
}

FBXParseResult loadSceneFBXAsync(const std::string& filePath, std::shared_ptr<Shader> pbrShader, LoadingTask& task) {
    return loadSceneFBXImpl(filePath, std::move(pbrShader), &task);
}

} // namespace knot
