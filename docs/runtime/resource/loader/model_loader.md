# ModelLoader：静态 glTF、GLB 与 OBJ 导入

`ModelLoader` 基于内置 [Assimp v6.0.3](../../../../3rdparty/assimp/SOURCE.md) 通过 [AssetSource](../asset_source.md#单目录资产源assetsource) 同步导入静态模型，并将几何、材质、内嵌纹理与节点树转化为引擎自有的 [ModelResource](../model_resource.md) CPU 资产。

- **头文件**：`#include "runtime/resource/loader/model_loader.h"`
- **命名空间**：`Incubator::Resource`

---

## 文件访问与生命周期

1. **统一文件桥接**：`ModelLoader` 构造时借用 `AssetSource&`。内部通过私有 `Assimp::IOSystem` / `Assimp::IOStream` 适配器经 `FileIO` 读取模型主文件、`.bin` 缓冲与 `.mtl` 材质文件（累积短读、遇提前 EOF 立即失败）。
2. **相对依赖解析与根边界**：
   - **glTF 2.0**：外部 `.bin` 与图片 URI 相对 `.gltf` 所在目录解析（URI 百分号编码解码一次）。
   - **GLB 2.0**：单文件上限 `256 MiB`，加载前校验容器头、JSON chunk 与 BIN chunk，仅从内嵌 BIN/bufferView 解码 `image/png` 与 `image/jpeg`（同张内嵌贴图仅解码一次）。
   - **OBJ**：`.mtl` 相对 `.obj` 所在目录解析，贴图路径相对声明它的 `.mtl` 目录解析。
   - 所有依赖路径允许在资产根内使用 `..`，拒绝绝对路径、盘符、UNC 与越出资产根的路径；外部贴图在模型加载阶段只保留规范化虚拟路径，交由后续 [Model 准备层](../../model.md) 按需加载。
3. **无后台残留**：每次加载创建局部 `Assimp::Importer`，数据复制进 `ModelResource` 后即销毁导入器与文件句柄；模型本身完全独立于导入器与 `Loader` 的后续生命周期。失败时抛出携带模型、依赖或材质上下文的 `Error::Exception(IO)`。

---

## 格式与数据支持范围

| 维度 | 支持范围与转换规则 |
|---|---|
| **支持格式** | 静态 `.gltf` 2.0（外部 `.bin` + PNG/JPEG）、静态 `.glb` 2.0（单文件内嵌几何与 PNG/JPEG）、`.obj`（三角化 + 外部 `.mtl` 与 PNG/JPEG） |
| **几何属性** | 顶点位置（`position`）、`UV0`、局部法线（`normal`）、局部切线（`tangent[4]`：`xyz` 方向 + `w = ±1` 手性）、`uint32_t` 三角形索引列表；未附带纹理的纯色几何若无 UV 自动补 `(0, 0)` |
| **材质与 PBR 槽位** | **glTF / GLB**：基色因子（线性 RGB）、基色贴图（外部或内嵌）、`normalTexture`（含 `normalScale`）、`metallicRoughnessTexture`（含 `metallicFactor` / `roughnessFactor`，缺省均取 `1.0`）、`KHR_materials_unlit`（记录至 `ModelMaterial::unlit`）。<br>**OBJ**：读取 `Kd`（未声明时默认纯白 `{1, 1, 1}`）与 `map_Kd`，默认 `normalScale = 1.0`、`metallic = 0.0`、`roughness = 0.45` |
| **透明度、双面与自发光** | **glTF / GLB**：支持 `OPAQUE`、`MASK`（`alphaCutoff >= 0`）、`BLEND`（`baseAlpha` in `[0, 1]`）、`doubleSided`、`emissiveFactor` 与 `emissiveTexture`。<br>**OBJ**：要求最终不透明度为 `1`（支持 `d` 与 `Tr = 1 - opacity`），拒绝 `map_d` |
| **明确拒绝项** | 动画、骨骼、Morph 目标、`data:` 内嵌 URI、Draco 等压缩几何、贴图材质缺失 UV0 / 使用非 UV0 / 含 UV 变换 / 同槽多重贴图、MTL 纹理选项（`-o/-s/-t/-type`）、以及除 `KHR_materials_unlit` 外的未支持必需扩展 |

---

## 几何规范化与坐标系约定

1. **UV 坐标约定**：引擎统一以 `(0, 0)` 对应纹理左上角。导入层在转换 glTF 与 OBJ 时统一将输出 `V` 坐标翻转为 `1 - v`，后续图像解码、GPU 上传与 Shader 均直接采样而不重复翻转。
2. **法线与切线生成**：
   - **法线**：已存在的非零源法线直接归一化保留（局部空间，不应用节点矩阵）；缺失法线时，glTF 使用 `aiProcess_GenNormals` 生成平面法线，OBJ 使用 `aiProcess_GenSmoothNormals`（最大平滑角 `80°`）生成平滑法线。
   - **切线**：若源网格自带 `TANGENT` 与副切线，按双精度执行 Gram-Schmidt 正交化并计算手性 $w = \pm 1$；若无原生切线但同时具备 `UV0` 与法线，则在最终 UV 约定下按三角形索引累加 MikkTSpace 风格切线/副切线并正交化；缺少 `UV0` 或退化几何输出零切线 `{0, 0, 0, 0}`。
3. **节点树与局部矩阵**：Assimp 行主序矩阵逐元素转置写入 GLM 列主序 `localTransform`；保持源资产右手系、Y-up 与原始尺度，节点与部分共享结构原样保留至 `ModelResource`。
4. **源完整性预检**：导入前先核验源 `POSITION` 数量、节点层级以及会因后处理丢失的材质声明（例如引用不存在的命名材质或非法参数），发现问题直接报错失败而不默默修补模型。

---

## 使用示例

```cpp
#include "runtime/resource/loader/model_loader.h"
#include "runtime/resource/loader/model_resource.h"
#include "runtime/resource/resource_manager.h"

auto fileIO = Incubator::FileIO::createPlatformFileIO();
Incubator::Resource::AssetSource assets(*fileIO);  // 捕获 <cwd>/assets

auto& manager = Incubator::Resource::ResourceManager::instance();
manager.bindAssetSource(&assets);
manager.registerLoader(Incubator::Resource::ResourceType::MODEL,
                       std::make_unique<Incubator::Resource::ModelLoader>(assets));

{
    auto held = manager.hold<Incubator::Resource::ModelResource>(
        Incubator::Resource::ResourceType::MODEL, "models/avocado/glTF/Avocado.gltf");
    if (const auto* model = held.get<Incubator::Resource::ModelResource>())
    {
        // 在作用域内读取 geometries() / materials() / nodes() 进行 GPU 上传
    }
}

manager.reset();
manager.bindAssetSource(nullptr);
```
