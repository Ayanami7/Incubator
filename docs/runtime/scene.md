# Scene：实体、相机、拾取与帧提取

Scene 模块负责管理场景实体及其父子层级、世界空间相机与灯光设置、精确射线拾取、版本化 JSON 持久化以及渲染帧快照提取，归入 `IncubatorRuntime`。

---

## 模块组成

| 头文件（`src/runtime/scene/`） | 核心类型 / 接口 | 职责 |
|---|---|---|
| `entity.h` | `EntityId`、`EntityView`、`EntitySnapshot`、`LightComponent`、`ScriptComponent`、`MaterialOverride`、`EntityMaterialOverride` | 逻辑实体身份、只读视图、实体快照与可选组件 |
| `transform.h` | `Transform` | TRS 局部变换真源与矩阵计算 |
| `camera.h` | `Camera`、`Perspective`、`CameraComponent` | 刚体相机位姿、透视投影与视口线段反投影 |
| `frustum.h` | `Frustum` | 从最终 `projection * view` 提取 6 平面视锥执行保守 AABB 裁剪 |
| `scene.h` | `Scene`、`PickHit` | 实体容器、父子层级、相机/光照/显示状态与射线拾取 |
| `scene_description.h` | `SceneDescription`、`EntityDescription`、`captureScene` | 独立于 ID 与 GPU 引用的场景内容快照 |
| `scene_file.h` | `encodeScene` / `decodeScene`、`readScene` / `writeScene` | UTF-8 JSON（读 `1.0–1.8`，有脚本写 `1.8`，仅相机写 `1.7`，否则写 `1.6`）编解码与文件读写 |
| `scene_rebuild.h` | `rebuildScene`、`RebuiltScene` | 校验快照并通过解析器重建完整运行场景 |
| `scene_frame.h` | `SceneFrame`、`extractSceneFrame` | 按帧裁剪与展开主绘制、阴影与选中轮廓列表 |

---

## Scene 与实体

```cpp
#include "runtime/scene/scene.h"

Incubator::Scene::Scene scene;
scene.setCamera(Incubator::Scene::Camera({0, 0, 3}));
auto model = Incubator::Model::prepareModel(renderer, "models/avocado/glTF/Avocado.gltf");

const auto rootId  = scene.createEntity(model, Incubator::Scene::Transform({-1, 0, 0}), true, "Avocado");
const auto childId = scene.createEntity(model, Incubator::Scene::Transform({2, 0, 0}));
scene.setParent(childId, rootId);

if (const auto child = scene.lookup(childId))
    scene.setVisible(childId, !child->visible);

for (size_t i = 0; i < scene.entityCount(); ++i)
{
    const auto entity = scene.entityAt(i);
    if (entity.visible && entity.model)
        processModel(entity.id, *entity.model);  // 调用方提供的只读处理函数。
}
```

### 实体身份与结构约定

每个 Scene 的私有 [Registry](./ecs.md) 为每个实体保存 `EntityMetadata`（逻辑 ID、名称、父级与可见性）和 `Transform`（局部变换），并按需挂载可选的 `ModelBinding`（共享模型与独立材质覆盖）、`CameraComponent`（游戏相机）、`LightComponent`（局部光源参数，总数上限为 `Render::MAX_LOCAL_LIGHTS` = 16，包含隐藏与禁用实体）和 `ScriptComponent`（仅保存规范化后的项目资产根相对 `.lua` 路径，与可见性独立）。无模型实体不创建 `ModelBinding`；位置与朝向仅由实体层级 `Transform` 提供，方向由双精度四元数 `worldRotation` 作用于局部 `-Z` 并归一化（非均匀缩放与镜像不翻转光轴，缩放不改 `range`）。逻辑 ID 映射到当前场景的内部句柄，单独的 ID 列表维护公开顺序。删除实体时组件池可以移动末项，其他实体的公开顺序保持不变。

