# TextureResource、FloatTextureResource 与 TextureLoader

`TextureLoader` 经 [AssetSource](../asset_source.md#单目录资产源assetsource) 同步读取并解码图像资产，输出两类纯 CPU 纹理资源（不包含 stb 或 Vulkan 类型）：
- **8 位常规纹理（`TextureResource`）**：解码 PNG / JPEG 为紧密排列的 RGBA8 像素（sRGB 或线性直通数据由上传时决定）。
- **16 位浮点纹理（`FloatTextureResource`）**：解码 Radiance HDR / KTX1 为线性 RGBA16F 像素，支持 2D 与 6 面 Cubemap 及多级 mip 链。

- **头文件**：`texture_resource.h`、`float_texture_resource.h`、`texture_loader.h`（位于 `src/runtime/resource/loader/`）
- **命名空间**：`Incubator::Resource`

---

## CPU 纹理资源类型

### TextureResource（RGBA8）

```cpp
class TextureResource final : public ResourceObject
{
public:
    static constexpr uint32_t MAX_DIMENSION = 4096;
    static constexpr uint64_t MAX_PIXEL_BYTES = 64u * 1024u * 1024u;

    TextureResource(ResourceId id, uint32_t width, uint32_t height, std::vector<uint8_t> pixels);

    uint32_t width() const noexcept;
    uint32_t height() const noexcept;
    const std::vector<uint8_t>& pixels() const noexcept;  // 紧密 RGBA8，左上原点，顶行到底行
};
```

- 有效宽高范围为 `1–4096`，像素载荷上限 `64 MiB`，构造时校验 `pixels.size() == width * height * 4`。
- RGB 保留原值（包括透明像素的 RGB 分量）；alpha 为未预乘直通通道；不做垂直翻转或 ICC 色彩配置文件转换。

### FloatTextureResource（线性 RGBA16F）

```cpp
enum class FloatTextureDimension
{
    Texture2D,  // 单层二维浮点纹理
    CubeMap     // 六面立方体贴图（Vulkan 面序：+X, -X, +Y, -Y, +Z, -Z）
};

struct FloatTextureMip
{
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint16_t> rgba16f;  // IEEE-754 binary16，按面序 0..faces-1、顶行到底行紧密排列
};

class FloatTextureResource final : public ResourceObject
{
public:
    static constexpr uint32_t MAX_DIMENSION = 4096;
    static constexpr uint64_t MAX_PIXEL_BYTES = 64u * 1024u * 1024u;

    FloatTextureResource(ResourceId id, FloatTextureDimension dimension, std::vector<FloatTextureMip> mips);

    FloatTextureDimension dimension() const noexcept;
    bool isCubemap() const noexcept;
    uint32_t faceCount() const noexcept;  // 1 或 6
    uint32_t width() const noexcept;      // 第 0 级宽度
    uint32_t height() const noexcept;     // 第 0 级高度
    uint32_t mipLevels() const noexcept;
    const std::vector<FloatTextureMip>& mips() const noexcept;
};
```

- 至少包含 1 级 mip；`CubeMap` 要求底图宽高相等（正方形）；各级宽高须满足逐级折半向下取整（最小为 1）的递减规则；全部层级总字节数不超过 `64 MiB`。

---

## 格式支持与解码规则（`TextureLoader`）

`TextureLoader` 构造时注入 `AssetSource&`，读取时先核验文件大小 `0 < size <= 64 MiB`，再循环读满全部字节（避免短读送入半包数据）。按扩展名（ASCII 大小写不敏感）路由解码路径：

| 扩展名 | 输出类型 | 支持范围与校验规则 |
|---|---|---|
| **PNG**（及其他未特指后缀按 PNG 校验） | `TextureResource` | 校验 PNG 签名与 13 字节 `IHDR`；支持非隔行 8-bit 灰度、RGB、灰度+Alpha 与 RGBA（`compression=0`、`filter=0`，含合法 Gray/RGB `tRNS`）；拒绝调色板、1/2/4/16-bit、Adam7 隔行与苹果 CgBI 私有变体 |
| **JPEG**（`.jpg` / `.jpeg`） | `TextureResource` | 要求以 JPEG `SOI` 开头、`EOI` 结束；解码前先通过 `stbi_info_from_memory` 校验尺寸与 64 MiB 上限；输出 alpha 恒为 `255` |
| **Radiance HDR**（`.hdr`） | `FloatTextureResource`（2D 单级） | 支持 `-Y +X` 行序的原始 RGBE 与逐通道 RLE 扫描行；校验维度与扫描行包完整性；拒绝非有限数值，将有限线性分量钳制至 `[0, 65504]` 并编码为 `binary16`（alpha 固定为 `1.0`） |
| **KTX1**（`.ktx`） | `FloatTextureResource`（2D 或 CubeMap） | 校验 KTX1 魔数、小端序（`0x04030201`）与 `GL_RGBA16F` / `GL_RGBA` / `GL_HALF_FLOAT` 格式；要求 `depth = 0`、`arrayElements = 0`、`faces = 1` 或 `6`（立方体贴图要求正方形）、`1 <= mipLevels <= bit_width(max(w, h))`，并跳过对齐填充逐级拷贝各面载荷 |

> **底层解码器与失败边界**：PNG / JPEG / HDR 基于固定版本 `stb_image v2.30`（`3rdparty/stb/SOURCE.md`，开启 `STBI_NO_STDIO`、`STBI_MAX_DIMENSIONS=4096`）在内存中解码；临时缓冲由 RAII 自动释放。文件缺失、越限、短读或格式不符时抛出携带 UTF-8 物理路径的 `Error::Exception(IO)`；经 `ResourceManager::hold` 调用时由门面统一记录一次日志并返回带 `failure()` 的空句柄。

---

## 与 GPU 上传的衔接

将取得的 `TextureResource` 或 `FloatTextureResource` 借给 `Renderer::createTexture(...)` 完成同步上传后，即可立即释放 `CpuResource` 以卸载 CPU 像素数据；GPU 图像复用、mip 生成（`TextureMipMode::FullChain`）与 `TextureColorSpace` 规则详见 [Render 模块](../../render.md#纹理上传与颜色空间)。
