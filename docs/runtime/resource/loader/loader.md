# Loader 资源加载桥接

Loader 层负责从 [AssetSource](../asset_source.md#单目录资产源assetsource) 读取磁盘文件并解析构造具体的 [ResourceObject](../resource.md#resourceobjectresource_objecth) 载荷，按 `ResourceType` 注册到 [ResourceManager](../resource_manager.md)。

- **头文件**：`#include "runtime/resource/loader/loader_base.h"`
- **命名空间**：`Incubator::Resource`

---

## LoaderBase 接口

```cpp
struct LoaderResult
{
    std::unique_ptr<ResourceObject> object;
    std::string failure;
    bool reported = false;  // 标记失败是否已由 Loader 记录日志
};

class LoaderBase
{
public:
    virtual ~LoaderBase() = default;

    // 返回带详细原因的加载结果；默认适配器包装 load()
    virtual LoaderResult loadResult(const ResourceId& id, std::string_view virtualPath);

    // 同步读取并构造 ResourceObject
    virtual std::unique_ptr<ResourceObject> load(const ResourceId& id,
                                                 std::string_view virtualPath) = 0;
};
```

### 错误处理与虚拟路径契约

1. **异常与失败传递**：
   - Loader 在读取或解析失败时可直接抛出带具体上下文的 `Error::Exception`（或返回 `nullptr`）。
   - 经 `ResourceManager::hold<T>()` 调用时，门面统一捕获异常并在需要时记录一次 `Error` 日志，将原因填充到 `CpuResource::failure()`；因此具体 Loader 无需各自重复 `try/catch` 记日志。
   - 若调用方绕过 `ResourceManager` 直接调用 `load()`，则由调用方自行处理异常。
2. **路径边界**：
   - 传给 `load()` 的 `virtualPath` 已在登记边界通过 `canonicalizeResourceKey` 规范化。
   - Loader 统一通过构造时注入的 `AssetSource`（`resolve` / `open`）访问文件；对于模型内部引用的纹理或 `.bin` / `.mtl` 等新声明路径，由 [ModelLoader](./model_loader.md) 按声明文件目录重新解析并复核资产根范围。
3. **生命周期顺序**：Loader 借用 `AssetSource`，`AssetSource` 借用 `FileIO`。在销毁 `AssetSource` 或 `FileIO` 之前，必须先释放全部 `CpuResource` 持有并调用 `ResourceManager::instance().reset()` 销毁路由表中的 Loader。

---

## 扩展自定义 Loader 步骤

1. 新建 `<name>_loader.h / .cpp`，继承 `LoaderBase` 并声明为 `final`（按需覆盖 `loadResult` 或实现 `load`）。
2. 若引入新 CPU 载荷类型，新建继承 `ResourceObject` 的 `final` 派生类，并在 `ResourceType` 枚举中通过 `Utils::constHash(...)` 添加对应类型。
3. 在 `src/runtime/CMakeLists.txt` 的 `RESOURCE_HEADERS` / `RESOURCE_SOURCES` 中登记新文件。
4. 在 `test/runtime/CMakeLists.txt` 的 `runtime_asset_cpu_test` 中编写基于真实 `FileIO` + 临时目录或受控 Mock `FileHandle` 的测试。

---

## 内置加载器索引

| 加载器 | 文档 | 负责资源类型与格式 |
|---|---|---|
| `ShaderLoader` | [shader_loader.md](./shader_loader.md) | 预编译 SPIR-V 字节码 → `ShaderResource` |
| `TextureLoader` | [texture_loader.md](./texture_loader.md) | PNG / JPEG → `TextureResource`；Radiance HDR / KTX1 → `FloatTextureResource` |
| `ModelLoader` | [model_loader.md](./model_loader.md) | 静态 glTF 2.0 / GLB / OBJ → `ModelResource` |
