# Model 模型准备与缓存

Model 模块连接 [Resource](./resource/resource.md) 与 [Render](./render.md)，负责把 CPU 侧的 [ModelResource](./resource/model_resource.md) 转换为可跨实体共享的 GPU 资产 `PreparedModel`，并提供基于会话的缓存复用与两阶段热重载能力。

- **头文件**：`#include "runtime/model/model_reference.h"`、`#include "runtime/model/prepared_model.h"`、`#include "runtime/model/model_manager.h"`
- **命名空间**：`Incubator::Model`

---

## 核心流程

```text
ModelReference (路径 + PrepareOptions)
       │
       ├──► ResourceManager::hold<ModelResource> ──► 上传 Mesh / 纹理 (去重) / Material 到 GpuResources
       │                                                       │
       │                                              立即释放所有 CPU 持有
       ▼                                                       ▼
ModelManager (会话强缓存) ◄───────────────────────── std::shared_ptr<const PreparedModel>
                                                               │ 多实体共享 / 材质槽覆盖
                                                               ▼
                                                    Scene::extractSceneFrame
```

---

## 准备入口与配置

### PrepareOptions 与 ModelReference（`model_reference.h`）

```cpp
struct PrepareOptions
{
    Render::TextureMipMode mipMode = Render::TextureMipMode::BaseLevel;
    Render::SamplerDesc    sampler{};
    Render::ShadingMode    shading = Render::ShadingMode::Unlit;

    bool operator==(const PrepareOptions&) const = default;
};

class ModelReference final
{
public:
    explicit ModelReference(std::string_view virtualPath, PrepareOptions options = {});

    const std::string& path() const noexcept;
    const PrepareOptions& options() const noexcept;
    bool operator==(const ModelReference&) const = default;
};
```

- `ModelReference` 对传入虚拟路径执行 `canonicalizeResourceKey` 规范化，并验证准备选项合法性；非法路径或枚举抛出 `Error::Exception(RENDER)`。
- 相等比较同时覆盖路径与完整 `PrepareOptions`（mip 模式、采样过滤与着色模式），用于区分同一模型文件的不同预览变体。

### 准备入口与辅助类型（`prepared_model.h`）

```cpp
struct PreparedMaterialSlot
{
    uint32_t sourceMaterialIndex = 0;  // ModelResource::materials() 中的源材质槽索引
    Render::MaterialDesc sourceDesc;   // 源材质描述（含共享贴图与透明度/双面/自发光参数）
};

struct PreparedPickMesh
{
    std::vector<glm::vec3> positions;  // 网格局部顶点位置
    std::vector<uint32_t> indices;     // 每三个索引组成一个三角形
    glm::mat4 modelMatrix;             // 包含源根节点的累积模型矩阵
    Math::Aabb bounds;                 // 网格局部包围盒
};

enum class ModelReadMode
{
    ReuseCpu,       // 复用 ResourceManager 已挂载的 CPU 载荷
    ReloadFromDisk  // 要求从磁盘重读（若模型或所需贴图存在活跃 CPU 持有则抛出 LoadError）
};

class LoadError final : public Error::Exception { /* Error::Code::RENDER */ };

std::shared_ptr<const PreparedModel> prepareModel(
    Render::Renderer& renderer,
    std::string_view virtualPath,
    PrepareOptions options = {},
    ModelReadMode readMode = ModelReadMode::ReuseCpu);
```

### 准备步骤与纹理策略

1. **前提条件**：调用前需在 `ResourceManager` 注册 `MODEL` 与 `TEXTURE` 加载器，并在 `renderer` 上调用过 `prepareSceneResources`。
2. **精简遍历**：从 `ModelResource::rootNode()` 出发深度优先遍历所有可达节点，仅收集被节点实际引用的几何、材质与贴图。
3. **色彩空间与按需加载**：
   - 基色贴图与自发光贴图按 `TextureColorSpace::Srgb` 上传。
   - 仅当目标材质最终处于 `ShadingMode::Pbr`（且源材质未标记 `unlit`）时，才按 `TextureColorSpace::Linear` 上传 `normalTexturePath` 与 `metallicRoughnessTexturePath`；`Unlit` 与 `Lambert` 路径不加载这两类附加贴图。
   - 同次准备内部按 `(规范化路径或内嵌索引, TextureColorSpace)` 复合键去重纹理；纯色或默认材质共享本次准备内的一张 1×1 全白纹理。
