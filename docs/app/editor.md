# Editor 场景编辑工具

`app/editor/` 是独立消费 IncubatorRuntime 的正式工具，构建目标为 `Editor`，输出程序为 `Editor.exe`。EditorApp 组织会话，EditorScene 承接工作区、实体编辑、资产浏览、文件和轨道交互。

## 构建与启动

按 [开发工作流](../../WORKFLOW.md) 执行 Debug/all 构建后，从构建目录运行：

```powershell
Set-Location 'E:/Project/VScode/Incubator/build'
& './app/editor/Editor.exe'
```

工作目录必须是对应构建目录。目标依赖 `incubator_shaders`、`incubator_models`、`incubator_scenes` 和 `incubator_config`，
复用 `<build>/assets/` 中的 SPIR-V、Avocado glTF/bin/PNG、Utah Teapot OBJ 和自有地面 OBJ/MTL。
默认展示场景为 `assets/scenes/shadows.json`，`assets/scenes/mixed.json`、`assets/scenes/pbr-showcase.json` 与 `assets/scenes/lighting-showcase.json` 一并部署并可通过 `File → Open` 打开。
Visual Studio 的目标调试工作目录也设为 `${CMAKE_BINARY_DIR}`。
VS Code 选择 `Debug` 调试项启动 Editor，cwd 为 build；`Demo` 调试项启动最小 Demo。

Editor 还显式依赖 `runtime_ui_fonts`，部署 Noto Sans SC Regular 和原始 SIL Open Font License。
UI 使用 18 基础字号及统一控件间距，字体与样式随窗口 DPI 更新；窗口移动到不同缩放比例的显示器时，
在下一 UI 帧前同步重建字体，不逐帧缩放旧样式。字体覆盖英文和常用简体中文路径，完整范围见
`assets/fonts/SOURCE.md`。Docking 工作区在单操作系统窗口内提供对象、资产、场景和属性面板。
字体及样式缩放与启动配置的窗口宽高分别处理，具体换算见 [Render](../runtime/render.md)。

程序从 cwd 读取 `incubator.json`。仓库根目录中的同名文件是默认配置源文件，构建时增量复制到
`<build>/incubator.json`；需持续保留的默认配置修改应写入源文件后重新构建。

```json
{
  "window": {"title": "Incubator Engine", "width": 1920, "height": 1080},
  "startupScene": "assets/scenes/shadows.json"
}
```

配置文件不存在或字段省略时使用上述默认值；未知字段忽略。已有文件的读取失败、JSON 格式错误或字段无效会停止启动。
宽高要求正的 32 位整数；标题和启动场景要求非空 UTF-8 字符串，不能包含 NUL。窗口其他选项及 Validation 策略继续由代码决定。
配置路径和场景路径都按 cwd 解析，配置文件所在目录不改变场景路径的基准，加载期间不切换 cwd。
配置由 Editor 消费层通过现有 FileIO 和私有 RapidJSON 依赖读取，不提供 Runtime 配置管理器或自动回写。

默认启动场景 `assets/scenes/shadows.json` 包含 Avocado、Teapot 和中性灰色接收地面。
地面位于 y=-0.85，长宽各 10 个世界单位；Avocado 位于 `(-1.2,-0.8488543,0)`、缩放 24，
Teapot 位于 `(1.35,-0.259375,0)`、缩放 0.075，两者落在地面上。
相机位于 `(4,2.5,5.5)` 并观察 `(0,-0.2,0)`，垂直 FOV 45°、近/远裁面 0.1/100。
原 `mixed.json` 保留无地面的两个模型和 `(0,0,6)` 相机，兼容原文件编辑流程。
`pbr-showcase.json` 使用 `minorVersion: 1` 并填写实体名称（`Avocado Cut`、`Avocado Peel` 与 `Ground`），全部采用 `PBR` 着色、`FullChain` mip 与线性采样，配合 `(0.2,0.62,3.45)` 机位、侧光、`Reinhard` / `+0.15 EV` 曝光及深灰背景展示果皮、切面与接触阴影。
`lighting-showcase.json` 使用 `minorVersion: 3` 综合展示 `Avocado Hero`、`Teapot Metallic`、`Avocado Rough` 与 `Ground` 四个实体，组合方向主光、1 盏暖色 `point` 光源、1 盏冷色 `spot` 光源以及 `ACES Filmic`、`Skybox` 和 `Bloom` 显示管线效果。
启动时通过既有场景文件读取和重建接口恢复实体、Camera、Lighting、Display 和背景，不再固定创建两个 Avocado。
启动场景缺失、内容无效或模型准备失败时关闭会话并返回 1。
模型保留源节点层级、基色纹理和单位；面板创建对象时使用上述展示缩放。
两种模型准备时均显式选择 `TextureMipMode::FullChain` 和线性 min/mag/mip 过滤，寻址保持 Repeat。
Avocado 的基色 PNG 在 GPU 上生成完整 mip 链；Teapot 的共享 1×1 白图仍只有一层。
这是 Editor 的预览策略，未导入源 sampler；`prepareModel(renderer, path)` 的默认单层最近邻行为保持。
左侧面板用于实体和场景操作，没有自动运动。

## 操作