- **`EntityId`**：进程内单调递增的 64 位非零包装（`0` 为无效值）。常规 `createEntity` / `duplicateEntity` 在删除实体、清空或销毁场景后不复用旧 ID。`restoreEntities` 专用于编辑历史 Undo/Redo 时按快照还原既有 ID 与父子层级，不回退 ID 分配进度。
- **只读视图与按 ID 修改**。用 `entityAt(index)` 或 `lookup(id)` 获取 `EntityView`。视图按值保存 ID、父级、可见性、模型共享引用、灯光与相机组件，借用变换、名称和材质覆盖列表。修改统一通过 `Scene` 的 ID 接口完成，写后重新查询。视图依赖所属场景的生命周期，跨帧只保留 ID 或自有快照。
- **名称与局部真源**：`EntityView::name` 允许为空或重复，可通过 `validEntityName(name)`（`entity.h`）校验是否为不含 NUL 的合法 UTF-8；`Transform` 为局部变换真源，`worldMatrix(id)` 按 `parentWorld * localMatrix` 实时计算，不做跨帧脏标记缓存。隐藏父级不连带修改子级的 `visible` 标志。

### 编辑历史与实体快照

编辑器在每条历史记录中保存 `snapshotOwner()` 返回的场景归属编号，空场景也能区分。该编号只用于进程内比较，不写入场景文件。撤销、重做和取消事务遇到其他场景的记录时返回 `false`，保留记录供原场景重试。多步跳转会先检查整个区间的归属。

`captureEntities()` 按当前实体顺序返回独立的 `std::vector<EntitySnapshot>`。每项保留逻辑 ID、父级、局部变换、名称、可见性、灯光、相机和材质覆盖，并共享已准备的模型与覆盖材质。后续编辑或删除实体不会改变快照。编辑器在捕获历史时复制这些值，比较事务前后状态时直接借用当前实体。模型热重载会先准备当前场景、撤销栈和重做栈的替换内容，全部成功后再一并更新。

`restoreEntities()` 仅接受本场景捕获的记录。可以重排记录和编辑内容，混入其他场景的记录或替换原 ID 会抛出 `CONFIG`，原场景不变。空列表仍可清空实体。验证通过后在临时存储中重建全部实体，成功后整体替换。恢复后的顺序与快照一致，原先借用的视图全部失效。历史快照和当前场景各自持有共享资源，清空场景只释放场景自身的持有。相机和环境设置不在实体快照中。保存场景文件使用 `captureScene()` 生成的 `SceneDescription`，其中通过资产引用和父级索引描述场景，不携带进程内 ID 或 GPU 引用。

### 运行场景副本

`scene.cloneForPlay()` 返回独占新场景的 `std::unique_ptr<Scene>`。副本按源场景顺序分配新 ID 并重建父级，保留相机、光照、显示、阴影和环境设置。实体组件（含 `ScriptComponent`）和材质覆盖列表可独立修改，模型与已编译的覆盖材质共享只读引用。复制不读写场景文件，也不重新上传资源。背景色由应用单独持有。两份场景不能互相恢复历史快照。

### 核心接口一览

