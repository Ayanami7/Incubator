# ShaderLoader 与 ShaderResource

`ShaderLoader` 通过 `ResourceManager` 同步加载预编译的 SPIR-V 着色器二进制文件，生成 CPU 侧字节码载荷 `ShaderResource`，交由 `Renderer` 创建图形管线。运行时不内置 GLSL 编译器，所有生产 Shader 在构建阶段由 `cmake/shaders.cmake` 预编译为 `.spv`。

- **头文件**：`#include "runtime/resource/loader/shader_loader.h"`、`#include "runtime/resource/loader/shader_resource.h"`、`#include "runtime/resource/loader/spirv_reader.h"`
- **命名空间**：`Incubator::Resource`（`readSpirv` 位于 `Incubator::Resource::Loader`）

---

## 公开接口

```cpp
class ShaderResource final : public ResourceObject
{
public:
    ShaderResource(ResourceId id, std::vector<uint32_t> words);

    const std::vector<uint32_t>& words() const noexcept;  // 本机字节序 32 位 SPIR-V 字数组
};

class ShaderLoader final : public LoaderBase
{
public:
    explicit ShaderLoader(AssetSource& source);

    std::unique_ptr<ResourceObject> load(const ResourceId& id, std::string_view virtualPath) override;
};

namespace Loader
{
    // 从物理路径读取并校验 SPIR-V（至少 20 字节/5 字头、4 字节对齐、魔数 0x07230203 或 0x03022307 自动换序）
    std::vector<uint32_t> readSpirv(FileIO::FileIO& fileIO, const std::filesystem::path& path);
}
```

---

## CPU 与 GPU 生命周期

```text
虚拟路径 (.spv) ─(ShaderLoader / readSpirv)─► ShaderResource (CPU 字节码)
                                                      │
                                    Renderer::prepare*Resources(...)  [复制 SPIR-V 字码]
                                                      ▼
                                        Renderer 内部持久化着色器副本
```

1. **按需加载与即时释放**：调用方通过 `ResourceManager::hold<ShaderResource>(ResourceType::SHADER, path)` 取得 `CpuResource`，并将其传给 `Renderer` 对应的准备接口。
2. **所有权解耦**：`Renderer` 在 `prepare*Resources` 调用期间复制 SPIR-V 字数组；返回后即可释放 `CpuResource`，使 CPU 端 `ShaderResource` 立即卸载，不影响 `Renderer` 后续重建兼容管线或运行绘制。
3. **失败处理**：文件缺失、短读、未按 4 字节对齐或 SPIR-V 魔数非法时，`readSpirv` 抛出带 UTF-8 物理路径的 `Error::Exception(IO)`；经 `ResourceManager::hold` 调用时转化为带 `failure()` 的空句柄。

### 对应的 Renderer 准备入口

| 阶段 / 特性 | Renderer 准备接口 | 对应 Shader（`build/<配置>/bin/assets/shaders/`） |
|---|---|---|
| 主场景着色 | `prepareSceneResources` | `forward.vert.spv`、`forward.frag.spv` |
| 阴影深度（实心 / 镂空） | `prepareShadowResources` | `shadow.vert.spv`（及可选 `shadow_mask.vert.spv`、`shadow_mask.frag.spv`） |
| 离屏显示 Pass | `prepareDisplayResources` | `display.vert.spv`、`display.frag.spv` |
| 抗锯齿 | `prepareFxaaResources` | `fxaa.frag.spv` |
| 环境天空盒 | `prepareSkyboxResources` | `skybox.vert.spv`、`skybox.frag.spv` |
| HDR Bloom | `prepareBloomResources` | `bloom_prefilter.frag.spv`、`bloom_downsample.frag.spv`、`bloom_upsample.frag.spv` |
| 屏幕空间环境光遮蔽 | `prepareSsaoResources` | `ssao.frag.spv`、`ssao_blur.frag.spv` |
| 3D 调试辅助线 | `prepareDebugLineResources` | `debug_line.vert.spv`、`debug_line.frag.spv` |
| 选中轮廓描边 | `prepareOutlineResources` | `outline_mask.frag.spv`、`outline_composite.frag.spv` |
| HDRI → IBL 预计算 | `prepareEnvironmentPrecomputeResources` | `ibl_equirect_to_cube.frag.spv`、`ibl_irradiance.frag.spv`、`ibl_prefilter.frag.spv` |

---

## 使用示例

```cpp
auto& manager = Incubator::Resource::ResourceManager::instance();

auto vert = manager.hold<Incubator::Resource::ShaderResource>(
    Incubator::Resource::ResourceType::SHADER, "shaders/forward.vert.spv");
auto frag = manager.hold<Incubator::Resource::ShaderResource>(
    Incubator::Resource::ResourceType::SHADER, "shaders/forward.frag.spv");

if (vert && frag)
{
    renderer.prepareSceneResources(
        *vert.get<Incubator::Resource::ShaderResource>(),
        *frag.get<Incubator::Resource::ShaderResource>());
}
// 作用域结束释放 vert / frag，Renderer 已独立持有字节码副本
```