| 控件 | 行为 |
|---|---|
| 实体树列表、大纲搜索与内联可见性 | 在 `Objects` 中按同级创建顺序以树形缩进展示名称与 `EntityId`（空名显示“Unnamed”，重名以 `(#id)` 区分）；顶部提供按名称或 `#id` 过滤的大纲搜索框（子节点命中时自动保留祖先链路并展开）；有子级时显示折叠/展开按钮，左侧 `##vis` 复选框按实体 ID 独立切换显示/隐藏而不抢占当前选中项，点击列表项选中；隐藏父级不隐藏子级 |
| Objects 多选 | 单击替换选择，`Ctrl+点击` 切换该项的选中状态，`Shift+点击` 在当前可见的大纲行中从锚点连续选到点击项。顶部显示选中数量，`Properties → Object` 显示主选中及选择摘要，提供选择与批量操作按钮 |
| 视口点选与框选 | 左键点击模型表面进行精确拾取，从图像空白处拖过阈值进入矩形框选。按下时的 `Shift` 追加、`Ctrl` 反选，无修饰键时替换选择。框选松开后应用，点击空白清空或保留选择取决于是否按修饰键 |
| 挂接 / 解除挂接 | 通过 `Objects → More...` 的 `Parent selected to... (keep local)` 与 `Unparent selected (keep local)` 挂接或解除挂接（保留局部变换），自动过滤自身与后代以防止循环；成功变更各记 1 步 Undo/Redo，无变化或非法操作不入栈 |
| 顶部快捷主工具栏 | 位于主菜单栏下方，提供 `Open...`、`Save`（固定 ID `###toolbar-save`）、`Save As...`、`Undo` 和 `Redo` |
| Scene 视口工具条 | 在图像上方提供 `Translate (W)`、`Rotate (E)`、`Scale (R)`、`World / Local (X)`、吸附、聚焦、重置相机和 `Display` 菜单。视口缩窄时，聚焦与重置、步长、吸附和坐标系依次折入菜单。空间进一步缩小时，Gizmo 模式也可从菜单切换 |
| 选中轮廓描边、包围盒与 Gizmo 叠加显示 | 对所有选中的可见模型渲染 `R8_UNORM` 轮廓掩码、屏幕空间描边及世界 AABB 黄色辅助线。单选时，Transform Gizmo 锚定实体世界位置，支持无模型的可见实体。X/Y/Z 轴为红/绿/蓝色，Rotate 外环为浅灰色，悬停或拖拽时高亮加粗 |
| 视口拖拽旋转与完整 Gizmo（含子实体） | 根实体与可逆父级下的子实体均支持 `Translate`、`Rotate`（X/Y/Z 单轴环、屏幕空间 `View` 外环、以及球内直接左键拖拽的自由 `Trackball` 轨球）与 `Scale`；`Translate` / `Rotate` 支持 `World` / `Local` 坐标系切换（`X` 键），`Scale` 始终沿实体局部轴；父级世界矩阵奇异时隐藏 Gizmo 并停用手势；单次拖拽折叠为 1 步 Undo，失焦自动回滚 |
| 多选 Gizmo | 以有效顶层选中实体的世界位置质心为锚点。`World` 使用世界轴，`Local` 使用主选中的世界旋转轴。选中的后代随父级变换，整次拖拽记为 1 步 Undo |
| Snap / Steps... | 在 Scene 视口上沿开关吸附，使用 `Steps...` 选择平移、旋转和缩放的预设步长或输入自定义值。拖拽时按住 `Ctrl` 临时反转开关 |
| Name | 编辑选中实体名称，允许重名和空名；连续输入在确认/失焦后折叠为单步历史；名称不影响实体身份或模型缓存 |
| Objects：New model / Create object | 选择 Avocado 或 Teapot，在画面中央按该模型的创建预设添加共享实体，并选中 |
| Assets：面包屑导航 / Up / Refresh | 点击面包屑直接跳转，使用 `Up` 返回上级，使用 `Refresh` 重新列出当前目录并清除缩略图缓存。面板变窄时可从面包屑回到上级，列表/网格切换和放不下的 `Refresh` 可在 `More...` 找到 |
| Assets：List / Grid | 在列表和 64×64 缩略图网格间切换。支持预览 PNG/JPEG 和 OBJ/glTF/GLB，类型标签在两种视图中均可查看 |
| Assets：Import... | 从 Windows 文件选择框选取外部 OBJ、glTF 或 GLB，复制主文件与所需依赖并定位到导入项 |
| Assets：Add | 对 OBJ/glTF/GLB 候选文件按需准备，成功后加入场景并选中 |
| Assets：Reload | 从磁盘重新读取指定模型及所需贴图，同步更新已缓存变体、场景实体和 Undo/Redo 快照，并使关联缩略图失效 |
| Assets → More... → Clear unused models | 移出没有外部模型持有的缓存项并清空缩略图缓存；历史引用与在途 GPU 资源按各自的持有期回收 |
| File：Save / Save As / Open / Recent Scenes | Save（`Ctrl+S`）写当前文件（无关联时转 Save As）。Recent Scenes 将最近 8 个打开或保存的场景路径写入 `incubator-editor-recent.txt`。Open 和 Save As 可浏览 `assets/scenes` 及当前关联目录中的 `.json` 文件，也支持手动输入路径。保存成功时清除脏标记，打开成功时同时重置历史栈 |
| File：Export Screenshot... | 弹出系统保存对话框并调用 `Renderer::captureLastSceneViewport` 将最近完成的离屏场景图像（含 HDR/阴影/后处理，不含 ImGui 界面）保存为 PNG |
| 未保存修改确认 | 文档处于脏状态（状态栏显示 `*`）时触发 `Open`、`Clear scene`、`Exit` 或窗口关闭按钮将弹出确认弹窗，支持 `Save`（无关联时衔接 `Save As` 成功再继续，取消则中止原操作）、`Discard` 与 `Cancel` |
| Edit：Undo / Redo / Duplicate / Delete | 撤销/重做最近编辑动作（上限 64 步，回退至已保存修订号自动清除脏标记）；支持窗口级 `Ctrl+Z` / `Ctrl+Y` / `Ctrl+Shift+Z`、`Ctrl+S` 保存、`Ctrl+D` 复制、`Delete` 删除及 `W/E/R/X` Gizmo 切换（文本输入、弹窗及活动事务期间自动屏蔽） |
| Visible | 显示/隐藏当前实体，保留其变换 |
| Shading | 为带模型的选中实体切换模型准备着色模式（`Unlit` / `Lambert` / `PBR`，控件 `##entity-shading`）；先结算 Gizmo 与面板事务，通过 `ModelManager` 解析并复用缓存，纳入单步 Undo/Redo（资产自带 `unlit` 材质仍按 Unlit 渲染）；准备失败保留原模型与历史 |
| Position / Rotation / Scale | 双列对齐布局（含 X/Y/Z 轴色标），独立编辑实体的真实 TRS 与右侧 `R##reset-pos/rot/scale` 分项重置按钮；三项均采用连续 `DragFloat3`（Rotation 维护欧拉角草稿再转四元数，避免反解跳变）；连续拖动合并为单步 Undo |
| View → Console 面板 | 可停靠内嵌日志面板（默认与底栏的 Assets 共用标签组），通过 `Log::Registry::addSink` 实时捕获全部模块日志（512 条环形缓冲），支持按最低级别与关键字过滤、自动滚底及清空，会话关闭时自动卸载 sink |
| Duplicate | 复制选中集合并选中全部副本，保持变换、可见性和共享模型。父级也被复制时，子级副本挂接到父级副本。名称追加“ 副本”，空名使用“未命名 副本” |
| Delete selected | 从叶节点向上删除选中实体。存在未删除子级的实体会保留，状态栏报告删除和保留情况。一次撤销恢复原 `EntityId` 和父子关系 |
| Show selected / Hide selected | 统一显示或隐藏所有选中实体，实际改变可见性时记为 1 步 Undo |
| Objects → More → Clear scene | 清空实体及选中状态，保留 Camera、背景和 UI（进入历史栈，撤销可完整恢复） |
| 场景右键拖动 / 中键拖动 / 滚轮 | 轨道旋转 / 平移 / 缩放；UI 上开始的手势不操作相机，场景手势跨面板保持归属 |
| F / Focus (F) | 聚焦选中模型的世界包围体。多选时合并可见选中实体的边界，无模型实体按世界位置计入。聚焦保留相机朝向、FOV 和实体变换 |
| Reset view | 恢复位置 `(0,0,6)`、默认朝向和投影的相机，不重建实体或改变选择 |
| Properties → Scene → FXAA | 控制独立视口 LDR FXAA 预览开关（控件 `##fxaa`，默认关闭）；仅本会话有效，切换在下一个有效视口帧生效，不产生脏状态或 Undo 记录 |
| Properties → Scene → IBL | PBR 环境光照预览开关（`##ibl`），默认关闭，使用当前场景选择的环境，属于会话状态 |
| Properties → Object → Material | 跟随选中实体并按源模型材质槽选择；只读展示当前槽位源材质的 `Alpha`（`Opaque` / `Mask (cutoff)` / `Blend (baseAlpha)`）、`Double-sided` 与 `Emissive` 状态，支持编辑 PBR 材质的基色染色、粗糙度与金属度（各自独立支持 `Texture x Factor` 与 `Fixed value` 模式）及单槽/全部重置；连续拖动折叠为 1 步 Undo，源 Unlit 保持导入行为，更换模型自动清理覆盖，随场景 JSON 1.2 保存并在打开时重建 GPU 引用（覆盖完整继承源材质透明度、双面和自发光属性） |
| Scene 视口 → Display：性能统计 | 显示 `CPU frame`（主循环 `FrameTime::delta`，毫秒）、`GPU viewport`（最近完成视口帧 GPU 总耗时，毫秒）、`Scene draws`（主场景绘制项数）与 `Shadow draws`（阴影绘制项数，关闭时为 0）；首帧等待完成样本显示 `--`，队列不支持时间戳时 GPU 耗时显示 `Unavailable` |
| Background | 修改背景颜色（调色盘或面板改动合并为单步 Undo） |
| Shadows / CSM / Depth & Normal bias | 开关阴影预览与 3 级 CSM，切换分辨率（`1024`/`2048`）、场景包围盒自适应与深度/法线偏移；仅本会话有效，不写入场景文件，不置脏也不进入 Undo 栈 |
| Local Lights | 增删、开关与编辑最多 16 盏局部光源（`Point` / `Spot`）；滑块改动折叠为单步 Undo，增删与开关立即入栈，随 `1.3` 场景保存 |
| Exit | 请求会话退出，也可直接关闭窗口（均受未保存修改拦截保护） |