| 接口 | 说明 |
|---|---|
| `createEntity(model, transform, visible, name)` | 创建实体并返回新 `EntityId`（`model` 可为空，创建纯逻辑节点） |
| `duplicateEntity(id)` | 复制单个实体及组件，保留父级，清除副本的主相机标记 |
| `entityCount()` / `entityAt(index)` | 从零开始按创建顺序读取存活实体，恢复后按快照顺序读取，索引越界抛出 `std::out_of_range` |
| `lookup(id)` | 无效、外部或已删除的 ID 返回 `std::nullopt`。有效实体即使没有模型也返回视图 |
| `setTransform` / `setVisible` / `setName` / `setModel` | 更新实体属性；`setModel` 切换至不同模型或空模型时自动清除材质覆盖；`setName` 遇到无效 `EntityId` 返回 `false`，实体存在且名称非法时抛出 `CONFIG` |
| `setScriptComponent(id, path)` / `removeScriptComponent(id)` | 挂载、替换或移除实体的 Lua 脚本引用（`path` 经 `Resource::normalizeScriptPath` 校验并规范化；实体不存在返回 `false`，非法路径抛 `CONFIG` 并保留原值） |
| `setMaterialOverride` / `clearMaterialOverride` / `clearMaterialOverrides` | 为 PBR 模型的指定源材质槽设置或移除 `MaterialOverride`（非 PBR 或无效槽位抛 `CONFIG`） |
| `setReloadedModel(id, model, overrides)` | 模型热重载后原地原子替换实体的模型与已预编译的材质覆盖 |
| `setParent(id, parent)` / `hasChildren(id)` / `worldMatrix(id)` | 挂接或解除父级（保留局部变换，拦截自指与循环）；查询子级与计算世界矩阵 |
| `worldMatrix(view)` | 传入本场景当前有效的 `EntityView`，复用已读取的局部变换与父级，直接返回世界矩阵。只有 ID 时使用 `worldMatrix(id)`，实体缺失时返回 `std::nullopt` |
| `destroyEntity(id)` / `clear()` | 删除叶节点实体（有直接子级时返回 `false`）或清空全部实体（保留 `Camera`、光照、显示设置、`environmentPath`、全局阴影、`iblEnabled` 与 `fxaaEnabled`） |
| `captureEntities()` | 按创建顺序捕获实体快照，供编辑历史持有 |
| `restoreEntities(span<const EntitySnapshot>)` | 按快照顺序整批还原实体，允许父级排在子级之后。校验失败抛出 `CONFIG` 并保留原场景 |
| `camera()` / `setCamera(Camera)` | 访问或替换场景相机 |
| `lighting()` / `setLighting(Render::Lighting)` | 访问或替换光照（校验失败抛 `CONFIG` 并保留原值） |
| `display()` / `setDisplay(Render::DisplaySettings)` | 访问或替换显示管线设置（校验失败抛 `CONFIG` 并保留原值） |
| `environmentPath()` / `setEnvironmentPath(path)` | 访问或设置规范化的环境 HDRI 虚拟路径（内部调用 `normalizeEnvironmentPath(path)`，空串选择内置棚拍环境，非法路径抛 `CONFIG`） |
| `defaultSceneShadows()` / `shadows()` / `setShadows(...)` | 获取场景缺省阴影（开启阴影、`depthBias = 0.003f`）与访问/设置全局阴影配置（校验失败抛 `CONFIG` 并保留原值） |
| `iblEnabled()` / `setIblEnabled(bool)` / `fxaaEnabled()` / `setFxaaEnabled(bool)` | 访问或设置随场景持久化的 IBL 与 FXAA 开关 |

---

## 精确射线拾取（`pick`）

```cpp
// 方式一：通过视口归一化坐标 [0,1]（左上角为 (0,0)，右下角为 (1,1)）拾取
if (const auto hit = scene.pick(extent, normalizedPos))
{
    // hit->id 为命中实体，hit->parameter ∈ [0, 1]
}

// 方式二：直接传入世界空间线段 Math::LineSegment
if (const auto hit = scene.pick(worldSegment)) { ... }
```

