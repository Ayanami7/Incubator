# Editor 场景编辑工具

`app/editor/` 是基于 `IncubatorRuntime` 与 [IncubatorAppCommon](./common.md) 构建的正式场景编辑器，构建目标为 `Incubator`（输出 `Incubator.exe`）。

编辑器内部按职责组织。

- `editing/` 负责编辑控制、操作历史与选择状态。
- `ui/` 包含 `EditorView`、面板绘制、主题和共用控件。
- `viewport/` 负责 Gizmo、选框、调试辅助线与截图。
- `assets/` 包含资产浏览、拖放与缩略图代码。程序图标存放在 `resources/`，项目内容存放在仓库根目录的 `assets/`。

---

## 游戏相机与 Play

在 Objects 面板的 `+` 菜单选择 `Camera`，从当前观察视角创建游戏相机。也可以在已有对象的 Properties → Object → Add Component 中添加 Camera，沿用该对象的层级和变换。首台相机自动设为主相机，后续添加保留现有主相机选择。

在 Camera 区域勾选 `Primary camera` 可切换主相机，也可以取消主标记、调整垂直视角（度）和近远裁剪面。移除组件会保留对象。相机编辑支持撤销、重做及场景保存，独立于编辑观察视角和书签。

1. 点击顶部 `Play` 预览当前内存中的场景，包含未保存的改动。若无主相机，使用开始时的观察视角。请先完成正在进行的文件对话框。
2. 运行期间单视口占用工作区，顶部显示状态、运行秒数和对象数。使用 `Pause` 暂停、`Resume` 继续。失焦、最小化或视口尺寸无效时自动暂停，恢复窗口后须手动继续。
3. 点击 `Stop` 返回编辑。运行和暂停期间不处理编辑、文件、项目、资产与书签操作。运行改动随副本释放，原选择、历史和文件关联保留。关闭窗口会先结束运行，再检查编辑文档的未保存改动，取消关闭后回到编辑模式。

控件请求在下一帧起始时生效。Play 启动时通过当前项目的 `AssetSource` 读取并执行已挂载的 Lua 5.5.1 实体脚本（无脚本场景不创建 VM）；运行与停止均不影响原场景选择、历史和文件。

### 创建、挂载与运行 Lua 实体脚本

1. 在活动项目的 Edit 状态下，点击 `Assets` 工具栏的 `New Script`（无活动项目或 Play / Pause 期间不可用）。输入文件名（允许省略一个不区分大小写的 `.lua` 后缀，首字符须为 ASCII 字母或下划线，其余为 ASCII 字母、数字或下划线，拒绝路径、空白、重复扩展名及 Windows 保留设备名），点击 `Create` 或按 `Enter` 在 `assets/scripts/` 下独占新建默认行为模板（UTF-8 无 BOM、LF、末尾换行，不会覆盖同名文件）。创建成功后自动刷新并聚焦新条目，但不自动打开、执行、选中实体或挂载；**文件创建属于磁盘操作，不随场景 Undo/Redo 撤销**。也可以继续在外部编辑器中创建 `.lua` 脚本（包括已有中文路径）。
2. 在 `Objects` 单选目标实体，点击 `Assets` 面板中 `.lua` 文件行的 `Attach Script`（已有脚本时显示 `Replace Script`）；也可以通过 `Properties → Object → Add Component → Script` 跳转至 `Assets` 面板。多选或无选中时挂载按钮禁用。
3. **外部编辑、定位与打开项目**：在 `Assets` 列表或网格双击 `.lua` 文件、右键 `Open Script` 或点击 `Properties → Object → Script → Open` 可用 VS Code 打开脚本（有可信行号时通过 `--goto` 跳行）；右键 `Reveal in Explorer` 可在资源管理器中选中文件。`File → Open Project in VS Code` 与命令面板同名命令始终打开当前活动项目根目录（不打开 `assets/` 或当前浏览子目录，也不生成工作区配置）。Windows 下优先查找 `%LOCALAPPDATA%/Programs/Microsoft VS Code/Code.exe`，其次 `%ProgramFiles%/Microsoft VS Code/Code.exe`；仅打开单个文件时若未安装 VS Code 则回退系统 `notepad.exe` 并提示不支持跳行，打开项目找不到 VS Code 时直接提示路径。以上操作仅在有活动项目的 Edit 模式下可用，不修改场景、历史或磁盘文件。
4. **手动语法检查与 Console 导航**：在 `Assets` 右键 `.lua` 文件执行 `Check Syntax`，仅对当前磁盘文件执行纯文本编译检查（未挂载也可检查，不执行代码、不监听保存）；成功提示 `Syntax OK`，失败以 `Script` logger 记录一次并更新 `Console` 顶部导航条。Play 装载、`start`、`update` 的脚本失败同样会在 `Console` 顶部保留最近一次失败（来源、虚拟路径、可选一基行号、`Open Script` 与 `Copy Path`；文件缺失仍可复制路径但禁用打开），退回 Edit 时保留，开始新检查/新 Play、切换项目或文档、点击 `Clear` 时清除。`Console` 筛选栏提供默认关闭的 `Script` 开关（仅匹配 `Script` logger，与级别和关键词取交集）。
5. `Properties → Object` 的 `Script` 区块显示规范化相对路径，并提供 `Open`、`Replace` 与 `Remove`。添加、替换、移除均记入 Undo/Redo 历史；缺失脚本文件不影响场景打开、保存与修复。
6. 无需选中任何对象，直接点击顶部 `Play` 即可同时运行所有挂载了脚本的实体。停止后在外部修改脚本（例如调整移动速度），再次点击 `Play` 立即生效，无需重新编译 C++。
7. 文本输入、弹窗、组合键或视口失去键盘焦点时，`Input.movement()` 返回 `(0, 0)`。装载或 `start` 失败会阻止启动并显示 `Cannot start Play`；`update` 失败会立即停止剩余回调，并在下一帧退回编辑模式，保留未保存修改和撤销栈，错误信息显示在状态栏与 `Console`。