启动时仅准备场景实际引用的模型；创建实体时按需准备所选模型，默认名称取模型文件名去掉扩展名。
相同规范化来源与完整准备选项在当前会话内复用；不同选项分别准备。
创建及场景重建共用 Runtime ModelManager；Editor 不再维护单独的模型缓存实现。
资产列表通过 ResourceManager 获取单层目录，显示根内虚拟路径；不创建递归索引，不进入目录链接。
PNG/JPEG、bin/mtl 和未知文件分别显示类型，扩展名只代表候选类别，不证明内容可加载。
缩略图每帧最多尝试生成一个，仅处理当前目录中滚动区域可见的条目。贴图按原比例缩至最长边不超过 128 像素，静态模型按包围盒自动取景并用固定方向光渲染。
编辑会话最多保留 64 张缩略图，超出容量时淘汰最久未访问的条目。失败项显示 `!`，刷新、清理缓存或重载对应资产后可重试。
视图模式和缩略图缓存属于当前编辑会话。模型重载成功后，预览缓存按模型及其关联贴图的虚拟路径失效。
新模型路径不需要加入内置模型表；Assets 的 Add 使用单位 Transform，保持模型原有单位，必要时通过属性缩放或聚焦观察。
准备选项沿用 FullChain、线性 min/mag/mip 和 Lambert，并随虚拟来源一起保存，不写物理资产根或 GPU 引用。
加载失败时 Assets 和状态栏显示本次调用的模型路径及具体依赖或解析原因，保留原场景、选择和文件关联；修复文件后再次 Add 即可。
资源层已记录的加载失败不会由 Editor 重复记错；浏览访问失败单独显示，成功的空目录不显示错误。
Listed 只统计当前目录发现项，Cached 只统计 PreparedModel 缓存项，二者均不代表 CPU 加载数或 GPU 存活数。
删除、清空或打开其他场景后，模型仍可由缓存复用；Clear unused models 在编辑阶段、帧提取前显式移出未使用条目。
清理结果表示移出的缓存项数；此前已提交的主场景及阴影帧继续持有 GPU 对象，相关 Fence 完成并释放帧槽持有后才实际回收，不逐次等待整个设备空闲。
准备后 CPU 模型和贴图持有已释放，Loader/FileIO 继续存活，因此后续操作仍走原有资源服务。
场景及阴影 Shader 同样通过 ResourceManager::hold 取得只可移动的 CPU 持有，准备结束后自动释放，不直接配对 Registry 引用。
调整姿态和可见性复用现有 GPU 引用。

