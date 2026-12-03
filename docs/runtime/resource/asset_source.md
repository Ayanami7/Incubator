# AssetSource 资产源与外部导入

`AssetSource` 与 `importExternalModel` 负责把引擎相对虚拟路径安全映射到单个本地物理资产目录，并支持将外部模型及其依赖安全复制到该资产根内。

- **头文件**：`#include "runtime/resource/asset_source.h"`、`#include "runtime/resource/asset_importer.h"`
- **命名空间**：`Incubator::Resource`

---

## 单目录资产源（`AssetSource`）

`AssetSource` 借用 `FileIO::FileIO`，在构造时捕获并规范化单个绝对物理目录根（默认按构造时 `cwd` 解析为 `<cwd>/assets`）。后续工作目录变化不会影响已绑定资产源的路径解析；物理根路径只用于文件访问和诊断日志，不进入 `ResourceId`、`ModelReference` 或场景文件持久化。

```cpp
enum class AssetKind
{
    Directory,   // 子目录
    Model,       // .obj / .gltf / .glb
    Texture,     // .png / .jpg / .jpeg
    Dependency,  // .bin / .mtl
    File         // 其他普通文件（含 .hdr / .ktx 等扩展名）
};

struct AssetEntry
{
    std::string name;  // 原始 UTF-8 名称
    std::string path;  // 规范化小写 ASCII 虚拟路径
    AssetKind kind;
};

class AssetSource final
{
public:
    explicit AssetSource(FileIO::FileIO& fileIO, const std::filesystem::path& root = "assets");

    const std::filesystem::path& root() const noexcept;
    std::filesystem::path resolve(std::string_view virtualPath) const;
    bool exists(std::string_view virtualPath) const;
    std::vector<AssetEntry> listDirectory(std::string_view directory = {}) const;
    std::unique_ptr<FileIO::FileHandle> open(
        std::string_view virtualPath, FileIO::ShareMode share = FileIO::ShareMode::Read) const;
    FileIO::FileIO& fileIO() const noexcept;
};
```

### 约束与生命周期顺序

1. **词法越根校验**：`resolve` / `open` / `exists` 校验相对 UTF-8 路径，拒绝空路径、`"."`、绝对路径、盘符/UNC 与词法越出根目录的 `..` 路径（仅 `listDirectory(".")` 合法，表示资产根）。`listDirectory` 返回按 `path` 排序的直接子项，忽略目录符号链接与重解析点（直接请求其子路径同样被拒绝）。
2. **文件分类说明**：`AssetKind` 仅根据扩展名提示候选类别（其中 `AssetKind::Texture` 仅匹配 `.png` / `.jpg` / `.jpeg`，而 `.hdr` / `.ktx` 在目录枚举中归为 `AssetKind::File`），不代表内容已通过解码或校验；`listDirectory` 与 `ResourceManager::query()` 不触发登记或加载。
3. **会话初始化与清理顺序**：
   - 启动：`FileIO` → `AssetSource` → `ResourceManager::bindAssetSource(&source)` → `registerLoader(...)`
   - 退出：释放全部 `CpuResource` 持有 → `ResourceManager::reset()` 清除路由 → `bindAssetSource(nullptr)` → 销毁 `AssetSource` → 销毁 `FileIO`
   - 当仍有注册的 Loader、未释放的 `CpuResource` 持有或挂载对象时，换绑或解绑资产源会抛出 `Error::Exception(CONFIG)` 并保持原状态；零持有且无挂载对象的历史身份登记可在换绑时保留。

---

## 外部模型文件导入（`AssetImporter`）

```cpp
struct ModelImportOptions
{
    std::string targetDirectory = "models";  // 目标虚拟父目录；空字符串表示资产根
};

struct ImportedModelResult
{
    std::string virtualPath;                        // 导入后主模型文件的规范虚拟路径
    std::string targetDirectory;                    // 新建独立子目录的规范小写虚拟路径
    std::vector<std::string> copiedVirtualPaths;    // 本次复制的所有文件规范小写虚拟路径
};

ImportedModelResult importExternalModel(AssetSource& targetSource,
                                        const std::filesystem::path& externalSourcePath,
                                        const ModelImportOptions& options = {});
```

### 导入规则与原子回滚

- **支持格式**：静态 `.gltf` 2.0、`.glb` 2.0 与 `.obj`（仅依赖纯 CPU 路径校验与文本/容器解析）。
  - **glTF**：要求 `buffers` 与 `images` 每项均声明外部字符串 `uri`，按模型文件所在目录解析 `.bin` 与 PNG/JPEG 纹理并保留相对层级复制。
  - **OBJ**：收集 `mtllib` 声明的 `.mtl` 及其合法 `map_Kd` 引用的 PNG/JPEG 贴图（相对 MTL 目录解析）；会按 Assimp 参数规则跳过可识别的纹理选项（如 `-mm`、`-clamp`、`-bm` 等），但通过源码预检拒绝 `-o` / `-s` / `-t` / `-type` 等不支持选项及同一材质重复声明 `map_Kd`。
  - **GLB**：校验容器头与内嵌依赖后按单文件复制。
- **目标目录命名与小写折叠**：在 `options.targetDirectory` 下为本次导入创建独立子目录 `<stem>`；若已存在同名目录或文件，则自动追加数字后缀（`<stem>_1`、`<stem>_2`……）。返回的 `targetDirectory`、`copiedVirtualPaths` 与 `virtualPath` 均经 `Path::toLowerASCII` 折叠为规范小写虚拟路径。
- **边界校验与失败回滚**：依赖文件必须可读且位于外部模型所在目录子树内，拒绝绝对路径、盘符路径、`data:` 内嵌 URI 与目录重解析点（异常码 `IO`）。复制任意环节失败时，自动删除本次已创建的文件与目录，确保目标资产根干净。
- **工作目录说明**：使用默认资产源（`<cwd>/assets`）的应用（如从 `build/` 启动的 Editor）会把文件导入至 `build/assets/`；清理构建目录会同步移除该目录下的导入文件。