4. **即时释放 CPU 持有**：网格与纹理全部同步上传至独立 `GpuResources` 后，立即释放所有 `ModelResource` 与 `TextureResource` 的 `CpuResource` 持有，之后相机操作、重绘与交换链重建不再依赖 CPU 资源或磁盘源文件。
5. **着色模式约定**：`options.shading` 控制普通材质的默认着色（`Unlit` / `Lambert` / `Pbr`）；源资产显式标记 `ModelMaterial::unlit = true` 的材质保持 `Unlit`。

---

## 只读模型结果（`PreparedModel`）

`prepareModel` 返回 `std::shared_ptr<const PreparedModel>`，其结构不可变，供多个 `Scene` 实体同时共享：

| 访问接口 | 说明 |
|---|---|
| `source()` | 创建时请求的规范化 `ModelReference` |
| `meshes()` | 去重并已上传的 `Render::Mesh` 紧凑数组 |
| `materials()` | 活跃源材质对应的不可变 `Render::Material` 数组 |
| `materialSlots()` / `findMaterialSlot(idx)` | 与 `materials()` 对应的 `PreparedMaterialSlot`（保留源材质槽索引 `sourceMaterialIndex` 与原始 `sourceDesc`） |
| `textures()` | 去重后的 `Render::Texture` 数组（含可选共享白纹理） |
| `texturePaths()` | 实际加载的外部贴图规范化虚拟路径，便于热重载时失效预览缩略图 |
| `parts()` / `nodes()` / `rootNode()` | 经过内部重映射的节点与部分层级元数据 |
| `draws()` | 缓存的模型空间 `Render::DrawItem` 数组；`model` 已包含从 `rootNode` 到所属节点的累计局部变换 |
| `drawMaterialSlots()` | 与 `draws()` 一一对应的 `materialSlots()` 下标，用于应用实体级材质覆盖 |
| `drawBounds()` | 与 `draws()` 一一对应的模型空间子绘制包围盒 |
| `pickMeshes()` | 与 `draws()` 一一对应的拾取几何摘要（局部顶点、索引、局部 AABB 与累计模型矩阵） |
| `bounds()` | 模型整体局部边界（`std::optional<Math::Aabb>`），已含源节点变换，不含实体实例变换 |

### 模型整体边界

在节点树深度优先展开时，系统将每个可达几何的局部 `Math::Aabb` 变换至所属节点累计坐标系后合并为 `PreparedModel::bounds()`：
- 空绘制模型返回 `std::nullopt`。
- 若任一节点累计矩阵非仿射或变换产生非有限值，`bounds()` 返回 `std::nullopt`（绘制项照常保留，仅跳过视锥剔除）。
- `Scene::extractSceneFrame` 使用实体矩阵变换此整体边界以进行视锥裁剪。

### 实体级材质覆盖（`PreparedMaterialOverride`）

当场景中不同实体需要共享同一模型几何但展示不同 PBR 颜色、粗糙度或金属度时，可通过独立资源组按槽构建覆盖绑定：

```cpp
struct PreparedMaterialOverride
{
    Render::GpuResources resources;
    Render::Material     material;
};

std::shared_ptr<const PreparedMaterialOverride> prepareMaterialOverride(
    Render::Renderer& renderer,
    const PreparedModel& model,
    uint32_t sourceMaterialIndex,
    const std::array<float, 3>& color,
    Render::MaterialParameterMode roughnessMode, float roughness,
    Render::MaterialParameterMode metallicMode,  float metallic,
    std::optional<bool> doubleSided = std::nullopt);
```

- **继承规则**：覆盖材质复用原槽位的基色/法线/金属粗糙度/自发光贴图与采样器，并完整继承源槽位的透明度模式、`alphaCutoff`、`baseAlpha` 与自发光属性；`doubleSided` 未指定时继承源槽位设置，显式传入时覆盖之。
- **适用约束**：目标槽位必须存在且非源 `unlit`、且处于 `ShadingMode::Pbr` 模式；否则抛出 `Error::Exception(RENDER)`。

