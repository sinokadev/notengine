#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <knot/error.h>

namespace knot {

/** @brief Engine-wide opaque identifier assigned to each Texture instance. */
using TextureId = std::uint64_t;

/** @brief Graphics-API-independent texture dimensionality. */
enum class TextureType : std::uint8_t {
    Texture2D,
    TextureCube,
    Texture2DArray,
    TextureCubeArray,
};

/** @brief Graphics-API-independent pixel storage format. */
enum class TextureFormat : std::uint8_t {
    RGBA8,
    SRGB8_ALPHA8,
    RGB8,
    RG8,
    R8,
    RGBA16F,
    RGB16F,
    RG16F,
    R16F,
    RGBA32F,
    Depth24,
    Depth32F,
};

/** @brief Graphics-API-independent pixel data type used when uploading CPU memory. */
enum class TexturePixelType : std::uint8_t {
    UnsignedByte,
    HalfFloat,
    Float,
    UnsignedInt,
};

/** @brief Graphics-API-independent texture sampling filter. */
enum class TextureFilter : std::uint8_t {
    Nearest,
    Linear,
    LinearMipmapLinear,
    NearestMipmapNearest,
};

/** @brief Graphics-API-independent texture coordinate wrapping mode. */
enum class TextureWrap : std::uint8_t {
    Repeat,
    ClampToEdge,
    ClampToBorder,
    MirroredRepeat,
};

/** @brief Creation parameters for a Texture object. */
struct TextureDesc {
    TextureType type = TextureType::Texture2D;
    TextureFormat format = TextureFormat::RGBA8;
    int width = 1;
    int height = 1;
    int layers = 1;
    TextureFilter minFilter = TextureFilter::LinearMipmapLinear;
    TextureFilter magFilter = TextureFilter::Linear;
    TextureWrap wrapS = TextureWrap::Repeat;
    TextureWrap wrapT = TextureWrap::Repeat;
    TextureWrap wrapR = TextureWrap::ClampToEdge;
    bool generateMipmaps = true;
    float maxAnisotropy = 8.0f;
};

/** @brief CPU-decoded image payload produced on a worker thread for deferred main-thread GPU upload. */
struct StagedTexture {
    int width = 0;
    int height = 0;
    TextureFormat format = TextureFormat::RGBA8;
    bool generateMipmaps = true;
    std::vector<std::uint8_t> pixels;

    bool isValid() const {
        return width > 0 && height > 0 && !pixels.empty();
    }
};

class Shader;

/**
 * @brief Graphics-API-independent texture resource with engine-owned ID, RAII lifetime,
 *        low-overhead in-place updates, O(1) backing replacement, and GPU-side blending.
 */
class Texture {
public:
    /** @brief Internal storage handle shared to enable O(1) replaceWith()/swapWith(). */
    struct Storage;

    Texture();
    ~Texture();

    Texture(const Texture&) = delete;
    Texture& operator=(const Texture&) = delete;
    Texture(Texture&& other) noexcept;
    Texture& operator=(Texture&& other) noexcept;

    /** @brief Reports whether this texture references a valid GPU resource. */
    bool isValid() const;

    /** @brief Returns the engine-assigned unique texture identifier. */
    TextureId getId() const {
        return id;
    }

    /** @brief Returns the texture creation descriptor. */
    const TextureDesc& getDesc() const;

    /** @brief Returns the texture width in pixels (0 if invalid). */
    int getWidth() const;

    /** @brief Returns the texture height in pixels (0 if invalid). */
    int getHeight() const;

    /** @brief Returns the texture type. */
    TextureType getType() const;

    /** @brief Returns the texture pixel format. */
    TextureFormat getFormat() const;

    /** @brief Returns true if this texture was created as a fallback solid color (linear data). */
    bool isFallback() const;

    /** @brief Returns the underlying graphics backend handle (OpenGL object ID).
     *  @note Intended for engine/backend code; game code should pass std::shared_ptr<Texture>. */
    unsigned int getNativeHandle() const;

    /** @brief Updates the full base mip level in-place without reallocating GPU storage. */
    VoidResult update(const void* data, TexturePixelType pixelType = TexturePixelType::UnsignedByte, bool rebuildMipmaps = false);

    /** @brief Updates a rectangular region of a 2D texture in-place without reallocating GPU storage. */
    VoidResult updateRegion(int x, int y, int width, int height, const void* data, TexturePixelType pixelType = TexturePixelType::UnsignedByte,
                            int level = 0);

    /** @brief Rewrites a 1x1 RGBA8 texture in-place from a linear RGB color (zero reallocation). */
    VoidResult updateSolidColor(const glm::vec3& color);

    /** @brief Regenerates mipmaps for this texture. */
    VoidResult generateMipmaps();

    /** @brief Exports a 2D texture to an image file.
     *  @details Determines the output format from the file extension (case-insensitive):
     *           `.png`, `.jpg`/`.jpeg`, `.bmp`, `.tga`, `.hdr`, and `.exr`.
     *           Missing parent directories are created automatically.
     *  @param path Output file path.
     *  @param flipVertically Flip rows vertically (OpenGL bottom-left origin to top-left image origin).
     *  @return Success or an error describing why export failed. */
    VoidResult saveToFile(const std::string& path, bool flipVertically = true) const;