使用 **Assets → Import...** 选择外部 `.gltf`、`.glb` 或 `.obj`。导入将文件及受支持的依赖复制到当前浏览目录下的独立子目录，
从资产根发起时使用 `models/`。同名目录自动添加数字后缀。导入完成后列表跳转并高亮新模型，点击 **Add** 即可加入场景。
取消文件选择会回到原列表。点击 **Refresh** 可重新读取当前目录的文件列表。
GLB 按单文件复制，模型及贴图从该文件内读取。

导入资产写入当前会话的 `<cwd>/assets/`，本工作区为 **`build/assets/`**。保存的场景通过虚拟路径引用这些文件，
**清理 `build/` 会一并删除导入资产**。需要长期保留时，应保留导入目录及其层级。

修改磁盘上的模型或贴图后，点击对应模型行的 **Reload**。成功后当前实体和编辑历史引用新资产，
普通变换仍可撤销和重做，文档脏状态沿用原修订号。连续编辑事务会阻止重载。
若资源仍被 CPU 持有、文件读取失败或现有材质覆盖与新模型不兼容，Editor 会显示原因并保留当前模型与历史。

保存包含所有实体（包括隐藏和无模型实体）、模型来源与准备配置、Camera、Lighting（方向主光与最多 16 盏 `localLights`）、
Display（`toneMapping`、`exposureEv`、`skyboxEnabled`、`bloomEnabled`、`bloomThreshold`、`bloomIntensity`、HDRI 路径和 SSAO 设置）和背景。
场景按实际使用的特性选择 `1.1` 至 `1.4` 格式写出。自定义 HDRI 路径非空、任一 SSAO 设置偏离默认值，或任一局部光的 `castShadow` 为 `true` 时，写出 `1.4`。
确认打开时会先结算连续编辑并重新检查未保存修改。若此时需要确认，`Save` 成功或 `Discard` 后继续打开已选目标。保存失败时保留当前场景、编辑历史和待打开目标，可以在当前确认流程中重试。`Save As` 失败后也可修改保存路径并重试。`Cancel` 结束确认并保留当前编辑。选择目标前的 `Discard` 仅适用于当时的文档修订，之后再编辑会重新提示。

加载成功后替换场景、清除选择并同步相机控制器。保存先写入并刷新、关闭同目录临时文件，再替换目标。写入、刷新或替换失败时保留原场景文件并显示错误。

保存成功后当前文件关联更新为目标文件；待操作路径单独保存，编辑它不改变当前文件，取消或失败也不改变关联。
多个场景使用不同文件路径分别保存，一次只打开一个 Scene。相对保存路径按 cwd 解析；
运行目录中的场景文件是部署副本，保存它不会回写仓库资产。
需要长期维护的项目场景可显式保存到仓库 `assets/scenes/` 的绝对路径，并补充对应部署规则；临时内容可保存在构建目录。

两种正式模型显式使用 Lambert 漫反射预览，继续采用 FullChain 和线性 min/mag/mip；
源 Unlit 材质始终不受光。默认阴影场景的传播方向为 `(-0.6,-1,-0.4)`、
线性颜色 `(1,0.95,0.9)`、强度 1、环境系数 0.15；GPU 帧参数会归一化方向。
`Properties → Scene` 按组提供阴影、灯光和显示设置。