---

## 会话缓存与热重载（`ModelManager`）

`ModelManager` 绑定单个 `Renderer` 会话，按完整的 `ModelReference` 缓存 `PreparedModel`：

```cpp
struct ReloadedModel
{
    std::shared_ptr<const PreparedModel> previous;  // 仅由 reloadByPath 填充的旧缓存模型
    std::shared_ptr<const PreparedModel> current;   // 新准备的模型
};

class ModelManager final
{
public:
    explicit ModelManager(Render::Renderer& renderer);

    std::shared_ptr<const PreparedModel> resolve(const ModelReference& reference);
    std::shared_ptr<const PreparedModel> find(const ModelReference& reference) const;

    std::shared_ptr<const PreparedModel> reload(const ModelReference& reference);
    std::vector<ReloadedModel> reloadByPath(
        std::string_view virtualPath,
        const std::function<void(std::span<const ReloadedModel>)>& validate = {});

    size_t collectUnused();  // 回收仅由缓存自身持有的条目，返回移出条目数
    size_t size() const noexcept;
};
```

- **`reload` 与 `reloadByPath` 差异**：`reload(reference)` 针对单个 `ModelReference` 从磁盘重读，若缓存中尚无该变体则直接插入新条目；`reloadByPath(virtualPath, validate)` 仅遍历当前已缓存且匹配该路径的所有选项变体，若未命中则直接返回空列表而不新增缓存。

### 使用示例

```cpp
Incubator::Model::ModelManager models(renderer);

Incubator::Model::PrepareOptions opts;
opts.mipMode = Incubator::Render::TextureMipMode::FullChain;
opts.sampler = {Incubator::Render::TextureFilter::Linear,
                Incubator::Render::TextureFilter::Linear,
                Incubator::Render::MipFilter::Linear};
opts.shading = Incubator::Render::ShadingMode::Pbr;

auto model = models.resolve(Incubator::Model::ModelReference("models/avocado/glTF/Avocado.gltf", opts));
scene.createEntity(model);
model.reset();

// 当外部使用者全部释放引用后，显式回收未使用的缓存条目：
const size_t removed = models.collectUnused();
```

### 两阶段原子热重载（`reloadByPath`）

1. 查找缓存中匹配 `virtualPath`（经规范化）的所有选项变体；未命中则返回空列表。
2. 对每个变体调用 `ModelReadMode::ReloadFromDisk` 重新读取并准备新模型。若目标模型或所需贴图仍有活跃的外部 CPU 持有或挂载载荷，直接抛出 `LoadError`。
3. 全部变体准备完成后，同步执行调用方提供的 `validate(reloadedPairs)` 回调（例如由应用层在回调中校验并重编译依赖的 `PreparedMaterialOverride`）。
4. 仅当准备与验证全部成功时才原子替换缓存条目；任意一步失败均保留原有缓存与外部状态，零污染。

---

## 持有期及失败

- **CPU 与 GPU 解耦**：`PreparedModel` 在 `prepareModel` 返回前即释放全部 CPU 持有；其内部的 `GpuResources` 与外部 `PreparedMaterialOverride` 在最后一个 `shared_ptr` 销毁时撤销，在途渲染帧（主场景与阴影）另受 `FrameSlot` Fence 保护。
- **失败边界与日志**：CPU 加载失败抛出包含模型与依赖虚拟路径的 `Model::LoadError`（错误码 `RENDER`），其底层资源错误已由 `ResourceManager` 记录一次，上层只需展示或补充业务上下文；GPU 创建中途失败时自动析构本次未发布资源组，不影响已有缓存。
- **安全关闭**：`PreparedModel` 不延长 `Renderer` 设备寿命；当 `Renderer` 先行关闭时，模型内持有的 `Mesh`/`Texture`/`Material` 引用统一置为无效，后续模型或缓存晚析构时不会访问已销毁的 Vulkan 对象。