### 生成 LuaLS 类型声明（可选）

1. 在活动项目的 Edit 模式下执行 `Tools → Generate Lua API Definitions`（命令面板亦提供同名入口），将运行目录部署的 `editor_resources/incubator.lua` 原子导出至 `<projectRoot>/.incubator/scripting/incubator.lua`（不会出现在项目 `assets/` 中，也不改变场景或撤销历史）。
2. 内容一致时提示已是最新且不写盘；内容不同时先弹出确认框显示目标绝对路径，确认后才替换，取消或失败保留原文件。引擎不会在打开项目、Play 或构建时自动覆盖用户副本。
3. 使用 `File → Open Project in VS Code` 打开项目根，在用户自己的 `.vscode/settings.json` 或 `.luarc.json` 中手动配置 `Lua.workspace.library` 指向项目相对路径 `.incubator/scripting`：

```json
{
    "Lua.workspace.library": [".incubator/scripting"]
}
```

> 引擎不会自动写入 `.vscode` 或 `.luarc` 配置，也不检测或安装 LuaLS；未安装 LuaLS 不影响构建、创建脚本和 Play。声明文件仅用于编辑补全，不会放宽运行时白名单。

> 仅运行用户主动 Play 的本地受信任项目脚本；打开项目、载入场景、浏览资产、缩略图生成与 Demo 均不执行脚本。

## 构建与启动

场景保存在项目的 `scenes/` 下。另存为时输入 `world` 会保存为 `world.json`，也可直接输入 `.json` 文件名，扩展名不区分大小写。其他扩展名会在写入前被拒绝。
从最近场景或 `--scene` 打开文件时，优先向上查找同时包含 `scenes/` 和 `assets/` 的最近项目根目录。仅有 `scenes/` 的项目仍可启动。

