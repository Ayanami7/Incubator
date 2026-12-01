# ModelResource 与 CPU 几何

## 职责与入口

`MeshData` 位于 `runtime/resource/mesh_data.h`；`ModelResource` 及组合记录位于
`runtime/resource/loader/model_resource.h`。它们只拥有 CPU 数据，不读取文件，不包含 Assimp 类型、
Render 头文件或 GPU 引用。矩阵使用 Runtime 已有的 GLM。

```cpp
struct MeshVertexData {
    std::array<float, 3> position{};
    std::array<float, 2> uv{};
    std::array<float, 3> normal{};
    std::array<float, 4> tangent{};
};
struct MeshData {
    std::vector<MeshVertexData> vertices;
    std::vector<uint32_t> indices;
};
enum class AlphaMode : uint32_t { Opaque, Mask, Blend };
struct ModelMaterial {
    std::optional<std::string> texturePath;
    std::array<float, 3> color{1, 1, 1};
    bool unlit = false;
    std::optional<std::string> normalTexturePath;
    std::optional<std::string> metallicRoughnessTexturePath;
    float normalScale = 1.0f;
    float metallic = 0.0f;
    float roughness = 1.0f;
    std::optional<uint32_t> embeddedTextureIndex;
    std::optional<uint32_t> embeddedNormalTextureIndex;
    std::optional<uint32_t> embeddedMetallicRoughnessTextureIndex;
    AlphaMode alphaMode = AlphaMode::Opaque;
    float alphaCutoff = 0.5f;
    float baseAlpha = 1.0f;
    bool doubleSided = false;
    std::array<float, 3> emissiveFactor{};
    std::optional<std::string> emissiveTexturePath;
    std::optional<uint32_t> embeddedEmissiveTextureIndex;
};
struct EmbeddedTexture {
    uint32_t width;
    uint32_t height;
    std::vector<uint8_t> rgba8;
};
struct ModelPart {
    uint32_t geometry = 0;
    uint32_t material = 0;
};
struct ModelNode {
    std::string name;
    glm::mat4 localTransform{1};
    std::vector<uint32_t> children;
    std::vector<uint32_t> parts;
};

ModelResource(ResourceId id, std::vector<MeshData> geometries,
              std::vector<ModelMaterial> materials, std::vector<ModelPart> parts,
              std::vector<ModelNode> nodes, uint32_t rootNode,
              std::vector<EmbeddedTexture> embeddedTextures = {});
```

ModelResource 为 `final ResourceObject`，类型固定为 `ResourceType::MODEL`。构造参数按值接收，
可以复制源数组或移动所有权；对象通过 `geometries()`、`materials()`、`parts()`、`nodes()` 返回只读引用，
通过 `rootNode()` 返回根索引。初始状态沿用 `UNLOADED`，Manager 挂载后置为 `READY`。
源数组、临时字符串和导入器释放后，载荷仍独立有效。文件导入使用 [ModelLoader](./loader/model_loader.md)，模型 GPU 准备另行提供。

## 几何局部边界

`geometryBounds()` 返回 `const std::vector<Math::Aabb>&`，与 `geometries()` 的索引一一对应。
构造时在已有顶点校验循环内计算一次，覆盖全部顶点（含未被索引使用的顶点）；查询只读取保存的元数据。
边界处于几何局部空间，尚未应用任何节点或实体矩阵；未被节点使用的几何也拥有对应边界。
空几何集合对应空边界数组；平面、线、点及任一轴零跨度均合法。

共用值类型位于 `runtime/core/math/aabb.h`，命名空间为 `Incubator::Math`，仅依赖 GLM 和标准库：

```cpp
struct Aabb {
    glm::vec3 min, max;
    void include(const glm::vec3& point) noexcept;
    void merge(const Aabb& other) noexcept;
    bool contains(const glm::vec3& point) const noexcept;
    std::optional<Aabb> transformed(const glm::mat4& matrix) const noexcept;
};
```