- 阴影预览包括 `Shadows`、`Depth bias`、`3-cascade CSM`（`##shadow-csm`）、`Cascade Blend`、`Shadow size`（`##shadow-res`，`1024` / `2048`）、`Fit scene bounds`（`##shadow-fit`）与 `Normal bias`（`##shadow-normal-bias`）。开启多级联后可将 `Cascade Blend` 从默认值 `0.0` 调到最高 `0.5`，扩大级联交界的过渡带。以上控件均为会话预览设置，无场景保存、脏标记或 Undo 记录。
- 方向主光与局部光源：提供方向光 Yaw/Pitch、Color (linear)、Intensity、Ambient，以及 `Local Lights (N / 16)` 面板（`Add Point`、`Add Spot`、单灯启用与移除、位置/颜色/强度/范围和聚光方向/内外锥角）；连续滑块通过 `Lighting` 面板事务折叠为单步 Undo，增删与启用切换立即入栈。
- Display：提供 Tone mapping（`##display-tone-mapping`：`Off` / `Reinhard` / `ACES Filmic`）、Exposure (EV)（`##display-exposure-ev`：`[-8, +8]` EV）、Skybox（`##display-skybox`）与 Bloom（`##display-bloom`、`##display-bloom-threshold`、`##display-bloom-intensity`）；模式和开关切换立即记 1 步撤销历史，Exposure (EV) 在 `Off` / `Reinhard` / `ACES Filmic` 三种模式下均可调节（均先应用曝光再执行曲线与 sRGB 编码），连续拖动实时更新画面并在结束时折叠为单步历史。
角度产生非零方向，颜色控件显示 `[0,1]` 线性 RGB，强度范围为 `[0,4]`，环境系数为 `[0,1]`。
强度 0 只关闭直接光，环境系数也为 0 时普通 Lambert 材质为黑色；清屏与 UI 不受灯光影响。
清空实体保留当前灯光；打开场景文件读取其中的灯光。相机操作和聚焦不会改变灯光。
这些参数直接读写当前 Scene，修改进入本帧提取，不重新准备模型、纹理、mip 或材质。
轨道操作、聚焦和窗口重建复用现有 GPU 资源；打开文件按需准备尚未缓存的模型，没有实时采样模式切换。
本会话的模型准备结果由 ModelManager 缓存，直至显式清理或会话关闭，不是全局资产缓存。

## 实现与持有期

`main.cpp` 创建 FileIO、读取启动配置，将同一 FileIO 交给 `EditorApp`，并以启动场景路径创建主循环回调；
`EditorApp::run()` 无参入口使用默认场景路径。`editor_controller.cpp` 统一承载文档工作流与未保存拦截、场景文件枚举、资产浏览、面板跨通道连续事务、视口 Gizmo/相机交互、快捷键判定与纯 C++ 视口叠加图元组装；`editor_scene.cpp` 与 `editor_theme.cpp` 仅负责暗灰工作室主题、ImGui 控件绘制、输入快照采集及向 `EditorController` 转发；`editor_operations.cpp` 实现编辑、脏状态跟踪、历史快照与保存加载；`gizmo.cpp` 实现视口三轴 Gizmo 投影、命中与射线求解；`viewport_debug_lines.cpp` 按开关组装地面网格、选中包围盒与局部光源 3D 线框提交到 `FrameInput::debugLines`；`viewport_screenshot.cpp` 封装基于 `Renderer::captureLastSceneViewport` 的视口 RGBA8 PNG 编码与导出流程。
`EditorController` 与 `EditorOperations`（组合 `EditorSelection`，连同 `gizmo.h` 与 `app/common/viewport_input.h` 头文件均不依赖 ImGui）维护会话模型复用表、有序去重的选中集合与主选中 `EntityId`、当前文件关联、基于操作/事务修订号的脏状态判定以及有界（64 步）轻量值快照栈（撤销和重做还原选中集合与主选中，并通过 `Scene::restoreEntities` 还原既有 `EntityId` 与共享 `PreparedModel`，不触发重新读盘或 GPU 上传），不持有 Scene 或实体指针；`EditorScene` 仅作为薄 ImGui 视图与布局提交层，不复制第二份 Scene 或实体状态。实体唯一 Transform、可见性、Camera 及光照由 Scene 保存。角度、TRS 与灯光编辑值在本轮 UI 中临时取得，连续编辑在 `beginTransaction` / `commitTransaction` 内折叠为单步历史；未提交的面板事务在打开/清空/退出/关闭前会先结算进脏状态，以免绕过未保存拦截；拖拽/窗口失焦调用 `cancelTransaction` 回滚起点。
创建/删除/清空时不跨结构变更保存实体指针；从文件加载成功后清除旧选择并清空历史栈。操作规则、历史淘汰、纯 CPU 裁剪/投影与 Gizmo 求解由单元测试覆盖，面板事务、快捷键、`W`/`E`/`R` 模式切换、叠加绘制与视口交互由真实 ImGui 输入批次集成测试覆盖，独立进程保存与恢复（含 Gizmo 编辑与撤销重做后持久化）由 `editor_scene_restart` 验证，互不替代。

EditorApp 向回调消费者提供基于单调 Clock 的 FrameTime；生产 Editor 不显示循环间隔，也没有固定步长调度或自动实体动画。
事件→更新→本次 UI 批次相机操作→UI→SceneFrame 提取→Renderer 提交由 EditorApp 组织，UI 修改参与当次提取。
提取默认启用实体级视锥裁剪：完全离屏的实体保留在 Scene 和实体列表中，但不展开绘制项；
移回当前相机视锥后重新显示，实体变换、Camera 和场景切换在下一次提取生效。
裁剪使用模型准备时保存的整体边界，不改变模型原有展示缩放、材质或共享 GPU 资源。
全部实体离屏时仍清屏和显示 UI；需要对照完整绘制列表的调用方可直接使用
`Scene::extractSceneFrame(scene, extent, false)`，示例主循环沿用默认开启路径。
最小化时仍处理事件/更新，跳过 UI、投影、提取及提交；恢复使用新的实际 extent。
应用不手工缓存 FrameInput 或第二份实体 model 矩阵，帧数据持有及借用规则见 [Scene](../runtime/scene.md)。

