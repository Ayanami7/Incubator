# Math 几何与求交工具

`Core::Math` 提供与场景和渲染解耦的轻量几何值类型与纯 CPU 求交函数，归入 `IncubatorRuntime`。

- **头文件**：`#include "runtime/core/math/aabb.h"`、`#include "runtime/core/math/frustum.h"`
- **命名空间**：`Incubator::Math`
- **依赖**：仅依赖 GLM 与标准库

---

## 核心类型与接口

### LineSegment（三维线段）

```cpp
struct LineSegment
{
    glm::vec3 start;  // 参数 t = 0
    glm::vec3 end;    // 参数 t = 1
};
```

用于表示同一坐标空间内的有向线段（例如经相机反投影得到的视口拾取射线）。

---

### Aabb（轴对齐包围盒）

```cpp
struct Aabb
{
    glm::vec3 min;
    glm::vec3 max;

    void include(const glm::vec3& point) noexcept;
    void merge(const Aabb& other) noexcept;
    bool contains(const glm::vec3& point) const noexcept;
    std::optional<Aabb> transformed(const glm::mat4& matrix) const noexcept;
};
```

| 成员 | 约定与行为 |
|---|---|
| `min` / `max` | 需为有限值且各轴满足 `min <= max`；退化为点、线或面的零跨度盒均合法；空集合使用 `std::optional<Aabb>` 表示 |
| `include` / `merge` | 原地扩展包围盒以包含指定点或另一包围盒 |
| `contains` | 判断点是否位于包围盒内（含边界） |
| `transformed` | 对包围盒的 8 个角点应用仿射矩阵变换并重新取轴对齐极值；支持旋转、平移、剪切及非均匀/零/负缩放。若矩阵末行不是 `(0, 0, 0, 1)` 或变换后存在非有限坐标，返回 `std::nullopt` |

> **说明**：当外部资产使用特殊矩阵导致 `transformed()` 返回 `std::nullopt` 时，上层绘制与视锥裁剪会跳过剔除并保留物体绘制，不会丢弃实体。

---

### 几何求交函数

```cpp
// 线段与 AABB 求交
std::optional<double> intersectSegment(const LineSegment& segment, const Aabb& box) noexcept;

// 线段与三角形双面求交（单精度输入 / 双精度预处理线段端点重载）
std::optional<double> intersectSegmentTriangle(const LineSegment& segment,
                                               const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) noexcept;
std::optional<double> intersectSegmentTriangle(const glm::dvec3& start, const glm::dvec3& end,
                                               const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) noexcept;
```

- **`intersectSegment`**：基于 Slab 算法求线段进入包围盒的最小参数 $t \in [0, 1]$。线段起点在盒内时返回 `0.0`；未相交、输入包含非有限值或 `box.min > box.max` 时返回 `std::nullopt`。
- **`intersectSegmentTriangle`**：以双精度计算双面线段-三角形交点，覆盖线段端点与三角形边界（内部保留 `8 * epsilon` 的重心坐标舍入余量）。当输入非有限、三角形退化、线段与三角形平行或交点不在 `[0, 1]` 范围内时返回 `std::nullopt`。双精度重载便于调用方在执行世界→局部矩阵逆变换后直接保留高精度端点。

---

### Frustum（六平面视锥体）

```cpp
class Frustum
{
public:
    explicit Frustum(const glm::mat4& viewProjection) noexcept;

    bool intersects(const Aabb& bounds) const noexcept;
};
```

- **构造约定**：直接从 Vulkan 零到一深度范围的裁剪矩阵（通常为 `projection * view`，支持透视与正交投影）提取六个单位化朝内平面（左、右、下、上、近 `z >= 0`、远 `z <= w`）。
- **`intersects`**：对 `Aabb` 执行保守相交判定（带 `1e-5` 世界空间边界容差）。若包围盒接触平面、输入矩阵或包围盒包含非有限值，或视锥平面退化不可用，均保守返回 `true` 以避免误剔除。
- **使用范围**：供 `Scene::Frustum`（主相机视锥裁剪）与 `Renderer`（方向光级联与聚光灯逐层阴影视锥裁剪）共享复用。

---

## 使用示例

```cpp
#include "runtime/core/math/aabb.h"

using namespace Incubator::Math;

Aabb box{{0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}};
box.include({2.0f, 0.5f, 0.5f});

if (const auto worldBox = box.transformed(entityMatrix))
{
    const LineSegment ray{{0.0f, 0.5f, -5.0f}, {0.0f, 0.5f, 5.0f}};
    if (const auto hitT = intersectSegment(ray, *worldBox))
    {
        // 进一步做精确三角形检测...
    }
}
```