    /** @brief Replaces this texture's backing GPU storage with @p other's in O(1) time.
     *  @details Performs zero GPU allocation or pixel upload; all existing references to this
     *           Texture object immediately observe the new image. */
    VoidResult replaceWith(const std::shared_ptr<Texture>& other);

    /** @brief Swaps backing GPU storage with @p other in O(1) time. */
    void swapWith(Texture& other) noexcept;

    /** @brief Blends @p a and @p b on the GPU by factor @p t into this pre-allocated texture.
     *  @details Zero CPU readback and zero GPU allocation when formats and dimensions match. */
    VoidResult mixFrom(const std::shared_ptr<Texture>& a, const std::shared_ptr<Texture>& b, float t, bool rebuildMipmaps = false);

    /** @brief Blends two textures on the GPU into a pre-allocated destination texture. */
    static VoidResult mix(const std::shared_ptr<Texture>& a, const std::shared_ptr<Texture>& b, float t, const std::shared_ptr<Texture>& dst,
                          bool rebuildMipmaps = false);

    /** @brief Allocates a new texture matching @p a and writes the GPU-blended result of @p a and @p b. */
    static std::shared_ptr<Texture> createMixed(const std::shared_ptr<Texture>& a, const std::shared_ptr<Texture>& b, float t,
                                                bool rebuildMipmaps = false);

    /** @brief Allocates an empty GPU texture described by @p desc. */
    static std::shared_ptr<Texture> createEmpty(const TextureDesc& desc);

    /** @brief Decodes an image file on the CPU without touching OpenGL (safe to call on worker threads). */
    static Result<StagedTexture> stageFromFile(const std::string& path, bool generateMipmaps = true);

    /** @brief Uploads a CPU-decoded StagedTexture to OpenGL on the main thread. */
    static std::shared_ptr<Texture> fromStaged(const StagedTexture& staged);

    /** @brief Creates a 2D texture from CPU pixel memory. */
    static std::shared_ptr<Texture> fromMemory(const void* data, const TextureDesc& desc,
                                               TexturePixelType pixelType = TexturePixelType::UnsignedByte);

    /** @brief Convenience factory for an 8-bit 2D texture from CPU memory. */
    static std::shared_ptr<Texture> fromMemory(const void* data, int width, int height, TextureFormat format = TextureFormat::RGBA8,
                                               bool generateMipmaps = true);

    /** @brief Creates a 1x1 solid-color RGBA8 texture from a linear RGB color. */
    static std::shared_ptr<Texture> solidColor(const glm::vec3& color);

    /** @brief Creates a 1x1x6 solid-color RGBA16F cubemap from a linear RGB color. */
    static std::shared_ptr<Texture> solidCubeMap(const glm::vec3& color);

    /** @brief Loads an LDR image file as an RGBA8 mipmapped 2D texture (magenta fallback on failure). */
    static std::shared_ptr<Texture> fromFile(const std::string& path, bool generateMipmaps = true);

    /** @brief Loads an HDR (.hdr or .exr) image file as an RGBA16F 2D texture, or nullptr on failure. */
    static std::shared_ptr<Texture> fromHDRFile(const std::string& path);

    /** @brief Wraps an existing backend texture handle inside a Texture object. */
    static std::shared_ptr<Texture> wrapNative(unsigned int nativeHandle, const TextureDesc& desc, bool ownsHandle = true);

private:
    explicit Texture(std::shared_ptr<Storage> storage);

    TextureId id = 0;
    std::shared_ptr<Storage> storage;
    friend class TextureManager;
};

/**
 * @brief Process-wide manager for texture IDs, binding unit allocation (collision prevention),
 *        and shared GPU utility pipelines (such as compute-shader texture mixing).
 */
class TextureManager {
public:
    /** @brief First texture unit reserved for engine-internal passes (shadow/IBL/SSAO/SSGI/SSR/skybox). */
    static constexpr int kFirstEngineReservedUnit = 5;

    /** @brief Returns the singleton TextureManager instance. */
    static TextureManager& get();

    TextureManager(const TextureManager&) = delete;
    TextureManager& operator=(const TextureManager&) = delete;

    /** @brief Allocates a new globally unique TextureId. */
    TextureId allocateId();

    /** @brief Resets per-draw material binding slot tracking so slots can be assigned without collision. */
    void beginMaterialBindings();

    /** @brief Binds @p texture to a collision-free texture unit and returns the assigned unit index, or -1 on failure. */
    int bindTexture(const std::shared_ptr<Texture>& texture, int preferredUnit = -1);

    /** @brief Binds a texture and sets the corresponding sampler uniform on @p shader. */
    int bindTexture(const Shader& shader, const std::string& samplerName, const std::shared_ptr<Texture>& texture, int preferredUnit = -1);

    /** @brief Releases GPU utility programs owned by TextureManager (safe to call repeatedly). */
    void shutdown();

    /** @brief Ensures the GPU compute shader for 2D texture mixing is initialized and returns its program handle. */
    unsigned int getMix2DProgram();

    /** @brief Ensures the GPU compute shader for cubemap texture mixing is initialized and returns its program handle. */
    unsigned int getMixCubeProgram();

private:
    TextureManager() = default;

    int allocateMaterialSlot(TextureId textureId, int preferredUnit);

    std::array<TextureId, 32> activeMaterialSlotIds{};
    std::uint64_t nextId = 1;
    unsigned int usedSlotMask = 0;
    unsigned int mix2DProgram = 0;
    unsigned int mixCubeProgram = 0;
};

} // namespace knot