回调共享的 EditorScene 在 run 收尾时释放，随后 EditorApp 清理 Scene、独占 Loader 路由和源绑定，再销毁 Renderer、Window、AssetSource 和 FileIO。
删除实体、清空或切换 Scene 后，ModelManager 继续保留缓存；显式 collectUnused 才移除没有外部使用者的模型，
在途资源待 Fence 完成后回收。Assets 面板调用显式清理；会话结束释放缓存，独立 Renderer 先关闭时模型晚析构也安全。
启动阶段 Shader、模型依赖或回调失败时 EditorApp 先清理并返回失败；编辑中的加入或打开失败由 EditorScene 显示并保留原场景，允许重试。
模型 CPU 加载失败已由 ResourceManager 记录，面板展示其具体原因，main 不重复记录 Model::LoadError，其余异常由原处理边界记录。

Debug 示例沿用 Optional Validation，Release 为 Disabled；需要强制验证的 GPU 测试使用 Required。
支持的模型、纹理、材质和同步边界分别见 [Model](../runtime/model.md)、[Resource](../runtime/resource/resource.md)
和 [Render](../runtime/render.md)。

## 构建与代码边界

按 WORKFLOW.md 执行 Debug/all，或单独构建 Editor。Editor 编译 main.cpp，链接 `IncubatorEditorSupport` 并依赖 incubator_assets。
Editor 的应用实现、面板、编辑操作和选中框由 `IncubatorEditorSupport` 编译，供 Editor 及其测试共用。
`EditorApp` 组合 `IncubatorAppCommon` 的 AppSession，由公共会话持有并驱动当前 Scene。