按 [开发工作流](../../WORKFLOW.md) 完成编译后，程序启动时将工作目录设为可执行文件所在目录（运行目录与用户配置隔离约定详见 [CMake 构建结构](../cmake.md#正式应用目标appeditor)）：

```powershell
./build/debug/bin/Incubator.exe
```

- **启动配置与默认 Studio 副本**：从 `<cwd>/incubator.json` 读取窗口尺寸、标题与 `startupScene`（默认 `assets/templates/studio/scenes/studio.json`，详见 [common.md](./common.md#启动配置)）；支持通过 `--project <目录>` 或 `--scene <场景文件>` 指定独立项目/场景启动。无显式参数与最近记录时，首次启动将 `<cwd>/assets/templates/studio/` 完整复制至默认项目根目录下的 `Studio/`（优先读取 `%LOCALAPPDATA%/Incubator/projects_root.txt` 配置的绝对路径，未配置时回退至系统文档目录 `Documents/Incubator/Studio/`）并加载该用户副本；若现有副本部分缺失、复制冲突或模板缺失，则进入空白可编辑状态并提示通过 `File → Create Studio Copy from Template...`（命令面板亦提供入口）另选目录恢复，绝不覆盖用户原有作品；配置、显式目标或必需资产失败时记录日志并返回非零退出码。
- **内置模板资产**（随构建单向部署至 `<build>/bin/assets/templates/studio/`，仅包含一份初始作品 `scenes/studio.json`）：
  - 主体模型：`assets/models/studio/scifi_helmet/SciFiHelmet.gltf`（CC0-1.0 PBR 头盔，含基色、法线与金属粗糙度贴图）
  - 展台与背景：`assets/models/studio/pedestal.obj`（双阶倒角深灰展台）与 `assets/models/studio/backdrop.obj`（中性灰弧形无缝棚拍背景）
  - 默认展示参数：默认开启棚拍 IBL（`Poly Haven Studio Small 09`）、`ACES Filmic` 色调映射、方向光 3 级联阴影（`2048`）、冷色轮廓与柔光补光、`SSAO`、`FXAA` 及柔和 `Bloom`（旧版测试场景 `mixed`、`shadows`、`pbr-showcase` 与 `lighting-showcase` 仅保留在 `test/fixtures/` 供自动化测试消费，不进入正式构建目录）

---

## 停靠工作区与面板布局

默认主窗口尺寸为 `1920×1080`，采用基于 ImGui Docking 的单窗口五面板布局，布局状态保存在用户配置目录 `%LOCALAPPDATA%/Incubator/layout.ini`（测试或只读目录场景自动回退而不写工作目录）：

```text
┌──────────┬──────────────────────────────┬────────────┐
│          │            Scene             │            │
│ Objects  │      (工具条 + 离屏视口)      │ Properties │
│          ├──────────────────────────────┤ (Object /  │
│          │      Assets / Console        │   Scene)   │
│          │         (底栏标签页)          │            │
└──────────┴──────────────────────────────┴────────────┘
```

- **排版自适应**：窄窗口下自动约束左右侧栏（保留至少 30% 中央宽度）与底栏比例（不超过 42% 高度）；面板拖出为独立浮窗时按当前 DPI 字号自动适配紧凑初始大小。
- **面板恢复与专注预览**：可通过关闭按钮或 `View` 菜单独立开关五个面板；按 `Shift+Space`、点击视口工具条的专注按钮或通过 `Ctrl+K` 执行 `Toggle Focus Viewport` 可一键临时隐藏其他面板最大化视口，再次触发精确恢复原状而不覆写 `layout.ini`（专注期间手动打开其他面板或执行 `View → Restore default layout` 会自动退出专注模式）。执行 `View → Restore default layout` 可一键恢复全部面板与默认停靠比例（不会自动覆盖用户既有布局配置）。
- **字体与缩放**：`Render::Integration::ImGuiRenderer` 将 Lucide 图标合并到 Noto Sans SC 界面字体。DPI 变化时重建字体图集，图标字体缺失时使用文字标签。
- **窗口图标与资产根**：启动时从运行目录的 `editor_resources/app_icon.png` 加载图标。`Assets` 面板的浏览根绑定当前活动项目根下的 `assets/`（默认 Studio 用户副本的 `assets/`，不再扫描引擎只读目录或旧测试残留）。

---

## 功能与交互操作

### 1. 大纲（`Objects`）与多选

| 操作 / 控件 | 说明 |
|---|---|
| **树形列表与行内可见性** | 按同级创建顺序展示层级缩进、实体类型、名称与 `EntityId`。右侧眼睛按钮可切换该行实体的可见性，同时保留当前选中项；单选按 `H` 隐藏选中，`Alt+H` 一键显示全部隐藏实体 |
| **大纲过滤与紧凑工具栏** | 顶部工具栏提供 `+` 创建菜单（基础几何体、`Empty Object`、导入外部模型）、名称/`#id` 搜索框与 `More...` 菜单；子级命中过滤时自动保留并展开其祖先路径 |
| **多选操作** | 单击替换选择；`Ctrl + 点击` 切换单项选中；`Shift + 点击` 在当前可见行中从锚点连续区间选中 |
| **父子层级操作** | 支持在大纲内直接拖拽实体设父级，拖到列表底部空白区可解绑为根节点（均保留局部变换并防循环）；`Objects → More...` 亦提供 `Parent selected to...` 与 `Unparent selected`，成功变更记 1 步撤销 |
| **实体右键菜单与行内重命名** | 双击实体行、单选按 `F2` 或右键 `Rename` 可原地行内重命名（`Enter` / 失焦提交，`Esc` 取消，未变化不入栈）；右键还可复制、聚焦相机、切换可见性、解除父级或删除该实体 |
| **创建与批量编辑** | `Create` 菜单、大纲右键 / `More...` 与 `Ctrl+K` 提供 `Cube`/`Sphere`/`Plane`/`Cylinder`/`Torus` 5 种单位尺寸 PBR 基础几何体一键创建（按需幂等复制至当前项目 `assets/primitives/`，不覆写用户同名文件且不改 Scene JSON）；`New model / Create object` 仍可按预设添加模型；`Show selected` / `Hide selected`、`Duplicate`（保持集合内父子关系，选中实体失效或灯光超限时整批拒绝。非空名追加`" 副本"`，空名命名为`"未命名 副本"`）、`Delete selected`（自底向上删除叶节点并保护仍有子级的节点）与 `Clear scene` 均记入撤销栈 |
| **一键落地与对齐/分布** | `Edit → Snap to Ground`（`End`，亦可在大纲右键执行）按世界 AABB 将顶层选中实体贴合至 `y = 0`；`Edit → Align` 支持多选（≥ 2）沿 X/Y/Z 轴按 `Min / Center / Max` 对齐（默认主选中实体为锚点）；`Edit → Distribute` 支持多选（≥ 3）沿 X/Y/Z 轴按包围盒中心均匀分布。自动跳过已包含选中祖先的子节点并用父世界逆矩阵回写局部坐标；零位移不置脏，整批折叠为 1 步 Undo/Redo |

### 2. 视口点选、框选与 Transform Gizmo

| 功能 | 交互规则 |
|---|---|
| **视口点选与框选** | 左键点击模型表面执行精确三角形射线拾取；在图像空白处拖过阈值触发浅蓝矩形选框（投影世界 AABB 与选框相交即选中，无模型实体按世界位置点判断）。按下时 `Shift` 追加、`Ctrl` 反选（同时按下时 `Ctrl` 优先），无修饰键点击空白清空选择 |
| **Transform Gizmo** | 视口上方工具条支持切换 `Translate (W)`、`Rotate (E)`、`Scale (R)` 与 `World / Local (X)` 坐标系（窄视口自动折入菜单）。左键优先按 8 逻辑像素容差命中 Gizmo 轴（X/Y/Z 红/绿/蓝；旋转支持外圈屏幕空间 `View` 环与球内自由 `Trackball` 轨球；单选 `Scale` 即使处于 `World` 模式也始终沿实体局部轴缩放）；单次拖拽可移出视口继续，松键折叠为 1 步撤销，失焦或最小化自动回滚至起点 |
| **多选 Gizmo 变换** | 以有效顶层选中实体（排除隐藏、父级矩阵奇异或已有选中祖先的实体）的世界位置质心为锚点；`World` 用世界轴、`Local` 用主选中旋转轴；缩放沿组轴伸缩相对位置并更新局部缩放尺度，保留实体原有旋转与镜像方向 |
| **网格吸附（`Snap / Steps...`）** | 默认关闭；开启后对平移、单轴/View 环旋转与相对缩放增量进行量化（`Trackball` 保持连续）；默认步长 `0.5` 单位 / `15°` / `0.1`（10%），下限 `0.01` / `1°` / `0.01`；拖拽期间按住 `Ctrl` 临时反转吸附开关 |
| **3D 方向轴罗盘与右键菜单** | 视口右上角独立悬浮层显示 3D 方向轴罗盘（自动避让性能悬浮卡片并按 HiDPI/视口短边自适应缩放）；短点击 `±X/±Y/±Z` 平滑飞行切换正交视角，拖动直接旋转轨道相机。视口内独立右键单击（位移小于拖拽阈值且未与左/中键手势并发）按命中实体或空白处弹出对应上下文菜单 |
| **局部光源视口点选与 Gizmo** | 开启 `Light gizmos` 时可在视口直接点选可见的点光源/聚光灯图标（与模型和大纲统一为 `EntityId` 选择），直接复用实体 Translate/Rotate Gizmo 操控位置与朝向（支持吸附、单步 Undo/Redo 及失焦/按 `Esc` 回滚）；禁用灯仍可选中，隐藏实体不显示图标 |

### 3. 属性面板（`Properties`）

`Properties` 拆分为 `Object` 与 `Scene` 两个页签（切换选中实体时保留当前页签；切页、关闭面板或切换选中时自动结算进行中的连续编辑事务）：

- **`Object` 页**：
  - 顶部可编辑名称和可见性。多选时显示主选、显隐、复制、删除、`Reset Pos / Rot / Scale` 批量重置与 `Unlit / Lambert / PBR` 批量切换 `Shading`（均折叠为单步撤销）。模型分区显示来源、网格与材质槽数，可定位至 Assets 或热重载。
  - **Transform**：点击 `X`、`Y`、`Z` 重置单轴，点击行标题旁的重置按钮重置整行；拖动数值时按住 `Shift` 可临时降速至 `0.1x` 进行精细微调。`Rotation` 保留欧拉角草稿，连续输入与拖动各折叠为单步撤销。
  - **Shading**：按 `Unlit` / `Lambert` / `PBR` 切换准备模式（源 `unlit` 材质保持不受光），复用 `ModelManager` 缓存并纳入撤销栈。
  - **Material（材质槽覆盖）**：选择源模型材质槽，可预览该槽已有的 PBR 贴图，并查看透明、双面、法线与自发光状态。支持修改基色染色、粗糙度与金属度，以及单槽或全部重置。
- **`Scene` 页**：
  - **Lighting**：编辑全局方向主光（Yaw/Pitch、2D 方向圆盘、线性 RGB、强度 `[0, 4]`、环境 `[0, 1]`）；局部光源已组件化，在 `Objects` 的 `+` 菜单创建 `Point Light` / `Spot Light`，在 `Properties → Object` 中通过 `Add Component` / `Remove Model` / `Remove Light` 与 `Light` 区段编辑单灯参数（上限 16 盏，前 4 盏有效聚光灯投射阴影）。
  - **Display & Environment**：设置背景色、`Tone mapping`（`Off` / `Reinhard` / `ACES Filmic`）、`Exposure (EV)`（`[-8, +8]`）、`Skybox`、`Bloom`（开关/阈值/强度）、`Environment (HDRI)`（按需递归枚举 `.hdr`、支持 `Refresh HDRI` 与 `Restore studio`）以及 `SSAO`（开关/半径/偏移/强度）。
  - **渲染与阴影设置（随场景 JSON 持久化并接入历史）**：`FXAA`、`IBL` 开关、`Shadows`（全局开关与参数组，兼容 1.0–1.4 旧场景的默认开启与 `depthBias = 0.003`）、`3-cascade CSM`、`Cascade Blend`（仅开启多级联 CSM 时显示，范围 `[0, 0.5]`）、`Shadow size`（`512`–`4096`）、`Spot shadow size`（存在 `Spot` 光源时显示，范围 `256`–`2048`）、`Fit scene bounds`、`Depth bias`（`[0, 0.01]`）与 `Normal bias`（`[0, 0.1]`）；连续滑块拖动经 `PanelTransactionKind::Shadows` 折叠为单步撤销。

### 4. 资产浏览、导入与热重载（`Assets` & `Console`）

- **目录浏览与缩略图**：可通过面包屑跳到上级，从列表切换到自适应列数的网格，并按名称或资产类型筛选。悬停可查看完整虚拟路径，右键可复制路径或执行对应资产操作。每帧最多为可视区域内 1 个模型或纹理条目生成缩略图，缓存上限 64 张。
- **拖放到场景**：把模型拖入场景图像会在鼠标射线与地面的交点创建并选中实体。射线与地面平行、交点在射线后方或距离过远时，实体放在相机正前方。把 HDRI 拖到 `Properties → Scene → Environment` 可切换场景环境。两种改动均可撤销、重做和保存。
- **外部导入（`Import...`）**：弹出系统文件框选择外部 `.gltf`、`.glb` 或 `.obj`，调用 `Resource::importExternalModel` 将模型及依赖复制到当前活动项目 `assets/` 目录（根目录导入至 `models/`）下的独立子目录并自动定位高亮。导入文件归当前项目所有（清理构建目录不会清除用户文档目录下的 Studio 作品与导入资产）。
- **热重载（`Reload`）**：从磁盘重新读取对应模型及依赖贴图，通过 `ModelManager::reloadByPath` 两阶段原子替换全部已缓存变体、当前场景实体与 64 步历史快照中的模型与材质覆盖，并失效关联缩略图；存在未结算事务、活跃 CPU 持有或新模型与现有材质覆盖不兼容时拒绝替换并保持原状。
- **显式清理（`More... → Clear unused models`）**：调用 `ModelManager::collectUnused()` 移出无外部持有的缓存模型并清空缩略图缓存。
- **`Console` 日志面板**：与 `Assets` 共用底栏标签组，保留最近 512 条日志。级别按钮显示各组数量，可按模块名或消息内容搜索。点击消息可展开长文本，右键可复制消息。

### 5. 文件工作流、快捷键与截图

- **持久化、项目切换与安全写盘**：`File` 菜单提供卡片化 `Projects...` 管理弹窗（集中展示当前活动项目、默认项目根目录与可一键更改按钮、`New Project...`/`Open Project...` 入口以及带 `Ready`/`Missing` 徽章与单项 `Open`/`Remove` 操作的最近项目卡片列表），并保留 `New Project...`（可选 `Studio` / `Blank` 模板并支持勾选设为默认项目根目录写回 `projects_root.txt`）、`Open Project...`、`Open Recent`（跨项目自动安全换绑 `AssetSource` 并清空缩略图与旧 HDRI 缓存，含 `Clear Recent`）、`Open Scene...`、`Save`（`Ctrl+S`）、`Save As...` 与 `Create Studio Copy from Template...`。未保存修改会在切换/新建项目、打开、清空与退出前弹出确认框。保存先写同目录临时文件、刷盘关闭后再原子替换目标，有脚本组件时写出 JSON `1.8`，否则有实体相机时写出 `1.7`，其余写出 `1.6`（读取兼容 `1.0`–`1.7` 并一次性转换旧 `localLights` 为实体）。
  > **构建副本提示**：从 `build/<配置>/bin/` 运行且未指定 `--project` / `--scene` 时，默认编辑 `<默认项目根目录>/Studio/` 下的工作副本（优先由 `%LOCALAPPDATA%/Incubator/projects_root.txt` 指定，未配置时回退至 `Documents/Incubator/Studio/`；模板更新与增量构建不覆盖）；如需修改内置模板源资产，应编辑仓库 `assets/templates/studio/` 并登记部署规则。
- **顶部工具栏**：提供新建、打开、保存、另存、导入，以及带具体操作名悬浮提示的 Undo/Redo 按钮和历史下拉列表（可高亮当前步、标识已保存修订并点击任意历史步骤直接跳转）。新建后开启未命名文档并清空文档历史。
- **未保存保护**：状态栏圆点表示文档存在未保存修改。此时新建、打开、清空或退出会弹出居中确认框，提供 `Save`、`Discard` 与 `Cancel`。文件对话框和确认框均可用 `Esc` 取消。
- **命令面板**：按 `Ctrl+K` 或点击状态栏入口，按标题或类别搜索当前可执行的命令。用方向键选中，`Enter` 执行，`Esc` 关闭。
- **操作反馈**：保存、导入、截图和热重载结果在视口右下角短暂显示。可关闭通知，点击警告或错误可定位到 Console。状态栏显示当前路径、最近反馈、选中数量、坐标空间和吸附状态。
- **关于与快捷键**：从 `Help → About Incubator` 查看版本和常用快捷键。
- **快捷键**：`Ctrl+Z`（撤销）、`Ctrl+Y` / `Ctrl+Shift+Z`（重做，上限 64 步，回到已保存修订号自动清除脏标记）、`Ctrl+S`（保存）、`Ctrl+D`（复制）、`Delete`（删除）、`End`（一键落地）、`H` / `Alt+H`（隐藏选中 / 显示全部隐藏）、`F2`（行内重命名）、`Shift+Space`（一键专注最大化/恢复视口）、`Ctrl+1..9` / `Alt+1..9`（保存/切换相机书签）、`F`（仅在存在有效选中包围盒时聚焦选中；无选中时不重置相机，需重置时使用工具条 `Reset view` 恢复 `(0,0,6)`）、`W`/`E`/`R`/`X`（Gizmo 模式与坐标系）。文本输入、弹窗与活跃拖拽期间自动屏蔽单键快捷键。
- **视口诊断**：视口 `Display` 菜单提供 `Grid`、`Selection bounds`、`Light gizmos`、`Wireframe`、`Shadow bounds` 与 `Stats overlay`（默认关闭，开启后在右上角以鼠标穿透浮窗实时显示 CPU/FPS、GPU 耗时、绘制统计、Pass 耗时与显存占用）开关，并在菜单内汇总 `CPU frame`、`GPU viewport`、绘制计数、`Pass timings` 与 `GPU memory` 明细。
- **截图导出**：`File → Export Screenshot...` 调用 `Renderer::captureLastSceneViewport()` 将最近完成的离屏图像（含后处理与选中轮廓、不含 ImGui UI）导出为 PNG。

---

## 轨道相机与聚焦

Editor 的视口相机控制由 [OrbitCamera](./common.md#轨道相机) 与 `UiInputAdapter` 共同驱动：
- 右键拖动与中键拖动仅从场景图像区域内首次按下开始，跨面板保持手势，松键同批次的末段位移先应用再结束；滚轮仅在鼠标悬停于场景图像时缩放。
- 按下 `F` 或点击工具条聚焦按钮时，合并所有可见选中实体的世界空间 `Math::Aabb`（无模型实体按世界位置点计入），调用 `OrbitCamera::focus()` 调整相机位置与近远裁剪面。
- **多机位相机书签**：视口工具条提供 `Cameras` 下拉菜单（及 `Ctrl+K` 中的 `Save Camera View...`），每个场景最多保存 9 个命名机位，支持 `Ctrl+1..9` 保存/覆盖、`Alt+1..9` 平滑飞行切换（约 `0.25s` Cubic Ease-Out，偏航走最短弧；任意鼠标拖拽、滚轮缩放或 `F` / `Reset view` 立即打断飞行并交还控制权），右侧支持一键更新与删除。书签按场景相对项目根路径索引持久化至 `<project>/.incubator/camera_bookmarks.json`（只读或写入失败降级为会话内有效并提示），不修改 Scene JSON、不置脏文档。

---

## 独立场景视口与渲染架构

1. **逻辑与视图完全解耦**：
   - `EditorController`、`EditorOperations`、`EditorSelection`、`ui/editor_log_buffer.h`、`viewport/selection_overlay.h`、`viewport/gizmo.h`、`viewport/viewport_debug_lines.h` 与 `viewport/viewport_screenshot.h` **不依赖 ImGui**，负责文档工作流、状态机、日志环形缓冲、选框投影、事务折叠、射线计算与 3D 辅助线组装，可直接由 `editor_cpu_test` 脱离窗口与 Vulkan 独立验证。
   - `EditorApp`（`editor_app.h`）负责组合 `AppSession` 与回调接线；`Workspace`（`ui/workspace.h`）管理停靠布局恢复与面板可见性；`AssetThumbnailCache`（`assets/asset_thumbnail_cache.h`）按帧同步生成缩略图并维护 LRU 缓存；`EditorView` 与 `EditorTheme` 作为薄 ImGui 视图层，负责面板绘制、暗灰工作室主题应用、输入采集及在 `sceneDrawList()` 上绘制选框与 Gizmo 叠加线段。
2. **渲染管线与状态划分**：
   - 场景图像尺寸跟随 `Scene` 面板剩余内容区，由 `App::viewportExtent` 换算像素尺寸，并通过 `Renderer::drawSceneTarget` 执行完整的离屏 HDR 与后处理管线（阶段流程见 [Render 模块文档](../runtime/render.md#离屏视口与多阶段管线)）。
   - 场景实体、相机、`clearColor`、`Lighting`、`DisplaySettings`（含 SSAO 参数）、`environmentPath`（自定义 HDRI 路径）以及渲染开关/阴影参数（`shadows`、`iblEnabled`、`fxaaEnabled`）随场景持久化；选中集、脏标记、Undo 栈、吸附设置、3D 调试辅助线（`Grid` / `Selection bounds` / `Light gizmos` / `Shadow bounds`）、`Wireframe` 与 `Stats overlay` 属于当前编辑会话状态。
3. **测试分层覆盖**：
   - `editor_cpu_test`：纯 CPU 操作、历史栈、控制器、Gizmo 与 PNG 编码验证。
   - `editor_test`：真实窗口/Vulkan/ImGui 输入批次集成与工作流验证。
   - `editor_showcase_test`：测试夹具展示场景与内置 Studio 模板端到端视觉回归。
   - `editor_scene_restart`：跨进程场景持久化与父子层级恢复验证。