1. **粗筛**：仅遍历可见、持有模型且 `model->bounds()` 有效的实体，依次使用实体世界空间 `Math::Aabb` 与每个子绘制项的世界 `Math::Aabb` 执行 [Math::intersectSegment](./math.md#几何求交函数) 过滤。
2. **精确求交**：将世界线段变换至子网格局部空间（包含实体父子层级与模型源节点矩阵，跳过奇异矩阵），以双精度调用 `Math::intersectSegmentTriangle` 对静态几何执行双面三角形检测（拾取几何为空时回退使用世界 AABB 入盒参数）。
3. **结果优先级**：返回全局最小命中参数 $t \in [0, 1]$ 的 `PickHit`；参数相等时按较小 `EntityId::value()` 取先者。透明度（`Blend` / `Mask`）仅影响渲染，不影响几何拾取。

---

## Transform 与 Camera

### Transform（`transform.h`）

```cpp
using Incubator::Scene::Transform;

Transform pose({1, 2, 3}, glm::angleAxis(glm::radians(90.0f), glm::vec3(0, 0, 1)), {2, 3, 4});
pose.setPosition({2, 0, 0});
const glm::mat4 model = pose.matrix();  // T * R * S（GLM 列向量）
```

- 构造与 `setRotation` 接收有限、非零长度的四元数并在内部以 `double` 精度归一化（防止极端值溢出）；`position` 与 `scale` 须为有限值（支持零缩放与负缩放）。非法参数抛出 `Error::Exception(CONFIG)` 并保持原值。

### 游戏相机组件

`scene.setCameraComponent(id, {perspective, true})` 挂载或更新相机，并清除其他相机的主标记。传入 `false` 只取消当前实体的标记。移除组件用 `removeCameraComponent(id)`。删除或移除主相机后没有自动替补，`primaryCamera()` 返回空值。运行副本和历史恢复保留主标记。

`primaryCamera()` 按需返回独立的世界空间相机，位置取世界矩阵的原点，朝向由层级旋转决定。局部前方为 `-Z`，可见性、镜像与非均匀缩放不影响视轴。根 `camera()` 仍是 Editor 与 Demo 的观察相机，设置主相机不会切换编辑视角。

[GameSession](./game.md) 在移动更新后把主相机写入运行副本的 `camera()`。无主相机时使用开局复制的观察相机。帧提取沿用同一相机和当前视口尺寸进行投影、裁剪、透明排序和级联阴影计算。

### Camera（`camera.h`）

```cpp
using Incubator::Scene::Camera;

Camera cam({0, 0, 3}, glm::quat(1, 0, 0, 0), {glm::radians(45.0f), 0.1f, 100.0f});
if (const auto extent = renderer.beginUiFrame())
{
    const auto matrices = cam.matrices(*extent);
    const auto segment  = cam.viewportSegment(*extent, {0.5f, 0.5f});
}
```

- **坐标系**：局部前向为 `-Z`，上方向为 `+Y`。`Perspective` 约束 `0 < verticalFov < π`（弧度）、`0 < nearPlane < farPlane`。
- **`matrices(extent)`**：返回 `view`（世界刚体位姿逆矩阵 $R^{-1} T^{-1}$）与右手系、零到一深度的 Vulkan `projection`（仅在此处完成一次 Y 轴适配）。`extent` 任一轴为零时抛出 `Error::Exception(CONFIG)`。
- **`viewportSegment(extent, pos)`**：将视口内 `[0, 1]` 归一化逻辑坐标反投影为近裁面到远裁面的世界空间线段；坐标越界、零尺寸或矩阵不可逆时返回 `std::nullopt`。
- 轨道相机交互控制器位于应用层（见 [Editor 轨道相机与聚焦](../app/editor.md#轨道相机与聚焦)）。

---

## 视锥与 AABB 判断

```cpp
const auto matrices = scene.camera().matrices(extent);
const Incubator::Scene::Frustum frustum(matrices);
const bool visible = frustum.intersects(worldBounds);
```

`Scene::Frustum` 委托 `Core::Math::Frustum`（`src/runtime/core/math/frustum.h`），直接从最终 `projection * view`（设为行向量 `r0`–`r3`）按零到一深度约定提取六个朝内归一化平面：

| 平面 | 平面方程系数 |
|---|---|
| 左 / 右 | `r3 + r0` / `r3 - r0` |
| 下 / 上（Y 两侧） | `r3 + r1` / `r3 - r1` |
| 近 / 远 | `r2` / `r3 - r2` |

`intersects` 以 `double` 精度计算沿法向最远的包围盒角点距离，带有固定边界容差 `1e-5`（世界单位）。当包围盒跨面、包含视锥、存在非有限端点或视锥平面退化时，保守地返回 `true` 以保留绘制。

---

## 内容快照、JSON 持久化与重建

### 快照与重建（`scene_description.h`、`scene_rebuild.h`）

- **`SceneDescription` 与层级校验**：`SceneDescription::valid()` 校验 `environmentPath` 规范化幂等性、全局光照有效且 `lighting.localLights` 为空、实体灯光参数和数量、相机投影与主标记唯一性、`display.valid()`、`shadows.valid()`、`clearColor` 分量位于 `[0, 1]`、全部实体名称与 `materialOverrides`（非空须有 `model`、参数合法且槽位不重复）以及父级层级合法性；`findInvalidParentHierarchy(entities)` 返回首个非法父级索引、自指或循环的 `HierarchyValidationError{entityIndex, reason}`。
- **`captureScene(scene, clearColor)`**：按创建顺序复制全部实体（含隐藏、无模型及离屏实体）、相机、原始光照、显示设置、环境路径、`shadows`、`iblEnabled`、`fxaaEnabled` 与 `clearColor`（sRGB RGB + 线性 alpha，分量均在 `[0, 1]`）。结果纯数据化，不含 `EntityId` 或 GPU 引用。
- **`rebuildScene(description, resolveModel, resolveMaterialOverride)`**：前置校验描述合法性，通过调用方回调解析共享模型并按需重建各槽位 `PreparedMaterialOverride`，返回 `RebuiltScene{scene, clearColor}`。任一环节失败抛出异常，不产生半成品场景。

### 版本化 JSON 规范（`scene_file.h`）

提供 `encodeScene` / `decodeScene` 与接收 `FileIO` 的 `readScene` / `writeScene`。使用无 BOM 的 UTF-8 JSON，读取兼容 `1.0` 至 `1.8`（读入 `1.0–1.4` 旧文件时保持原有默认生效行为：`shadows = defaultSceneShadows()` 且 `iblEnabled = false`、`fxaaEnabled = false`；读入 `1.0–1.5` 的旧 `lighting.localLights` 时先校验旧父级索引，再按原顺序追加为无父级实体并清空旧数组，不改写原文件），存在脚本组件时写出 `1.8`，否则存在实体相机时写出 `1.7`，其余场景写出 `1.6`（从 `1.6` 起拒绝旧 `lighting.localLights`；JSON 中 `environmentPath`、`iblEnabled` 与 `fxaaEnabled` 序列化于 `display` 对象下，`shadows` 为根对象成员并保存全部 16 项参数且不写派生矩阵与 GPU 句柄）：

| 版本 | 新增字段与特性 |
|---|---|
| **1.0** | 基础根实体列表（`model` 可为 `null`、`transform` TRS 四元数 `xyzw`、`visible`、`name`）、`camera`（弧度制 `verticalFov`）、方向光 `lighting`、`display`（`off` / `reinhard`、`exposureEv`）、`clearColor` |
| **1.1** | 实体父级索引 `entities[].parent`（可空整数组索引） |
| **1.2** | 实体 PBR 材质覆盖 `entities[].materialOverrides` |
| **1.3** | 旧版 `lighting.localLights`（最多 16 盏 `"point"` / `"spot"`）、`display.toneMapping: "aces"`、`skyboxEnabled`、`bloomEnabled`、`bloomThreshold`、`bloomIntensity` |
| **1.4** | `display.environmentPath`（空串代表内置棚拍）、`ssaoEnabled`、`ssaoRadius`、`ssaoBias`、`ssaoIntensity`，以及旧局部光源 `castShadow` |
| **1.5** | `display.iblEnabled`、`display.fxaaEnabled` 以及根 `shadows` 对象（`enabled`、观察体 `center`/`halfExtent`/`nearPlane`/`farPlane`、`resolution`、偏移/拟合、级联 CSM 与聚光灯阴影参数） |
| **1.6** | 实体可选组件 `entities[].light`（`type`/`enabled`/`color`/`intensity`/`range`/`innerConeAngle`/`outerConeAngle`/`castShadow`，位置与旋转仅存 `transform`）；移除 `lighting.localLights` |
| **1.7** | 实体可选 `camera`，包含布尔值 `primary` 和 `perspective`（`verticalFov` 弧度、`nearPlane`、`farPlane`）。最多一台主相机，旧文件不生成相机实体。 |
| **1.8** | 实体可选 `script` 对象（`{"path": "scripts/player.lua"}`），仅存规范化后的项目资产根相对 `.lua` 路径；缺失脚本文件不影响场景加载与保存。 |

```json
{
  "version": 1,
  "minorVersion": 6,
  "entities": [{
    "name": "示例模型",
    "parent": null,
    "model": {
      "path": "models/example.gltf",
      "prepare": {
        "mipMode": "fullChain",
        "sampler": {"minFilter": "linear", "magFilter": "linear", "mipFilter": "linear"},
        "shading": "lambert"
      }
    },
    "transform": {"position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
    "visible": true
  }],
  "camera": {"position": [0, 0, 6], "rotation": [0, 0, 0, 1], "perspective": {"verticalFov": 0.7853982, "nearPlane": 0.1, "farPlane": 100}},
  "lighting": {"direction": [0, 0, -1], "color": [1, 1, 1], "intensity": 1, "ambient": 0.1},
  "display": {"toneMapping": "reinhard", "exposureEv": 0},
  "clearColor": [0.12, 0.16, 0.22, 1]
}
```

> **写入行为**：`writeScene` 先在内存中完整编码并校验，再内部调用 `FileIO::createTemporarySibling` 写入同目录独占临时文件，在刷盘并关闭句柄后通过 `FileIO::replaceFile` 原子替换目标文件（失败时自动清理临时文件）。

---

## 场景帧提取

```cpp
if (const auto extent = renderer.beginUiFrame())
{
    // 在 UI 阶段完成场景编辑后直接从 Scene 提取本帧快照（或使用显式覆写重载）：
    auto frame = Incubator::Scene::extractSceneFrame(scene, *extent, true, selectedEntities);
    renderer.imgui().endFrame();
    if (frame)
    {
        renderer.drawSceneTarget(sceneOutput, frame->input(), clearColor, recordUi);
    }
}
```

```cpp
// 推荐重载：直接读取 scene.shadows() 与 scene.iblEnabled()（尺寸任一为零时返回 std::nullopt）
std::optional<SceneFrame> extractSceneFrame(
    const Scene& scene, Render::FrameExtent extent,
    bool frustumCulling, std::span<const EntityId> selectedEntities);

// 显式参数覆写重载（单选与多选）
std::optional<SceneFrame> extractSceneFrame(
    const Scene& scene, Render::FrameExtent extent,
    bool frustumCulling = true, const Render::ShadowSettings& shadows = {},
    bool iblEnabled = false, EntityId selectedEntity = {});

std::optional<SceneFrame> extractSceneFrame(
    const Scene& scene, Render::FrameExtent extent,
    bool frustumCulling, const Render::ShadowSettings& shadows,
    bool iblEnabled, std::span<const EntityId> selectedEntities);
```

### 提取与借用规则

1. **主场景绘制列表（`draws`）**：
   - 遍历可见且绑定模型的实体，开启 `frustumCulling` 且 `model->bounds()` 有效时，先执行实体级世界 `Math::Aabb` 视锥裁剪；对于含多个绘制项（`draws().size() > 1`）且子网格 `drawBounds()` 有效的模型，进一步逐子网格执行主相机视锥裁剪，剔除完全位于视锥外的子网格（整模边界缺失或子网格边界不可用时保守保留全部对应绘制项）。
   - 展开 `entityWorldMatrix * cachedDraw.model` 并应用实体槽位材质覆盖。
   - 按 **`Opaque → Mask → Blend`** 分段排序输出；其中 `Blend` 段按绘制项世界包围盒中心（不可用时取世界平移位置）变换至视图空间深度，执行从远到近的稳定排序。
2. **阴影投射列表（`shadowDraws`）**：
   - 启用方向光阴影或场景中存在有效投影聚光灯时，在主相机视锥裁剪之前遍历全部可见且有模型的实体，收集所有 **`Opaque` 与 `Mask`** 绘制项（排除 `Blend`），并累积不受主相机裁剪影响的全局 `casterBounds`；逐级联与逐聚光灯的视锥裁剪随后在 Render 阴影 Pass 录制阶段按各层投影矩阵执行。
   - 有效尺寸下，启用的方向光阴影参数校验失败会抛出 `Error::Exception(CONFIG)`。
3. **选中轮廓列表（`outlineDraws`）**：
   - 沿用主绘制的可见性与实体/子网格级视锥裁剪规则，为传入的选中集合（去重）展开绘制项，用于离屏视口的选中描边合成。
4. **生命周期借用**：
   - `SceneFrame` 独立拥有 `draws`、`shadowDraws`、`outlineDraws` 与相机/光照/显示参数快照，修改或销毁 `Scene` 不会影响已提取帧。
   - `SceneFrame::input() const &` 为左值限定成员函数（禁止在临时右值上调用），生成的 `FrameInput` 仅借用 `SceneFrame` 的 `vector` 存储；提交期间须保持 `SceneFrame` 与对应模型的 `PreparedModel` / `PreparedMaterialOverride` 存活。