Editor 纯 CPU 操作、选中框投影、Gizmo 解算、辅助线生成与 PNG 写入测试位于 `test/app/editor/editor_*_cpu_test.cpp`（目标 `editor_cpu_test`，不依赖 Vulkan 或磁盘夹具）；GPU/窗口集成测试位于 `test/app/editor/editor_{workspace_docs,interaction,render_wiring}_test.cpp`（目标 `editor_test`），内置展示场景端到端对照与截图导出位于 `test/app/editor/editor_showcase_test.cpp`（目标 `editor_showcase_test`），两者启动 cwd 均为构建目录，需要修改输入的夹具在独立工作副本中按需复制模型并恢复 cwd。共用纯 CPU 轨道相机与启动配置测试归入 `test/app/common/` 的 `app_common_cpu_test`。TestMate 和 CTest 的执行约定见 [开发工作流](../../WORKFLOW.md#6-运行测试)。
展示冒烟、场景命令与输入接入分别验证，精确光照、采样和裁剪由 Runtime 专项覆盖。
合成输入按 ImGui 已消费的批次安排；焦点丢失会清空鼠标位置，恢复后先提供有效坐标，再按下并移动，
不能按固定 update 轮数假定位移已经被消费。
原程序几何和精确纹理辅助代码位于 test/support/render_demo，供渲染测试使用。

Editor 关闭前保持 Loader 和 FileIO 存活，允许初次准备后继续加载模型。
正常退出和异常退出均先释放回调/场景及 CPU 持有，再清理路由和源绑定，最后销毁 Renderer、Window、AssetSource 和 FileIO。外部 CPU 持有必须在会话结束前释放。

## 轨道相机与聚焦

`orbit_camera.h` 仅属于示例层，Runtime Camera 继续是渲染位姿和投影真源。
旋转以世界 +Y 为上方，俯仰限制在两极以内；缩放保持正距离。鼠标增量不乘帧时间。
视口平移使用图像逻辑高度和逻辑位移；聚焦使用场景目标像素尺寸的宽高比，不重复应用 DPI 比例。

手势仅由场景区域的首次按下开始，起始批次不应用按下前位移。已归属手势的末段位移即使与释放同批到达，也先应用再结束手势。
同批另一个手势的新按下可随后启动，但不重复使用该批位移。释放、失焦、无有效 extent、
相机重置和场景切换结束手势；恢复后的旧输入由 UiInputAdapter 的中性帧规则过滤。
没有操作时不写回 Camera；替换相机或场景时同步轨道状态，普通选择不自动聚焦。

聚焦用实体世界矩阵变换 PreparedModel 整体边界。多选时先合并可见选中实体的边界，无模型实体以世界位置点计入。以当前朝向下八角点的横纵视野需求计算距离，留 10% 平面边距，并按深度需要扩展近远面。点边界使用 0.01 的最小观察尺度。聚焦仅在存在有效边界时改变相机与轨道状态。

## 独立场景视口

生产 Editor 的 Scene 窗口显示独立场景图像。每轮先建立视口布局，再处理输入和编辑，最后使用当前
Camera 与实体状态提取场景并合成 UI。视口关闭、折叠或没有正区域时只提交其他 UI，不生成无效投影。
布局回调通过 `EditorApp::sceneViewport` 先绘制视口工具条，再用剩余内容区显示图像。点选、框选与 Gizmo 投影使用同一图像区域。未提供布局回调的消费者继续直接绘制。

目标尺寸为内容逻辑尺寸乘以各轴 framebuffer/窗口比例，统一向下取整，正尺寸至少为一个像素；
场景分配、Camera 投影与裁剪使用相同结果。Windows content scale 不再额外参与此换算。
视口输入按当帧图像区域判断归属，工作区布局独立于场景内容。

`Properties → Scene` 中的 `FXAA`（`##fxaa`）经 `EditorApp::fxaaEnabled()`（由 `AppSession` 持有）控制独立视口的固定质量 LDR FXAA，默认关闭。颜色处理顺序为线性 HDR 主场景（含可选天空盒与 3D 调试辅助线）→ 可选 HDR Bloom → 显示 Pass（曝光、`Off` / `Reinhard` / `ACES Filmic` 色调映射与 sRGB 编码）→ 可选 FXAA → ImGui（界面、文字、选中框与 Gizmo）；开关在 UI 阶段切换，本帧布局、图像注册与提交继续共用 `SceneOutput` 内已记录的状态，改动从下一有效视口帧生效。首次在有效视口帧启用时，按需经 `ShaderResource` 路由加载并准备 `shaders/fxaa.frag.spv`（关闭状态及 Demo 不加载），随即释放 CPU 持有；切换不改变场景文件、脏状态或历史栈。

`Properties → Scene → IBL`（`##ibl`）控制本会话的 PBR 环境光照预览。启用 IBL 或场景 `Skybox` 时，应用按需加载所选环境。`Environment (HDRI)` 首次展开时递归枚举资产根中的 `.hdr`，按虚拟路径排序。选择 `Refresh HDRI` 可重新枚举。Assets 的浏览目录和开关状态与该列表独立，无可用文件时下拉框显示提示。`Restore studio` 清空场景路径并选择内置棚拍环境。自定义环境读取或预计算失败时使用棚拍环境，持续选中同一路径时只尝试一次。补齐或修复 HDRI 后，重新打开引用该路径的场景即可再次尝试加载。

在 `Properties → Scene` 中启用 `SSAO` 后，可调节 `SSAO radius`、`SSAO bias` 和 `SSAO intensity`。环境路径与 SSAO 设置随场景保存，可撤销和重做。连续拖动同一组参数会合并成一步撤销。

聚光灯的 `Cast shadow` 随场景保存，按灯光列表顺序最多四盏有效聚光灯投射阴影。`Spot shadow size` 提供 `256`、`512`、`1024`、`2048` 四档分辨率，作为会话预览参数。

视口 `Display` 菜单展示由 `AppSession::lastFrameTime()` 与 `Renderer::lastViewportStats()` 提供的四项会话诊断指标：`CPU frame` 取主循环最近一帧 `FrameTime::delta`（毫秒）；`GPU viewport`、`Scene draws` 与 `Shadow draws` 来自同一份最近已完成的离屏视口帧槽样本（从可选阴影深度 Pass 前到显示 Pass 或 FXAA 结束，止于 ImGui 合成之前）。首帧样本未完成前显示 `--`；图形队列不支持时间戳时 `GPU viewport` 显示 `Unavailable`，`CPU frame` 与绘制项数仍正常更新。

视口 `Display` 菜单还提供 `Grid`（地面参考网格）、`Selection bounds`（选中实体的世界空间包围盒）和 `Light gizmos`（局部光源线框）。三项默认开启。对应线段由 `viewport_debug_lines.cpp` 生成后经 `FrameInput::debugLines` 传入独立视口渲染（带深度测试，在线性 HDR 主场景 Pass 末尾、Bloom/显示/FXAA 之前绘制，因此会随场景经过曝光、色调映射及可选 Bloom），切换不置脏也不写入场景文件。

在视口 `Display` 菜单或主菜单 `View` 中使用 `Wireframe` 切换主场景三角形线框预览。设备缺少 Vulkan `fillModeNonSolid` 时，菜单项禁用并继续显示实体填充。同一菜单中的 `Shadow bounds` 显示方向光的阴影观察体、不同颜色的级联范围，以及最多四盏有效聚光灯的阴影视锥。两个开关默认关闭，均为会话预览设置，无场景保存、脏标记或 Undo 记录。

## 停靠工作区与文件关联

默认窗口为 1920×1080。左侧为 `Objects`，中央上方为 `Scene`，右侧为 `Properties`，中央下方为共用标签组的 `Assets` 与 `Console`。新版默认布局在原尺寸基础上把两侧栏加宽约 40%，把底栏加高约 40%。极小窗口会限制扩张，为中央视口保留可用空间。可用面板的关闭按钮或 `View` 菜单收起和恢复面板。`View → Restore default layout` 重新打开五个面板，分隔条可继续拖拽调整。

面板或标签组拖出停靠区时，会按内容和当前 DPI 调整为紧凑的浮动窗口。浮动后可手动调整大小，也可拖回工作区停靠。

`Properties` 包含 `Object` 和 `Scene` 两页。切换选中对象或点击视口会保留当前页。切页、关闭检查器或选中变化时，会提交该面板尚未结束的连续编辑，方便一次撤销。单选时 `Object` 显示模型来源，点击 `Locate in Assets` 会打开并聚焦 Assets，切入源文件目录并滚动高亮一次。无模型或源文件缺失时按钮禁用。

顶部及状态栏在文档有未保存修改时显示 `*`。状态栏显示当前文件与操作结果，悬停可查看完整路径与消息。
布局使用 ImGui 自带的 `incubator-editor-layout.ini`，相对运行 cwd；该本地文件不属于场景 JSON 或 incubator.json。生产启动恢复上次布局，测试在隔离目录保存自己的布局。已有布局不会被新版默认布局覆盖；需要应用新布局时使用 View → Restore default layout。

当前文件和待操作路径分别保存。Save 使用当前文件；没有关联时进入 Save As 确认流程。Open／Save As 成功才更新关联；取消、失败和单独编辑目标路径均不改变当前文件。清空仍然编辑当前文件对应的内容。Open／Save As 使用独立路径窗口，失败反馈留在窗口中；恢复文件内容时通过 Open 重新打开当前文件。默认启动目标是构建目录的部署副本，保存不会回写源资产；清理 build 会删除副本，重新部署资产也可能覆盖副本。相关说明可在 File → About saved files 和路径窗口查看。

### 视口相机与 Gizmo 输入

右键旋转和中键平移只从场景图像内的按下开始；进入区域时已经按住的按钮不会启动手势。
已开始的拖动跨面板继续，释放批次的末段位移仍会应用一次。滚轮仅在悬停图像时缩放，
即使处于跨区域拖动中也不把面板滚轮交给相机。`F` 聚焦与 `W` / `E` / `R` 模式切换受文本输入、弹窗与拖拽互斥约束（窗口级 `Ctrl+Z` / `Ctrl+Y` / `Ctrl+Shift+Z` 可在无视口焦点或视口关闭时生效）。
点击图像可以获得视口焦点，停靠标题、菜单和属性面板不属于图像区域。

视口左键优先执行 Gizmo 屏幕命中检测（8 逻辑像素容差，近距或 X/Y/Z 序优先）。命中后锁定操作模式和轴，可以移出视口继续拖拽。拖拽期间只处理 Gizmo 手势，松开提交 1 步 Undo。失焦、最小化或切换选中会回滚至拖拽起点。

多选变换排除隐藏实体、父级世界矩阵不可逆的实体，以及已有选中祖先的实体。Gizmo 锚定剩余实体位置的算术质心。平移为每个有效实体叠加同一世界位移，旋转更新实体姿态及其绕质心的位置。缩放沿选定的组轴伸缩相对位置，并按伸缩后的局部基向量长度更新各实体的局部缩放，保留实体原有旋转与镜像方向。组缩放因子保持为正。

吸附默认关闭。开启后按拖拽起点量化选定轴上的位移、单轴环和 `View` 环的转角，以及相对单位比例的缩放增量。`Trackball` 保持连续旋转。默认步长分别为 `0.5` 场景单位、`15°` 和 `0.1`（10%），下限分别为 `0.01`、`1°` 和 `0.01`。非有限步长恢复对应默认值。吸附设置属于当前编辑会话，与场景文件和编辑历史独立。

左键点选命中射线最近的可见模型表面，穿过模型空洞时可命中后方模型。从图像空白处按下并拖过阈值时显示浅蓝选框，选框裁剪到图像区域。松开时选中投影 AABB 与矩形相交的可见实体，无模型实体按世界位置点判断。只有相机近远裁剪面之间的几何参与投影。按下时的修饰键决定替换、追加或反选，同时按下时 `Ctrl` 优先。点击空白且无修饰键时清空选择。窗口失焦、最小化、视口隐藏或开始相机手势时取消框选并保留原选择。

Scene 图像会在同一裁剪域内为每个选中的可见模型绘制世界 AABB 黄色辅助边，再叠加按视图深度保持屏幕尺度的 Gizmo。单选 Gizmo 锚定实体世界位置，多选 Gizmo 锚定有效顶层实体质心。X/Y/Z 轴为红/绿/蓝，悬停或拖拽轴高亮加粗。叠加层使用当帧相机与实体变换，直接在视口图像上绘制。场景、阴影和深度渲染沿用原有路径。

输入位置转为相对图像原点的逻辑坐标，平移使用图像逻辑高度；聚焦使用当前场景目标像素尺寸。
失焦、最小化、关闭或折叠视口、成功替换场景会取消手势与未提交的 Gizmo 拖拽并等待队列排空、鼠标按钮及 `F` / `W` / `E` / `R` / `Z` / `Y` 释放后的中性批次，
恢复时不重放旧位移或旧快捷键。失败加载不改变当前手势状态。原始输入仍只参与取消和中性恢复，操作仅消费 ImGui 批次。


## 阴影预览与按需资源加载

生产回调默认开启阴影，设置由 EditorApp 持有，通过 `shadowSettings()` 编辑，并在 UI 返回后与当前 Scene 一起提取；`ShadowSettings` 默认保持 `resolution = 1024`、`cascadeCount = 1`、`fitToBounds = false`、`normalBias = 0.0f`（单级以 `(0,0,0)` 为中心、横纵半尺寸 `(6,6)`、近/远面 `0.1/20.1`），并可在 `Properties → Scene` 中交互开启 `3-cascade CSM`（`cascadeCount = 3`）、切换 `Shadow size`（`1024` / `2048`）、启用 `Fit scene bounds`（随场景包围体自适应拟合与纹素对齐）以及调节 `Normal bias`。
阴影作用于 Lambert 与 PBR 直接光，采用 `2D_ARRAY` 阴影深度图与 3×3 亚像素 Tent PCF 平滑过滤，环境项、背景和 UI 保持原行为。

Editor 接收深度偏移默认 0.003（控件范围 `[0, 0.01]`），法线偏移控件范围 `[0, 0.1]`，Runtime 的 `ShadowSettings` 默认 `depthBias` 仍为 0.001。
阴影预览参数均不写入场景 JSON、`SceneDescription` 或 `incubator.json`；打开或重新加载场景保留当前预览开关与参数，光线方向取新 Scene 的原始 Lighting，不另存第二份方向。

首次存在有效独立视口且启用阴影时，会话经 ShaderResource 路由加载 `shadow.vert.spv` 及 `shadow_mask.vert.spv`、`shadow_mask.frag.spv`，
准备成功即释放 CPU Resource。IBL 和天空盒共享当前场景环境与棚拍 BRDF LUT。`Skybox`、`Bloom` 与 `SSAO` 按需准备对应 Shader。关闭或最小化视口不准备额外深度资源；
恢复、调整视口及场景文件切换复用已准备的 Shader、帧槽阴影图和模型缓存。
无布局回调的原直接绘制消费者默认不启用阴影，显式启用仍按 Renderer 约定被拒绝。
