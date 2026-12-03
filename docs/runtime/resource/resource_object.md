# ResourceObject 运行时对象基类

`ResourceObject` 是所有 CPU 侧已加载资源对象的抽象基类，仅保存身份与类型，具体资产载荷由派生类持有。

- **头文件**：`#include "runtime/resource/resource_object.h"`（实现位于 `resource_object.cpp`）
- **命名空间**：`Incubator::Resource`

---

## 类型定义

```cpp
class ResourceObject
{
public:
    virtual ~ResourceObject() = default;

    ResourceId id() const noexcept { return id_; }
    ResourceType type() const noexcept { return type_; }

    ResourceObject(const ResourceObject&) = delete;
    ResourceObject& operator=(const ResourceObject&) = delete;

protected:
    ResourceObject(ResourceId id, ResourceType type);
};
```

---

## 设计要点与派生类

- **禁止拷贝**：`ResourceObject` 实例统一托管在 `ResourceRegistry` 的全局条目中，通过 `CpuResource` 引用计数共享。
- **单一职责**：路径唯一真源位于 `AssetInfo`，加载与卸载逻辑由 `LoaderBase` 与 `ResourceManager` 承担，对象自身只保存不可变的 CPU 数据。
- **内置派生类**（均声明为 `final`）：
  - `ShaderResource`（`ResourceType::SHADER`）：保存 SPIR-V 二进制字数组。
  - `TextureResource`（`ResourceType::TEXTURE`）：保存 sRGB RGBA8 二维像素。
  - `FloatTextureResource`（`ResourceType::TEXTURE`）：保存线性 RGBA16F 浮点 2D 或 Cubemap 多级 mip 载荷。
  - `ModelResource`（`ResourceType::MODEL`）：保存静态模型几何、材质、内嵌纹理、部分与节点层级。
