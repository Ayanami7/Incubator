# ModelResource 与 CPU 几何数据

`MeshData` 与 `ModelResource` 定义静态模型的纯 CPU 资产数据结构，与文件格式解析（Assimp）和渲染后端（Vulkan）完全解耦。GPU 上传与跨实体共享由 [Model 消费层](../model.md) 负责。

- **头文件**：`#include "runtime/resource/mesh_data.h"`、`#include "runtime/resource/loader/model_resource.h"`
- **命名空间**：`Incubator::Resource`

---

## 数据结构定义

### 顶点与网格（`mesh_data.h`）

```cpp
struct MeshVertexData
{
    std::array<float, 3> position{};  // 局部位置
    std::array<float, 2> uv{};        // 纹理坐标（UV0，左上原点）
    std::array<float, 3> normal{};    // 几何局部法线；零向量表示无可用法线
    std::array<float, 4> tangent{};   // 局部切线 xyz 与副切线手性 w = ±1；全零或 w=0 表示无切线
};

struct MeshData
{
    std::vector<MeshVertexData> vertices;
    std::vector<uint32_t> indices;    // 三角形列表索引（3 的倍数）
};
```

### 材质、内嵌纹理、部分与节点（`model_resource.h`）

```cpp
enum class AlphaMode : uint32_t { Opaque, Mask, Blend };

struct ModelMaterial
{
    std::optional<std::string> texturePath;                    // sRGB 基色外部贴图（相对资产根规范虚拟路径）
    std::array<float, 3> color{1.0f, 1.0f, 1.0f};              // 线性 RGB 基色因子
    bool unlit = false;                                        // 源材质是否为 Unlit（如 KHR_materials_unlit）
    std::optional<std::string> normalTexturePath;              // 线性法线贴图虚拟路径
    std::optional<std::string> metallicRoughnessTexturePath;   // 线性金属粗糙度贴图（G=粗糙度，B=金属度）
    float normalScale = 1.0f;                                  // 法线缩放（>= 0）
    float metallic = 0.0f;                                     // 金属度因子 [0, 1]
    float roughness = 1.0f;                                    // 粗糙度因子 [0, 1]
    std::optional<uint32_t> embeddedTextureIndex;              // GLB 内嵌基色索引
    std::optional<uint32_t> embeddedNormalTextureIndex;        // GLB 内嵌法线索引
    std::optional<uint32_t> embeddedMetallicRoughnessTextureIndex; // GLB 内嵌金属粗糙度索引
    AlphaMode alphaMode = AlphaMode::Opaque;
    float alphaCutoff = 0.5f;                                  // Alpha Mask 阈值（>= 0）
    float baseAlpha = 1.0f;                                    // 基础透明度 [0, 1]
    bool doubleSided = false;                                  // 是否双面渲染
    std::array<float, 3> emissiveFactor{};                     // 线性自发光因子 [0, 1]
    std::optional<std::string> emissiveTexturePath;            // sRGB 自发光外部贴图路径
    std::optional<uint32_t> embeddedEmissiveTextureIndex;      // GLB 内嵌自发光贴图索引
};

struct EmbeddedTexture
{
    uint32_t width;
    uint32_t height;
    std::vector<uint8_t> rgba8;  // 紧密排列 RGBA8，颜色空间由对应材质槽位决定
};

struct ModelPart
{
    uint32_t geometry = 0;  // 索引本资产 geometries()
    uint32_t material = 0;  // 索引本资产 materials()
};

struct ModelNode
{
    std::string name;
    glm::mat4 localTransform{1.0f};
    std::vector<uint32_t> children;
    std::vector<uint32_t> parts;
};
```

### ModelResource 类

```cpp
class ModelResource final : public ResourceObject
{
public:
    ModelResource(ResourceId id, std::vector<MeshData> geometries,
                  std::vector<ModelMaterial> materials, std::vector<ModelPart> parts,
                  std::vector<ModelNode> nodes, uint32_t rootNode,
                  std::vector<EmbeddedTexture> embeddedTextures = {});

    const std::vector<MeshData>& geometries() const noexcept;
    const std::vector<Math::Aabb>& geometryBounds() const noexcept;
    const std::vector<ModelMaterial>& materials() const noexcept;
    const std::vector<EmbeddedTexture>& embeddedTextures() const noexcept;
    const std::vector<ModelPart>& parts() const noexcept;
    const std::vector<ModelNode>& nodes() const noexcept;
    uint32_t rootNode() const noexcept;
};
```

---

## 结构约定与构造校验

`ModelResource` 在构造函数中执行一次性完整性校验，任何非法输入都会抛出 `Error::Exception(CONFIG)`，构造成功后数据即不可变：

| 组件 | 验收条件 |
|---|---|
| **几何（`MeshData`）** | 顶点与索引数组均非空；索引数量为 3 的倍数且在 `uint32_t` 绘制计数范围内；所有索引不越界；顶点坐标、UV、法线与切线均为有限值（UV 可超出 `[0,1]`；零法线/零切线合法） |
| **材质（`ModelMaterial`）** | `color` 与 `emissiveFactor` 有限且在 `[0, 1]`；`normalScale`、`alphaCutoff` 有限非负；`metallic`、`roughness`、`baseAlpha` 在 `[0, 1]`；`alphaMode` 合法；同一贴图槽的外部路径与内嵌索引互斥（外部路径须经 `canonicalizeResourceKey` 规范化，内嵌索引不越界）；非基色贴图（法线、金属粗糙度、自发光）外部路径仅接受 PNG 或 JPEG |
| **内嵌纹理** | 宽高须在 `[1, 4096]`（`TextureResource::MAX_DIMENSION`）范围内、字节总长不超过 `64 MiB`（`TextureResource::MAX_PIXEL_BYTES`），且与 `rgba8` 字节长度严格一致（`width * height * 4`） |
| **部分（`ModelPart`）** | `geometry` 与 `material` 索引在本资产数组范围内 |
| **节点层级** | `nodes` 非空且 `rootNode < nodes.size()`；以 `rootNode` 为根构成单父连通树（无环、无重复父节点、无孤立节点）；所有 `localTransform` 元素有限；`parts` 与 `children` 索引有效 |

### 局部包围盒与坐标系约定

- **几何局部边界（`geometryBounds()`）**：在构造时按 `geometries()` 索引顺序为每个网格计算一次 [Math::Aabb](../math.md#aabb轴对齐包围盒)（涵盖所有顶点，处于几何局部空间）。模型整体边界由 [Model 准备层](../model.md#模型整体边界) 沿节点树展开后合并得到。
- **内部共享关系**：不同 `ModelPart` 可索引同一份几何或材质；多个 `ModelNode` 可引用同一 `ModelPart`；允许空绘制节点树（仅含合法根节点但无部分/几何）。上述索引均仅在本 `ModelResource` 内有效。
- **坐标系与矩阵乘法**：遵循右手、Y-up、GLM 列向量约定；`localTransform` 保留源资产原始单位，不做居中、缩放归一化或预先烘焙进顶点。展开任一节点的世界矩阵顺序为：
  ```text
  entityWorldMatrix * root.localTransform * ... * node.localTransform
  ```