调用方提供有限且各轴 `min <= max` 的端点和有限点；点包含判断含边界。以首个点初始化箱，
随后 `include`/`merge` 扩展；空聚合用 `std::optional<Aabb>` 表示，零尺寸箱是有效值。
`transformed` 计算八个角点的仿射变换，支持旋转、非均匀/负/零缩放和剪切。
矩阵末行为 `(0,0,0,1)` 时按仿射计算，不执行透视除法；非仿射或计算产生非有限值时返回 `nullopt`。
这不改变 ModelResource 对有限节点矩阵的接受规则；使用方在边界不可用时保留绘制。
[模型准备层](../model.md#模型整体边界) 复用节点累计矩阵，将实际绘制部分的几何边界合并为只读模型整体边界。

## 组合与共享

- `ModelPart::geometry/material` 分别索引本模型的几何和材质数组；每部分绘制一份完整几何，不表示索引区间。
- `ModelNode::parts` 索引部分数组，`children` 索引节点数组，顺序按输入保留。节点允许无部分，多个节点可以引用相同部分或几何。
- `rootNode` 显式指定源根，不要求为 0。所有节点必须组成以它为根的单父树；源根局部矩阵原样保存。
- 几何、部分、材质与节点索引仅在本资产内有效，不是 ResourceId、GPU 句柄或 Scene Entity ID。
- 合法的根节点可以没有几何、部分或材质，表示空模型；数组中已有的记录仍全部接受结构检查。

例如部分 `{geometry=0, material=0}` 与 `{geometry=0, material=1}` 复用同一份几何，
由两个节点分别引用即可表达不同材质；一个节点也可顺序引用多个部分。

## 数据与校验边界

ModelResource 构造时一次性校验，失败抛出 `Error::Exception(CONFIG)`，不发布半成品。
访问数据时不重复校验；未来 Loader 经 Manager 加载时沿用现有异常门面。

| 数据 | 接受条件 |
|---|---|
| 几何 | 非空顶点及三角形索引列表，索引数是 3 的倍数且不超过 uint32 绘制计数上限；每个 uint32 索引在本几何顶点范围内 |
| 顶点 | position、UV 和 normal 均有限；UV 可以超出 0–1，沿用 repeat 语义，不钳制；零法线合法 |
| 材质 | 线性 RGB 与 `emissiveFactor` 有限且在 `[0, 1]`，默认白色；`normalScale`/`alphaCutoff` 有限非负，`metallic`/`roughness`/`baseAlpha` 在 `[0, 1]`，`alphaMode` 合法 |
| 纹理路径 | `nullopt` 表示纯色/默认材质；有值时必须是有效非空资源虚拟路径，经 `canonicalizeResourceKey` 规范化，不能以空串代替无贴图 |
| 部分 | 几何和材质索引有效 |
| 节点 | 局部矩阵所有元素有限，部分和子节点索引有效；无重复父边、环、断开节点或指回根的边 |

路径必须由导入方先相对声明文件目录解析为 assets 根内的虚拟路径；ModelResource 不解析 sidecar、
探测文件或加载外部 PNG/JPEG。纯色仅保存颜色；未来准备层显式共享白纹理，Renderer 仍要求明确 Texture。
导入方将合法源索引转换为内部 uint32；源几何顶点数量仍须能由当前 Assimp 表示。
内部不按 16 位索引范围限制顶点数，也不拆分网格。

## 矩阵约定

保留现有右手、Y-up、GLM 列向量约定，局部矩阵原样保存，不居中、不缩放归一化、不烘焙顶点。
后续展开的模型矩阵为：

```text
instanceTransform * root.localTransform * ... * node.localTransform
```

源根包含一次，父矩阵在左；视图、投影和投影 Y 适配不进入模型资产。
零缩放、负缩放和重复几何引用合法，不因矩阵不可逆而改写输入。

手工组合示例：根为 `T(10,0,0)`，父为 `Rz(90°)`，子为 `T(2,0,0)*S(2,3,1)`。
按根→父→子组合后，子原点为 `(10,2,0)`，点 `(1,1,0)` 为 `(7,4,0)`；
再左乘实例 `T(0,5,0)` 后为 `(7,9,0)`。这里只约定数据关系，不提供每帧展开接口。

## 文件导入

ModelLoader 将静态 glTF 2.0、GLB 和 OBJ 统一转换为上述数据。
GLB 的 PNG/JPEG 解码为 `embeddedTextures()` 中的 `EmbeddedTexture`，包含尺寸与紧密排列的 RGBA8 像素。
基色、法线、金属粗糙度和自发光槽各自使用外部虚拟路径或内嵌索引。构造时检查引用互斥、索引有效、像素长度与尺寸一致。
材质同时保存透明模式、阈值、基色 alpha、双面标志和线性自发光因子。构造时校验模式枚举、阈值的有限非负性以及 alpha 与自发光因子的 [0, 1] 范围。
CPU 载荷保存 position、UV0、normal、uint32 三角形索引和基色；贴图材质要求 UV0，纯色几何可由导入方补固定 UV。
normal 位于几何局部空间，未乘节点矩阵；默认零向量表示无可用法线，原两字段顶点初始化仍有效。
ModelResource 只验证法线有限性，不归一化或改写手工输入；法线不影响几何边界，未引用顶点及退化三角形可保留零法线。
ModelLoader 归一化非零源法线并按格式补齐缺失法线，具体策略见 [ModelLoader](./loader/model_loader.md)。
`ModelMaterial::unlit` 只记录源材质不受光语义，默认 false，不包含 Render 类型或消费者的预览策略。
glTF baseColorFactor/Texture、OBJ Kd/map_Kd 映射为线性颜色和纹理引用，采样和输出沿用
[Render 材质约定](../render.md)。动画、骨骼、Morph、`KHR_materials_transmission` 等扩展不在支持范围。
具体文件格式和材质拒绝规则见 [ModelLoader](./loader/model_loader.md)；手工 CPU 构造不读取或检查实际文件。
CPU 资产及 PNG/JPEG 依赖通过 Runtime 的 [模型准备入口](../model.md) 转换为共享 GPU 引用与独立元数据，
准备完成后可卸载 CPU 载荷；Resource 层本身不依赖 Render。
