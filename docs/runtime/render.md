# Render 模块设计

## 目标与范围

Render 是 IncubatorRuntime 中的 Function 层模块，负责把应用准备的绘制数据提交到图形设备。第一版采用 Vulkan 具体实现，不建立多后端 RHI、通用继承体系或插件框架。

当前执行基线：

- Vulkan 1.3；设备必须支持并启用 Dynamic Rendering 与 Synchronization2。
- Windows、单窗口、主线程录制；上传和绘制使用同一图形队列。
- GPU 内存采用 Vulkan 原生逐 Buffer/Image 分配；当前不引入 VMA 或自研显存池。

设备最低要求包括 Vulkan loader/设备 API 1.3、GLFW 所需 Surface 实例扩展、设备扩展 `VK_KHR_swapchain`、`dynamicRendering` 与 `synchronization2` feature、图形/呈现队列、可采样的深度附件格式（`D32_SFLOAT` / `D16_UNORM`）和 HDR 离屏目标格式（`R16G16B16A16_SFLOAT`）。`VK_KHR_get_surface_capabilities2`、`VK_EXT_surface_maintenance1` 与 `VK_EXT_swapchain_maintenance1` / `swapchainMaintenance1` 为呈现 Fence 的可选能力。`fillModeNonSolid` 为线框预览的可选能力。

调用方在初始化时选择验证模式 `Disabled`、`Optional` 或 `Required`，公共 Renderer 默认采用 `Disabled`。`Optional` 在缺少 Khronos Validation Layer 或 `VK_EXT_debug_utils` 时记录告警并继续；`Required` 缺少任一组件时初始化失败。

`VulkanInstance` 请求 Vulkan 1.3，在创建前确认 GLFW 必需扩展，并在 `VK_KHR_get_surface_capabilities2` 与 `VK_EXT_surface_maintenance1` 同时可用时自动启用两者。`GlfwSurface` 借用 `Window` 创建 Surface。`VulkanDevice` 筛选满足 API 1.3、`VK_KHR_swapchain`、图形与呈现队列、非空 Surface 格式/呈现模式、关键深度/HDR 格式以及 Dynamic Rendering 和 Synchronization2 的全部候选物理设备，并按确定性优先级（独立显卡 > 集成显卡 > 虚拟 GPU > CPU > 其他、图形与呈现同队列族、支持 `swapchainMaintenance1`、支持图形时间戳、API 版本更高）择优选取；无可用设备时汇总各候选淘汰原因。逻辑设备按实例与物理设备共同能力可选启用 `VK_EXT_swapchain_maintenance1` 并输出选中设备类型与回退状态。

## 模块依赖

Render 可使用 Core、Platform、Resource 和 Vulkan；Core、Platform、Resource 不依赖 Render。GLFW 与 Vulkan Surface 的连接属于 Render，`Platform::Window` 不添加 Vulkan 创建接口。公共渲染头文件不暴露 Vulkan 类型，Runtime 对 Vulkan 的链接保持私有。

模型文件由 [Model 消费层](./model.md) 准备并展开为同一 FrameInput/DrawItem，Renderer 不解析文件或遍历节点。
Scene 消费者使用 [SceneFrame](./scene.md#场景帧提取) 持有 extent、相机与绘制列表，提交时调用
提交时通过 `frame.input()` 临时借用当前存储；复制/移动结果后重新取得视图。
独立视口使用 `drawSceneTarget`，支持显式启用的阴影；`drawFrame` 用于直接呈现无阴影帧。
Renderer 不依赖 Scene；旧 extent 跳帧、提交内借用及过期/跨 Renderer GPU 引用拒绝边界保持。
[Scene Runtime Editor](../app/editor.md) 由 EditorApp 统一调用这些入口；
应用可独立提供 FrameInput，GPU 所有权和在途帧同步由 Renderer 管理。
`render/detail/renderer_review.h` 仅供内部数值验证同步借用实际 GPU 网格、材质和 Pipeline；
测试附件与回读代码位于 test/support，应用使用公开的帧提交接口。

源码归入 `src/runtime/render/`，应用入口位于该目录，实现放在 `render/vulkan/`。文件由现有 `IncubatorRuntime` 目标的 `src/runtime/CMakeLists.txt` 收集，不新增渲染库。

## 对象职责与所有权

| 对象 | 职责与所有权 |
|---|---|
| `Renderer` | 由应用创建和持有；借用 `Window`；组合并拥有本次渲染所需内部对象；提供初始化、完整帧绘制和关闭入口。 |
| `GpuResources` | 只可移动的可释放资源组，保持本组创建的对象；关闭时由 Renderer 清空并使其失效，不延长设备寿命。 |
| `Mesh` | 应用可复制的非拥有网格引用；实际顶点/索引对象由资源组、在途帧或 Renderer 保留。 |
| `Texture` | 应用可复制的非拥有纹理引用；实际 Image 由资源组、材质、在途帧或 Renderer 保留，不借用 CPU 资源。 |
| `Material` | 应用可复制的非拥有材质引用；实际对象复制颜色和采样参数，拥有 Sampler 并保持 Texture 依赖，参数与 Descriptor 不可变，由资源组、在途帧或 Renderer 保留。 |
| `VulkanInstance` | 创建并拥有 Vulkan Instance 和可选 debug messenger；查询并启用 GLFW 所需实例扩展；销毁晚于 Surface。 |
| Surface | `GlfwSurface` 由 Render 通过 GLFW 从借用的 Window 创建和销毁；依赖 Instance，Window 必须活到 Surface 销毁之后。 |
| `VulkanDevice` | 筛选满足图形、呈现、Swapchain、关键格式、Dynamic Rendering 和 Synchronization2 的物理设备并按优先级择优（可选启用 `VK_EXT_swapchain_maintenance1`）；创建逻辑设备和队列，查询内存类型并执行有 Fence 的一次性上传提交；销毁前先清理设备子对象。 |
| `VulkanSwapchain` | 拥有交换链及图像视图等呈现资源；依赖 Device 与 Surface。 |
| `VulkanFrameScheduler` | 管理帧槽、提交同步，并协调 Swapchain 图像生命周期；录制交由 `VulkanCommandList`。 |
| `VulkanPipeline` | 拥有图形 Pipeline 与 PipelineLayout；ShaderModule 仅在创建 Pipeline 期间存在。 |
| `VulkanCommandList` | 录制交换链图像布局转换、动态渲染清屏和绘制命令。 |
| `VulkanBuffer` | 每个 Buffer 独立申请 Vulkan 内存；支持 Host Visible 写入及带 staging 的设备本地静态上传。 |
| `VulkanImage` | 仅拥有自行创建的 Image、内存和 ImageView；交换链借用图像仍归 Swapchain 管理。 |
| `VulkanBindingSet` | 拥有共享帧/材质布局，以及帧参数专用的池与每帧槽 DescriptorSet。 |
| `VulkanMaterialBinding` | 每份材质拥有一组纹理/颜色 Descriptor、对应池和只写一次的 16 字节颜色 Uniform Buffer。 |
| `VulkanSampler` | 拥有纹理采样器；DescriptorSet 引用它和 ImageView。 |

GPU 内存首版采用 Vulkan 原生逐资源分配，不接入 VMA，也不自建显存池。`VulkanDevice` 集中选择满足 required、尽量满足 preferred 的内存类型，并提供 Fence 等待的一次性图形队列提交。静态 Buffer 和 RGBA8 Image 通过 staging 上传；Buffer 写入后按非 coherent 属性执行 flush，Image 显式从 Undefined 转为 Transfer Destination，再转为 Shader Read Only。该方案适合当前低数量基础资源，之后如资源数量和分配开销增长，再单独评估 VMA。

`VulkanFrameScheduler` 每帧槽可持有本帧命令引用的共享 GPU 资源。帧槽 Fence 确认提交完成后才清除这些引用；重建和关闭时等待在途帧完成后释放。CPU 可写 Buffer 本身不允许与 GPU 并发读写，调用方需按帧槽隔离区域或等待对应 Fence 后再写。
交换链获取信号量在颜色输出阶段等待；首个图像布局转换以同一阶段作为源，
将获取、布局转换与颜色写入连成依赖，丢弃旧内容也仍须等待获取完成。

`Renderer::drawFrame` 负责一个完整帧。帧槽（两组命令池、命令缓冲、获取信号量和提交 Fence）按帧索引轮转；present 等待信号量和呈现 Fence 按交换链图像索引分配。更新帧参数前等待对应帧槽 Fence，Frame Uniform Buffer 与深度附件按帧槽隔离。帧调度器仅管理获取、提交、呈现和资源持有；场景回调通过 `VulkanCommandList::drawIndexed` 消费网格/材质列表，随后录制 UI。帧参数 set 0 和共享 Pipeline 每次场景录制绑定一次，材质 set 1 与 model push constant 逐物体录制，不覆盖其他物体或帧槽的数据。相机、投影和模型矩阵由应用提供，Renderer 不生成场景相机或按内部时间旋转。外部纹理由 `createTexture` 同步上传，通过 Combined Image Sampler 采样；窗口重建复用网格、材质和纹理。

`Integration::ImGuiRenderer` 将仓库内固定标签 `v1.91.9b-docking` 的核心及 GLFW/Vulkan 后端接入 Runtime，来源见 `3rdparty/imgui-1.91.9b/SOURCE.md`。启用 Docking 和键盘导航，保持单操作系统窗口；工作区是否创建 DockSpace 由消费者决定。Renderer 拥有该适配器，适配器管理 ImGui Context、GLFW 回调和 Vulkan 描述符池/字体资源；其 Vulkan 后端以 `UseDynamicRendering` 配置为当前交换链颜色和深度格式。交换链图像数量或附件格式改变时，Renderer 在等待帧和呈现完成后重新配置后端。关闭或重配置时适配器先调用 `vkDeviceWaitIdle`，再释放 ImGui Vulkan 资源。后端要求交换链至少有两个图像，数量不足时明确报渲染错误。

UI 字体优先从 `<cwd>/assets/fonts/NotoSansSC-Regular.otf` 经平台 FileIO 读取，字体缺失或不可读时记录 `render` 警告日志并回退到 ImGui 内置默认字体，不依赖系统字体路径也不会因此构造失败。原字体与许可随应用部署，来源和覆盖范围见 `assets/fonts/SOURCE.md`。使用现有 stb 栅格化器和 ImGui ChineseSimplifiedCommon 字形范围，覆盖英文、相关标点及约 2500 个常用简体汉字，不保证生僻字或完整 Unicode。

基础字号为 18，基础 FramePadding 为 `(8,6)`，WindowPadding 为 `(12,12)`，其他间距、滚动条及圆角随样式统一缩放。以 `contentScale = Window::getContentScale()` 表示显示器缩放，`framebufferScale = framebufferHeight / windowHeight` 表示实际像素密度：字体按 `18 × contentScale` 栅格化，`FontGlobalScale = 1 / framebufferScale`，样式按 `contentScale / framebufferScale` 缩放。这样 Windows 的逻辑控件随系统缩放变大，而具有独立高密度 framebuffer 的窗口不重复放大逻辑尺寸。

适配器在每次 `beginFrame()`、GLFW 更新显示信息后及 `ImGui::NewFrame()` 前检测上述比例。变化时等待旧 GPU 工作完成，重建字体图集并上传，再从相同基础样式重新计算；稳定帧不重建、不等待设备空闲。字体与样式属于 UI 状态，不改变 Scene、Camera、场景纹理或窗口分辨率。布局持久化当前仍关闭，由消费者后续启用。

应用每轮先轮询事件，再调用 `renderer.beginUiFrame()`。Renderer 在此入口准备交换链、ImGui Vulkan 后端与字体图集，成功才开始 UI 帧并返回 `std::optional<FrameExtent>` 中的实际绘制尺寸；首次零尺寸、最小化或暂不可创建时返回 `std::nullopt`，应用跳过投影计算、UI 构建及绘制。成功后应用使用 ImGui API 构建界面并通过适配器调用 `endFrame()`。`drawData()` 返回仅供本次 `Renderer::drawFrame` 使用的数据；Renderer 在场景 indexed draw 后、结束同一动态渲染作用域前执行 UI 录制回调。UI 数据不跨帧保留；acquire 结果要求跳帧时不提交本轮数据，下一轮在准备后端后重新生成 UI。颜色附件使用 CLEAR 加载和 STORE 保存，因此 UI 叠加时保留场景颜色。

`ShaderResource` 拥有 CPU 字载荷；应用将资源借给 `prepareSceneResources`，Renderer 复制载荷后应用即可释放 CPU Resource。Vulkan Pipeline 创建 ShaderModule 时借用 Renderer 的字数组，Pipeline 创建完成后临时 ShaderModule 即销毁；Renderer 保留自己的 CPU 副本以支持交换链格式变化后的 Pipeline 重建。CPU Resource 的 release 不决定 GPU Pipeline 的销毁时机。首次窗口零尺寸时延后创建 Pipeline，恢复后使用已复制的字数组。

交换链按 Surface 能力选取格式和 extent，present mode 使用 FIFO；图形与呈现队列族不同则使用 concurrent sharing。帧缓冲尺寸或 Surface extent 为零时跳过绘制并保留重建请求，恢复有效尺寸后重新尝试。成功重建会记录尺寸、格式、图像数和原因；`OUT_OF_DATE` 与 `SUBOPTIMAL` 会记录状态并安排重建。重建前等待所有帧提交 Fence 及呈现完成，再创建新交换链并回收旧 image view、交换链图像同步对象；关闭时也等待呈现完成后再销毁同步对象和交换链。驱动支持 `VK_EXT_swapchain_maintenance1` 时通过呈现 Fence 精确等待，不支持时自动回退为 `vkQueueWaitIdle(presentQueue)`。

## 外部纹理与颜色约定

Renderer 通过 `createTexture(const TextureResource&, TextureMipMode = TextureMipMode::BaseLevel, TextureColorSpace = TextureColorSpace::Srgb)`
独立上传纹理，返回 `texture.h` 中的 `Texture` 引用。默认按 `TextureColorSpace::Srgb`（`VK_FORMAT_R8G8B8A8_SRGB`）上传基色/漫反射纹理，显式传入 `TextureColorSpace::Linear` 时按 `VK_FORMAT_R8G8B8A8_UNORM` 上传法线、金属粗糙度等线性数据纹理。每次调用同步上传，返回后不保留
TextureResource 指针或 CPU 像素副本，应用可在下一次绘制前 release 到零。
GPU Image、Sampler、Descriptor 由 Render 持有，在途帧另持有所用 Material 及其 Texture 依赖至 Fence 完成；
交换链重建复用这些纹理，不重新读取、解码或上传。立方体 +Z 面顶部 UV 指向 PNG 首行，
Loader、上传和 Shader 均不再翻转；默认采样仍为 nearest/repeat/基础层。
生成过 mip 的图像同样在窗口重建时复用完整链；相机缩放只影响本帧选取的 mip，
不触发上传或再次生成。精确 texel/UV 对照应显式使用 BaseLevel 与 nearest min/mag。

`TextureMipMode::BaseLevel` 保持原有单 mip 上传；显式选择 `FullChain` 时，在 GPU 上生成
完整链。每轴逐级向下除以 2、最小为 1，直到 1×1，例如 3×5 → 1×2 → 1×1，
1×9 → 1×4 → 1×2 → 1×1。1×1 仍只有一层，不执行 blit。

```cpp
auto texture = renderer.createTexture(cpuTexture, TextureMipMode::FullChain);
MaterialDesc desc{texture};
desc.sampler = {TextureFilter::Linear, TextureFilter::Linear, MipFilter::Linear};
auto material = renderer.createMaterial(desc);
```

上传与采样选项彼此独立：FullChain 配默认材质仍只采基础层；单层图像配 mip 采样不会补建层级。
CPU TextureResource 继续只保存基础层，原有 64 MiB 源像素限制保持。生成使用现有 staging、
图形队列 `executeImmediate` 和逐级线性 `vkCmdBlitImage`；各级在作为源图像前建立 transfer
写到读依赖，返回前全部进入 Shader Read Only，ImageView 覆盖实际层数。没有异步生成或 CPU 回退。
RGB 按 sRGB → 线性过滤 → sRGB 写回，alpha 按线性 straight 通道过滤，不预乘；
黑白等权缩为 1×1 的 RGB 约为 188、alpha 0/255 的均值约为 128。
该转换遵循 [Vulkan blit 规则](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdBlitImage.html)。

`VulkanImage::uploadRgba8` 在 staging/Image 分配前检查设备 `maxImageDimension2D`、
所选格式 optimal tiling 的 SAMPLED_IMAGE/TRANSFER_DST 功能，并查询该 2D、单 array layer、
单 sample 与实际 usage 组合的 image format limits。生成多级时才增加 TRANSFER_SRC usage，
要求 TRANSFER_SRC、BLIT_SRC、BLIT_DST 和线性过滤能力；检查 `maxMipLevels`，并将全部 mip
像素计入 `maxResourceSize` 限制。单层路径与 FullChain 的 1×1 不要求未使用的 blit 能力。
不支持时抛出 RENDER 错误，同时保留 extent/像素长度检查；Resource 不包含设备限制。
直接构造的深度附件、读回图像及后端默认上传仍为单 mip。

场景 RGB 由 sRGB 纹理采样得到 linear 值，与材质线性 RGB 相乘后，直接呈现（`drawFrame`）路径沿用片元 Shader 钳制与 sRGB transfer function 编码后写入 UNORM（`Blend` 在输出空间执行直通混合）；独立视口（`drawSceneTarget`）则先将未钳制的线性 HDR 颜色（主场景含可选天空盒与 3D 调试辅助线，清屏背景为 `(0, 0, 0, 0)`，`Opaque`/`Mask` 写 `alpha = 1`，`Blend` 写入混合后的预乘颜色与覆盖 `alpha`）写入 `VK_FORMAT_R16G16B16A16_SFLOAT` 场景附件，经可选 5 级 HDR Bloom 后，再由全屏显示 Pass（对 `0 < hdr.a < 1` 先还原非预乘线性色并叠加 Bloom、先统一应用 `exposureScale` 再按 `Off` 直通钳制 / `Reinhard` / `ACES Filmic` 完成色调映射与 sRGB 编码并按 `hdr.a` 与 `clearColor` 合成，未覆盖处直接输出 `clearColor`）写入 `VK_FORMAT_R8G8B8A8_UNORM` 视口图像，开启 FXAA 时随后经固定质量 LDR FXAA 输出到同格式独立图像（`LINEAR` + `ClampToEdge` 采样并保留中心像素 alpha）；当提交非空 `FrameInput::outlineDraws` 且已调用 `prepareOutlineResources` 时，在最终输出图像上额外执行 `R8_UNORM` 选中掩码绘制与屏幕空间圆形核膨胀轮廓合成（位于色调映射/Bloom/FXAA 之后，保持描边锐利且不受曝光影响），最后供 ImGui 采样。clearColor 与 ImGui RGB 均为
sRGB 编码值，直接写 UNORM；ImGui 沿用现有编码空间 alpha blending，不修改第三方 Shader。
交换链仅支持 `SRGB_NONLINEAR` colorSpace，按 BGRA8_UNORM、RGBA8_UNORM 顺序选择，
与设备返回的列表顺序无关。单个 UNDEFINED/SRGB_NONLINEAR 选择 BGRA8_UNORM，并检查
颜色附件支持；其他组合明确拒绝并报告候选格式与 colorSpace，不任意回退。
Swapchain 保存并暴露 colorSpace，Renderer 在初始化和重建日志中同时记录格式与 colorSpace。

初始化依赖顺序为 Instance → Surface → Device → Swapchain/帧资源 → 绘制资源；关闭时按反向依赖销毁。Renderer 的对象成员和显式关闭顺序必须保证 Surface 先于 Instance 销毁、所有设备资源先于 Device 销毁，并由应用保证 Window 活到 Renderer 完成关闭。

## 调用与错误约定

构造入口为 `Renderer(window, validationMode)`，Window 必须活到 Renderer 销毁之后。
初始化不需要 Shader、纹理或材质，空列表可直接清屏并显示 UI，不创建场景 Pipeline。
非空列表绘制前，应用显式上传纹理并准备共享场景资源：

```cpp
Renderer renderer(window, RendererValidationMode::Optional);
auto texture = renderer.createTexture(cpuTexture);
auto sharedTexture = texture; // Shares the same upload.
renderer.prepareSceneResources(vertexShader, fragmentShader);
auto material = renderer.createMaterial({sharedTexture}); // Default linear RGB is white.
auto otherMaterial = renderer.createMaterial({sharedTexture, {0.5f, 1.0f, 0.5f}});
// CPU Shader/Texture resources may now be released through ResourceManager.
```

`prepareSceneResources(vertexShader, fragmentShader)` 一次性准备共享 Shader、帧/材质布局与
相机绑定。Shader 由 Resource 层读取并验证 SPIR-V，准备入口拒绝空字数组，复制字载荷以
支持兼容 Pipeline 重建；不接收 Texture 或 Material。重复准备抛出 RENDER 错误。
准备过程先在局部创建副本、Descriptor 和可用 extent 下的 Pipeline，全部成功后才安装；
失败不留下部分准备状态，Renderer 仍可提交空帧或重新准备。Render 不通过 FileIO 或 Loader 读取资产。

直接 `createTexture` 由 Renderer 持有至关闭，传入 GpuResources 的重载由资源组持有；除 `Resource::TextureResource`（RGBA8 2D）外，`createTexture` 同时支持从 `Resource::FloatTextureResource` 上传线性 `VK_FORMAT_R16G16B16A16_SFLOAT`（RGBA16F）2D 或 6 面 Cubemap 及其预生成 mip 链。复制/丢弃 Texture
引用不影响持有；再次显式调用 `createTexture` 独立上传，不自动按路径或内容去重。
`Texture::valid()` 表示实际对象尚被资源组、材质、在途帧或 Renderer 保留，空引用、最后持有结束或关闭后无效；
移动 Renderer 后引用随其内部设备保持有效。
Texture 仅标识 GPU 上传结果，与 CPU ResourceId 分别管理，也不使 Renderer 或设备延迟销毁。
RGBA16F 纹理与 Cubemap 用于环境采样与查找表，不能绑定到材质的 2D RGBA8 贴图槽位。

## 最小材质与绑定

`material.h` 定义 `MaterialDesc`（包含 `texture`、`color`、`sampler`、`shading`、`normalTexture`、`metallicRoughnessTexture`、`normalScale`、`metallic`、`roughness`、`roughnessMode`、`metallicMode`、`alphaMode`、`alphaCutoff`、`baseAlpha`、`doubleSided`、`emissiveFactor` 与 `emissiveTexture`）与 `Material` 引用。
基色纹理 `texture` 是必需输入且必须为 `TextureColorSpace::Srgb`，color 是有限的 0–1 线性 RGB，默认 `{1, 1, 1}`。可选的 `normalTexture` 与 `metallicRoughnessTexture` 若非空则必须属于同一 Renderer 且为 `TextureColorSpace::Linear`（未指定时自动绑定共享 1×1 线性回退纹理，分别对应平坦法线 `{128,128,255,255}` 与白色 `{255,255,255,255}`）。`normalScale` 须有限且 `>= 0`（默认 `1.0f`），`metallic`（默认 `0.0f`）与 `roughness`（默认 `1.0f`）须有限且位于 `[0, 1]`；`roughnessMode` 与 `metallicMode` 默认均为 `MaterialParameterMode::TextureFactor`（贴图通道乘以因子），设为 `MaterialParameterMode::FixedValue` 时在 Shader 中按独立模式位忽略对应贴图通道并直接采用固定覆盖值（即金属度贴图为 0 时也可调成金属）。例如：

```cpp
MaterialDesc desc{texture, {0.25f, 0.5f, 1.0f}};
auto tinted = renderer.createMaterial(desc);
desc.color = {0.0f, 0.0f, 0.0f}; // Does not change tinted.
DrawItem item{mesh, tinted, model};
```

`sampler.h` 中的 `SamplerDesc` 是不含 Vulkan 类型的值描述：`minFilter` 和 `magFilter`
使用 `TextureFilter::Nearest/Linear`，分别控制缩小和放大；`mipFilter` 使用
`MipFilter::BaseLevel/Nearest/Linear`。默认是 nearest、nearest、BaseLevel，U/V 寻址固定 Repeat。
采样字段追加在颜色之后，原有 `{texture}` 和 `{texture, color}` 初始化保持兼容。

```cpp
MaterialDesc filtered{texture};
filtered.sampler = {TextureFilter::Linear, TextureFilter::Linear, MipFilter::BaseLevel};
auto smooth = renderer.createMaterial(filtered);
filtered.sampler = {}; // Does not change smooth.
```

BaseLevel 只选择第 0 层，Nearest 选择最近 mip，Linear 在相邻 mip 之间线性过滤；
多层图像的 sampler 最大 LOD 为实际层数减一。单层图像上的各种选择均只访问第 0 层，
不自动生成或重新上传 mip。为让 min/mag 不同的基础层材质正确区分缩小与放大，后端使用
nearest mip 选择及 `maxLod=0.25`；它仍向下选择第 0 层。min/mag 相同时保持原有 `maxLod=0`。
这是 [Vulkan Sampler 规范](https://docs.vulkan.org/spec/latest/chapters/samplers.html)
规定的基础层过滤方式：直接设零会始终使用 magFilter。
创建含线性 min/mag 或实际多层线性 mip 采样的材质时检查图像格式的线性过滤支持，不支持时报 RENDER；
非法过滤枚举同样拒绝。能力查询只发生在创建阶段，不进入逐帧绘制。

颜色按线性空间相乘，因此白色 texel 乘 `{0.5, 0.5, 0.5}` 后，sRGB 编码结果约为
188/255；默认白色参数保持原纹理的中灰 128/255。材质参数不作用于清屏或 ImGui。

`createMaterial` 要求先准备共享 Shader，并在分配 GPU 资源前检查材质参数和 Texture 从属关系。
`MaterialDesc` 还保存透明模式、非负的 `alphaCutoff`、[0, 1] 范围的 `baseAlpha`、双面标志以及三分量自发光因子。
可选的 `emissiveTexture` 使用同一 Renderer 的 sRGB RGBA8 贴图，可按材质采样器进行线性过滤能力校验。
主场景按材质的 `alphaMode` 与 `doubleSided` 选取预编译管线变体：`Opaque` 与 `Mask` 启用深度测试与深度写入、`CullBack`/`CullNone`；`Blend` 启用深度测试但关闭深度写入，并按直通混合（颜色 `SRC_ALPHA / ONE_MINUS_SRC_ALPHA`、Alpha `ONE / ONE_MINUS_SRC_ALPHA`）配合 `CullBack`/`CullNone` 绘制。Alpha Mask 使用基色贴图 alpha 与 `baseAlpha` 的乘积，并丢弃低于 `alphaCutoff` 的片元。
双面 Lambert 与 PBR 在背面翻转几何法线，再计算光照及法线贴图。自发光贴图与因子在线性空间相乘并累加到 Lambert/PBR 光照，
再进入 HDR 显示映射。无自发光贴图时使用白图，纯基色 Unlit 沿用原有着色。
逐绘制项按模型镜像及投影约定设置正面绕序，使用 Vulkan 1.3 的动态正面状态。[Vulkan 文档](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdSetFrontFace.html)
空、过期、跨 Renderer 纹理，NaN、无穷或越界颜色均明确失败，不替换白图或钳制非法输入。
创建时将参数复制进 64 字节 std140 `MaterialData`（`colorShading`、`surfaceParams`、`emissiveAlpha` 与 `alphaParams`），`colorShading.w` 精确编码模式（0 为 Unlit、1 为 Lambert、2 为 Pbr），`surfaceParams.w` 编码粗糙度/金属度独立模式位（bit 0 为固定粗糙度，bit 1 为固定金属度）；之后不改写该 Buffer
或 Descriptor。`Opaque` 与 `Mask` 场景输出 alpha 固定为 1；`Blend` 输出 `clamp(baseSample.a * baseAlpha, 0, 1)`，在直接呈现路径上于输出空间与背景混合，在离屏 HDR 路径上先写入预乘线性颜色并在显示 Pass 针对 `0 < hdr.a < 1` 还原非预乘线性色、完成曝光色调映射与 sRGB 编码后再按 `mix(clearColor.rgb, encodedSrgb, hdr.a)` 与背景合成。

`ShadingMode` 包含默认 `Unlit`、显式 `Lambert` 与 `Pbr`；旧 `{texture}`、`{texture,color}`、
`{texture,color,sampler}` 初始化保持 Unlit，非法模式在分配材质前按 RENDER 拒绝。
例如 `MaterialDesc{texture, {1,1,1}, {}, ShadingMode::Pbr}`，创建后修改描述不会改变材质。
三种着色模式共用同一着色器与参数块，按 `AlphaMode` 与 `doubleSided` 选取对应的光栅/混合管线变体。

设 `B = textureLinearRGB * materialColor`，`D` 为单位光线传播方向，`N` 为单位世界法线：
Unlit 输出 `B`；Lambert 输出 `B * (ambient + lightColor * intensity * max(dot(N,-D),0) * shadowVisibility)`；
Pbr 在切线空间法线扰动后（`normalScale > 0` 且切线与法线均非退化时构造正交 TBN，否则安全回退至几何法线）结合金属粗糙度贴图（`G` 通道为粗糙度并钳制至 `[0.04, 1]`，`B` 通道为金属度）与相机世界坐标 `cameraPosition`，计算能量守恒漫反射 `kD * B / PI` 与 Cook-Torrance GGX 镜面高光及阴影衰减；当帧输入开启 `iblEnabled` 时，会话共享的漫反射辐照度 Cubemap、按粗糙度分级采样的预过滤镜面 Cubemap 与 BRDF 查找表（Split-Sum）替代 PBR 的常量环境项，方向光强度为零时仍正常输出环境漫反射与镜面反射，关闭时保持原常量环境项。
计算在线性空间进行，最后 clamp 至 `[0,1]` 并使用原有精确 sRGB 编码一次，alpha 固定 1。
零法线没有直接光贡献，仍保留环境项；直接光强度与环境系数同时为零时为黑色。
Lambert 预览支持单方向光、可选阴影和双面材质的背面法线翻转，并累加有效局部光源。

模型 Demo 显式选择 Lambert 并提供方向、线性颜色、强度与环境控件；Render 的默认材质和旧调用仍为 Unlit。

| 数据 | 绑定与更新 |
|---|---|
| 帧相机、光照与 IBL | set 0 / binding 0，1808 字节 std140 `FrameData`（含方向光级联、聚光灯阴影、IBL 与最多 16 盏局部光源），对 vertex/fragment 可见；每个帧槽独立 Buffer/Descriptor，等待 Fence 后更新 |
| 材质纹理 | set 1 / binding 0，Combined Image Sampler；共享已有 Texture，不重复上传 |
| 材质颜色与参数 | set 1 / binding 1，64 字节 fragment Uniform；仅创建时写入 |
| 法线 / 金属粗糙 / 自发光贴图 | set 1 / binding 2–4，分别绑定法线、金属粗糙度（Linear）与自发光（sRGB）贴图；未指定时绑定内部安全占位纹理 |
| 阴影深度图 | set 0 / binding 1（方向光）、binding 5（聚光灯），分别绑定 `sampler2DArray`；内部 nearest/ClampToEdge、非比较采样，按帧槽更新 |
| IBL 环境贴图与 LUT | set 0 / binding 2–4，分别绑定漫反射辐照度 `samplerCube`、预过滤镜面 `samplerCube` 与 BRDF 查找表 `sampler2D`；未调用 `prepareIblResources` 前绑定 1×1 安全占位纹理 |
| 物体 model 与法线变换 | 112 字节 vertex push constant；逐物体录制 |

帧与材质布局由 Renderer 各创建一份；同一 Shader、附件格式和固定状态下，所有材质共用一份
Pipeline。新增材质只分配自己的 Sampler、参数 Buffer、DescriptorPool/Set，不复制相机数据、纹理或
Pipeline；材质不绑定某个帧槽，可以被多帧同时读取。交换链格式变化仅重建兼容 Pipeline，
不会重建材质或重新上传资源。

直接创建的 Material 由 Renderer 保留至关闭，资源组创建的 Material 可随组释放。材质拥有自己的 Sampler 并在内部强持有 Texture；在途帧保留所用 Material，
连带保持参数、Descriptor、Image/Sampler 有效。复制/放下应用 Material 引用不重新创建或
提前销毁 GPU 资源；`valid()`、移动及关闭后失效语义与 Mesh/Texture 一致。
关闭先等待提交和呈现并撤销资源组，再按依赖顺序释放剩余 Pipeline、材质绑定、共享布局和纹理，最后销毁设备。

每个 DrawItem 显式携带一份 Material；同一 Mesh 可搭配不同材质，不同 Mesh 可共享材质，
多个材质可共享 Texture。切换材质只需在下一帧的绘制项中选择另一份已创建引用，不改写
已有参数或 Descriptor。没有场景级默认材质，也不从上一帧保留材质选择。
空列表不要求 Shader 或 Material，继续清屏并绘制可选 UI。

## 帧提交

`frame_input.h` 定义本帧共享相机、光照与绘制列表：

| 类型/字段 | 调用方责任 |
|---|---|
| `FrameExtent { width, height }` | 直接绘制使用 `beginUiFrame()` 的交换链像素尺寸；独立目标使用视口换算的场景像素尺寸，均不使用未换算的逻辑尺寸 |
| `CameraMatrices { view, projection }` | 提供最终 GLM 列主序矩阵；右手坐标，深度 0–1，应用对投影 Y 方向适配一次 |
| `DrawItem { mesh, material, model }` | 每项独立指定同一 Renderer 创建的网格、材质和最终模型矩阵，网格和材质均可共享 |
| `Lighting { direction, color, intensity, ambient, localLights }` | 世界空间方向光、线性 RGB、强度、环境系数及最多 16 盏点光/聚光列表，按值保存 |
| `DebugLine { start, end, color, alpha }` | 离屏 HDR 视口世界空间 3D 调试线段 |
| `FrameInput { extent, camera, draws, lighting, ..., debugLines }` | 相机、光照与设置按值传递，`draws`/`shadowDraws`/`debugLines` 为借用 `span` |

提交签名为 `drawFrame(input, clearColor, recordUi)` 与 `drawSceneTarget(output, input, clearColor, recordUi)`，变换顺序为
`projection * view * model * position`。输入和列表只在本次调用内借用：`VulkanFrameUniform` 共 1808 字节（`std140`）：`view`/`projection` 分别位于偏移 0、64，`lightDirectionIntensity`（128）、`lightColorAmbient`（144）、`cascadeViewProjections[4]`（160）、`cascadeSplits`（416）、`shadowParams`（432）、`shadowMeta`（448）、`cameraPosition`（464）、`iblParams`（480）、`localLightMeta`（496）、定长 `GpuLocalLight localLights[16]`（512，仅打包 `enabled && intensity > 0` 的局部光源）、`spotShadowViewProjections[4]`（1536）与 `spotShadowParams`（1792），
跨场景顶点/片元、阴影深度及天空盒/辅助线 Shader 严格一致。
局部光源按 glTF `KHR_lights_punctual` 平滑窗口距离衰减与聚光灯内外锥角 `smoothstep` 衰减计算，在 PBR（`evalPbrDirect`）与 Lambert 上累加；Unlit 不受局部光源影响。
生产提交在等待当前帧槽 Fence 后一次写入该槽 Buffer，不逐物体改写帧光照；每个 model
及其法线变换用 112 字节 vertex-stage push constant 在命令录制时复制。model 占前 64 字节，
法线矩阵为三个 16 字节对齐的列，偏移分别为 64、80、96；C++ 布局与 Shader 的 mat3 对应。
返回后调用方可修改或销毁相机、
模型与 CPU 列表，不影响已提交帧，不存在逐物体共写同一 Uniform 的覆盖。
Renderer 不额外翻转 Y，不保留输入引用，正常跳帧也不缓存上一帧输入。

`lighting.h` 中的 `Lighting` 默认传播方向 `(0,0,-1)`、白色、强度 1、环境系数 0.1。
方向必须有限且非零，允许非单位值；打包时归一化，Shader 将使用反方向作为指向光源的方向。
颜色和环境系数必须为有限的 `[0,1]`，强度必须有限且非负，0 表示关闭直接光。
非法原始 FrameInput 在获取交换链图像或录制命令前抛 RENDER，包含空绘制列表；之后可重新提交合法帧。
光照属于帧参数，不从 Scene 或 ResourceManager 读取，也不复制到 Material；Unlit 不使用光照，Lambert 使用本帧光照。

绘制列表按提交顺序完整录制，不排序或截断；没有固定物体数量上限，实际受可用内存约束。
Renderer 在获取图像和录制前解析并检查整个列表的 Mesh/Material。空、过期或跨 Renderer
引用使本次调用失败，不提交前面已检查的部分场景，不替换默认资源；之后仍可提交有效新列表。
所有物体共享 Shader、相机和 Pipeline，各自绑定材质，遮挡由现有深度测试决定。空列表仍清屏并执行
可选 UI 回调；列表数量变化不复用上一帧的物体。

提交前 Renderer 会复查可绘制状态。若交换链 extent 已与 `input.extent` 不同，跳过本次
场景及 UI 提交；下一轮重新准备并生成投影，避免旧比例用于新目标。若缩放发生在已获取图像的
命令录制期间，则按该帧已有 extent 完成提交，后续一帧准备新交换链。纹理和静态网格复用。

应用继续拥有主循环，负责事件轮询并准备本帧 CPU 绘制数据。Renderer 一次调用负责获取图像、录制命令、提交和呈现；调用期间消费 CPU 数据，不缓存到下一帧。应用不接触已获取 GPU 帧的取消与补救同步规则。

窗口尺寸为零或交换链暂不可绘制属于正常跳帧，由 Renderer 以非错误结果结束本次调用，不保留本帧绘制数据。初始化失败、必需功能不支持或不可恢复的 Vulkan 操作失败属于渲染错误，沿用 `Error::Exception` 并使用 `Error::Code::RENDER`，通过现有 Log 上报；不吞掉错误后继续运行。

ImGui 接入后，应用通过 UI 适配层开始 UI 帧、构建界面并结束 UI 帧以产生本帧 UI 绘制数据；适配层负责 ImGui 后端和 UI 命令录制，Renderer 在同一完整帧调用中消费数据并完成提交与呈现。UI 数据同样仅在本次调用期间有效。

## 应用网格与持有期

`mesh.h` 的 `MeshVertex` 依次为 `float position[3]`、`float uv[2]`、默认零的 `float normal[3]` 与默认零的 `float tangent[4]`，
紧密 48 字节，偏移分别为 0、12、20、32；旧两字段或三字段聚合初始化的法线/切线为零。
Pipeline 按字段偏移绑定位置、UV、法线和切线（location 0、1、2、3）。实心阴影只读位置，镂空阴影另读 UV。
索引固定为 `uint32_t`，拓扑为三角形列表。
公共输入不包含 Vulkan 类型。

normal 位于几何局部空间，可以为非单位向量；上传时以双精度长度归一化非零法线，避免其幅值导致 GPU 变换溢出，不修改调用方数组。零向量表示无可用法线，上传时不补造方向。`tangent` 的 `xyz` 为局部切线方向、`w` 为副切线手性符号（$\pm 1$）；非有限分量抛 RENDER 拒绝，上传前以双精度长度归一化 `xyz` 并将 `w` 规范化为 $\pm 1$（切线长度为零或 `w == 0` 时四分量归零）。
Renderer 从最终 `DrawItem::model` 的线性部分计算逆转置，并将行列式符号（$\pm 1$ 或奇异时 `0`）随 `VulkanObjectData` 传给顶点 Shader，平移不影响结果，也不另存 Scene 法线状态。
可逆仿射变换支持非均匀、负缩放及正常的小比例缩放，不用固定绝对行列式阈值判定奇异。
奇异或非仿射矩阵使用零法线变换，保留原模型矩阵和绘制；求逆结果无法有限表示时同样置零。
顶点阶段在变换后归一化非零法线并输出世界法线，保留零向量；Lambert 在片元插值后再次归一化，零法线不贡献直接光。

```cpp
// vertices/indices are application-owned vectors; Renderer must already exist.
auto mesh = renderer.createMesh(vertices, indices);
vertices.clear();
indices.clear();
auto sharedMesh = mesh; // Refers to the same upload.
std::array draws = {DrawItem{mesh, material, firstModel}, DrawItem{sharedMesh, otherMaterial, secondModel}};
FrameInput frameInput{extent, camera, draws};
// After beginUiFrame and application matrix/UI preparation:
renderer.drawFrame(frameInput, clearColor, recordUi);
```

`createMesh(span<const MeshVertex>, span<const uint32_t>)` 要求非空顶点与索引、索引数量为 3
的倍数且能表示为 uint32 绘制数量，每个索引小于顶点数量。输入在上传前集中校验，失败抛
RENDER 错误，不创建默认网格。法线的各分量必须有限，非有限值在分配和上传前拒绝；
零法线合法，位置和 UV 的具体内容由应用提供。

上传复用 VulkanBuffer 的同步 staging 路径；成功后不保留 CPU 数组或指针。Renderer
持有直接创建的网格至关闭；资源组重载创建的网格可在组及在途持有结束后回收。复制/丢弃应用的 `Mesh` 引用不改变持有或重新上传。
提交帧另持有本次各绘制项的 GPU 网格、材质及材质的纹理/参数/Descriptor 依赖至 Fence 完成；
提交调用内复制原生绑定和模型矩阵，返回后可修改或释放原 CPU 列表及材质描述。关闭时先等待提交和呈现，再释放网格，
最后销毁设备。变换更新和交换链重建只复用上传结果。

`Mesh::valid()` 表示实际对象仍被保留；空引用、最后资源组及在途持有结束或 Renderer 关闭后的引用无效。
网格只能交回创建它的 Renderer，跨 Renderer 提交明确失败；移动 Renderer 后，网格随其内部
设备继续有效。应用可以保留过期引用，但不能用它绘制，引用不使设备延迟销毁。
Runtime 不生成立方体或平面，也不依赖 Demo；生成样本见 `test/support/render_demo/scene_mesh.h`。
应用集成见 [Editor](../app/editor.md) 与 [最小 Demo](../examples/demo.md)：应用准备模型、构建 ImGui 控件，
再根据本轮状态提取相机及绘制列表；控件不直接写入 GPU 数据。

## 显式可释放的 GPU 资源组

`gpu_resources.h` 的 `GpuResources` 由 `Renderer::createResources()` 创建，只可移动、禁止复制。
`createMesh`、`createTexture`、`createMaterial` 均有首参为 `GpuResources&` 的重载，输入和上传实现与直接创建一致。
组及创建材质时的 Texture 必须属于当前 Renderer；默认空组、已 reset、已关闭或外来组抛 RENDER。

```cpp
auto resources = renderer.createResources();
auto mesh = renderer.createMesh(resources, vertices, indices);
auto texture = renderer.createTexture(resources, cpuTexture);
auto material = renderer.createMaterial(resources, MaterialDesc{texture});
// 保留 resources，构造并提交使用上述引用的 DrawItem。
// 最后使用者结束后 reset；也可将 resources 移入一个共享的上层资产对象。
resources.reset();
```

组内对象独立于 CPU 的 CpuResource，上传返回后即可释放 CPU 载荷。reset 或析构撤销整组持有；移动赋值先撤销目标原有组，
随后接管源组，源变为空组。组不保存回调或裸 Renderer，Renderer 关闭先沿原有等待路径完成工作，再清空存活组并使其失效，
外部组晚析构不会触碰设备。材质强持有实际 Texture，因此可先释放纹理所在组，直到材质及相关在途帧结束才销毁纹理。

| 状态 | 所需持有与回收 |
|---|---|
| 直接创建 | Renderer 强持有至关闭，资源组清理不撤销直接创建的对象 |
| 创建中途失败 | 用局部组接收本次创建；异常展开时撤销整组，已有对象不受影响 |
| 已准备、尚未提交 | 上层使用者保留组；DrawItem、FrameInput 和 SceneFrame 的副本均不拥有 GPU 资源 |
| 主场景或阴影已提交 | 帧槽保留实际 Mesh/Material 及纹理依赖至对应 Fence 完成，随后可销毁已无其他持有的对象 |
| 缓存先释放 | 外部共享的上层资产及已提交帧各自继续保留对象，最后使用结束后才回收 |
| Renderer 先关闭 | 先完成工作，再清空组和设备对象；全部公开引用失效，外部组可安全晚析构 |

必须在提取绘制列表至提交返回期间保留相关组，不能把保存快照误当成 GPU 持有；清理后提交过期引用会被拒绝。
reset 不等待 Fence 或整个设备，释放后的在途对象在对应帧槽等待完成并清除持有时回收。
资源记录仅弱引用资源组创建的对象，不延长其实际寿命；内部帧目标、Shader/Pipeline、白图及字体继续按原生命周期管理。
Model::prepareModel 为每次准备创建资源组，由 PreparedModel 保存；失败释放本次未发布对象，模型管理器显式清理未使用缓存。
模型持有、缓存计数和在途回收的关系见 [Model](./model.md)。

内部 `RendererReviewAccess::resourceCounts` 统计实际存活的 Mesh/Texture/Material，包含直接创建、组、材质依赖及在途保留，
排除上述内部资源，不因条目仍登记就报存活；`waitForFrames` 供复核等待已提交 Fence 并清除帧槽持有，不等待整个设备空闲。

## 功能边界

导入模型可由 Runtime 的 [Model 准备层](./model.md) 调用现有 Mesh/Texture/Material 创建接口，
在一次准备内共享几何和纹理，并为纯色材质显式提供白纹理。应用预先准备共享 Shader，
准备层负责释放本次 CPU 持有；Renderer 不读取模型路径、查询 ResourceManager 或解析文件。
Scene 实体共享准备结果，`Scene::extractSceneFrame` 将实体整体变换左乘模型缓存的节点累计变换，直接展开为普通 DrawItem 列表。应用通过同一 FrameInput 提交，列表借用、在途持有和关闭后的引用校验沿用上述约定。

当前支持共享相机与预编译管线变体、逐物体 Mesh/Material/model 列表（含 `Opaque`/`Mask`/`Blend`、`DoubleSided` 与 `Emissive`）、帧级方向光及最多 16 盏点光源/聚光灯、IBL、Unlit/Lambert/PBR 着色、环境天空盒背景、`Off`/`Reinhard`/`ACES Filmic` 色调映射、5 级 HDR Bloom、3D 调试辅助线、`LDR FXAA`、按需离屏视口像素回读，以及 1–4 级联方向光阴影和最多 4 盏聚光灯的 3×3 Tent PCF 阴影；不提供点光源全向阴影贴图、Deferred/Tiled 光源裁剪、OIT 透明无关混合、异步资产加载、VMA、RenderGraph、多后端或多视口。

### GPU IBL 预计算

在 `prepareDisplayResources` 后调用 `prepareEnvironmentPrecomputeResources` 安装转换、辐照度和预过滤片元着色器。
`buildIblFromEquirectangular` 接收同一 Renderer 的线性 RGBA16F 2D 纹理，在一次同步图形提交中逐面生成
32×32 单级辐照度 Cubemap 和 128×128 八级 GGX 预过滤 Cubemap。指定的 `GpuResources` 持有输出纹理。
临时源 Cubemap 在设备支持 RGBA16F 线性 Blit 时生成源 mip，否则采样源的第 0 级。
[Vulkan Blit 格式要求](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdBlitImage.html)

`prepareIblResources` 可安装预计算结果或内置棚拍 Cubemap，并复用 `studio_brdf_lut.ktx`。
替换时等待所有在途帧槽完成，更新帧槽描述符及最大粗糙度 LOD，再释放旧环境的保活引用。
天空盒采样预过滤 Cubemap 的第 0 级，PBR 按粗糙度采样预过滤链。内置棚拍环境与自定义环境的选择及加载失败回退由 AppSession 处理。[Editor 环境操作](../app/editor.md#独立场景视口)

## 独立场景目标

`prepareDisplayResources(vertexShader, fragmentShader)` 准备全屏显示 Pass 所需 Shader，须在首次调用 `drawSceneTarget` 前调用。
`prepareFxaaResources(fragmentShader)` 须在 `prepareDisplayResources` 之后按需调用，复用全屏顶点 Shader 并以 `LINEAR` / `ClampToEdge` 采样配置准备 LDR FXAA 管线，仅复制 SPIR-V 字码。
`prepareSkyboxResources(vertexShader, fragmentShader)` 与 `prepareDebugLineResources(vertexShader, fragmentShader)` 须在 `prepareSceneResources` 之后按需调用；`prepareBloomResources(prefilter, downsample, upsample)` 须在 `prepareDisplayResources` 之后按需调用，复用全屏顶点 Shader。
`prepareSsaoResources(ssaoFrag, blurFrag)` 在 `prepareDisplayResources` 之后按需创建 SSAO 与双边模糊管线，复用全屏顶点 Shader。
`prepareSceneTarget(extent, fxaa = false)` 等待当前帧槽完成，按场景像素尺寸复用或替换该槽的线性 HDR 颜色（`VK_FORMAT_R16G16B16A16_SFLOAT`）、显示 LDR 颜色（`VK_FORMAT_R8G8B8A8_UNORM`）及深度附件（开启 Bloom 时同时按半分辨率逐级分配至多 5 级 `R16G16B16A16_SFLOAT` 链），并在 `fxaa` 为 `true` 时按需准备同尺寸 FXAA 输出附件及将该开关记录于 `SceneOutput`。
`prepareSceneTarget`、`drawSceneTarget` 和 `sceneImage` 在 moved-from Renderer 上均抛 RENDER，移动后的目标继续可用。
零尺寸返回无效 `SceneOutput`。输出为非拥有引用，尺寸由 `extent()` 查询、开关由 `fxaaEnabled()` 查询；尺寸重建或 Renderer 关闭后失效，
只能交给所属 Renderer 的当前帧槽使用。常规渲染帧不经过 CPU 回读；显式调用 `Renderer::captureLastSceneViewport()` 时才同步等待并回读最近一次成功提交的离屏视口最终 `RGBA8` 图像（无可用输出时返回空值）。

`drawSceneTarget(output, input, clearColor, recordUi)` 固定按以下顺序执行：可选的方向光 CSM 与聚光灯阴影深度 Pass → 线性 HDR 主场景（先 `Opaque`/`Mask`，再当 `skyboxEnabled && iblPrepared` 时以 `LESS_OR_EQUAL`、禁深度写绘制天空盒，再绘制 `Blend` 半透明，最后绘制非空 `debugLines` `LINE_LIST`）→ 可选 SSAO 和双边模糊 → 可选 5 级 HDR Bloom（Karis 防闪烁与 soft-knee `bloomThreshold` 提取、13-tap 降采样、9-tap tent 加性升采样）→ 显示 Pass（先用 SSAO 调制 HDR，再按 `bloomIntensity` 叠加 Bloom，随后执行曝光 `[-8, +8]` EV、`Off` / `Reinhard` / `AcesFilmic` 色调映射、sRGB 编码及半透明混合）写入 LDR 图像 → 可选 LDR FXAA 输出到独立图像；无 IBL 时启用 `skyboxEnabled` 安全回退至 `clearColor`；最后在交换链中记录 UI。
后续 UI 采样沿用对应的 `RGBA8 UNORM` 图像（原 LDR 图或 FXAA 输出图），避免再次编码。图像方向与当前直接绘制一致；`drawFrame` 不支持也不录制 FXAA。
旧附件在槽 Fence 完成后替换，稳定帧不分配目标或等待整个设备空闲；原 `drawFrame` 直接绘制入口继续可用。

`Renderer::wireframeSupported()` 报告设备是否启用 `fillModeNonSolid`。支持时，`FrameInput::wireframe` 在主场景首次请求时创建并缓存 `VK_POLYGON_MODE_LINE` 管线，线宽为 1，保留各材质原有的剔除、混合与深度规则。缺少能力时继续使用填充管线。阴影深度、选中轮廓遮罩和天空盒使用各自的填充管线。 [Vulkan 光栅化模式](https://docs.vulkan.org/refpages/latest/refpages/source/VkPipelineRasterizationStateCreateInfo.html)

SSAO 默认关闭，`ssaoRadius`、`ssaoBias`、`ssaoIntensity` 默认分别为 `0.5`、`0.025`、`1.0`，取值范围分别为 `[0.05, 5]`、`[0, 0.5]`、`[0, 4]`。启用且强度大于零时，从现有深度附件重建视图空间位置和法线，运行 16 样本半球核及深度感知双边模糊。两张全分辨率 `R8_UNORM` 附件按帧槽创建，停用后随槽回收。深度为 1 的背景及天空盒使用完全可见系数。显示 Pass 通过 binding 2 读取遮蔽系数，原始 HDR Bloom 链保持独立。 [Vulkan 深度写入与片元采样同步](https://docs.vulkan.org/guide/latest/synchronization_examples.html)

`Renderer::lastViewportStats()` 返回最近一次已完成的离屏视口帧统计样本 `ViewportStats`（包含 `hasCompletedSample`、`gpuTimestampAvailable`、`gpuTimeMs`、`sceneDrawCount`、`shadowDrawCount`）。时间戳仅在 `drawSceneTarget` 成功提交时随帧槽记录，覆盖可选阴影深度 Pass 前到显示 Pass / FXAA 结束（止于交换链 UI 之前），并在该帧槽既有 Fence 完成后以非等待方式读取（按图形队列 `timestampValidBits` 屏蔽与处理回绕，并乘以 `timestampPeriod` 换算毫秒）；`drawFrame` 与因窗口尺寸变化跳过的帧不产生样本，且不增加额外 GPU 等待。

### 场景图像与 UI 帧

在 `beginUiFrame()` 之后，布局确定图像区域，再调用 `prepareSceneTarget` 和 `sceneImage` 取得当前槽对应输出（原 LDR 或 FXAA）的
ImGui 纹理标识，生成图像命令。Integration 按帧槽分别为原 LDR 图与 FXAA 输出图独立维护描述符绑定及统一采样器；重建目标前先结束旧绑定。
场景目标先写入（并在开启 FXAA 时完成 FXAA 输出写入到片元采样的同步依赖），随后在同一提交中采样到 UI，不增加 CPU 回读。字体图集更新不改变场景图像绑定。
若 UI 生成后窗口尺寸变化，提交跳过该帧，下一轮开始 UI 前重建后端，避免已生成命令引用旧描述符。

### 缩略图与普通 UI 纹理

`renderThumbnail(resources, input, clearColor, extent)` 在独立目标上同步使用 HDR 场景管线与显示 Pass，输出可采样的 RGBA8 UNORM 纹理。
默认尺寸为 128×128，零尺寸返回空值。缩略图使用传入相机、绘制项、光照、曝光和色调映射，禁用阴影、Bloom 和 FXAA，主视口图像及统计保持原值。

`registerUiTexture(texture)` 在 UI 布局期间注册本 Renderer 的二维纹理，返回可直接传给 ImGui 的标识，交换链重建后标识仍有效。
注册会独立持有底层纹理，调用方释放 `GpuResources` 后仍可使用有效的 UI 标识。
`unregisterUiTexture(id)` 注销标识后应停止为后续 UI 帧生成该标识的命令。当前 UI 帧与已提交帧保留绑定和纹理，待对应 Fence 完成后回收。Renderer 关闭时释放剩余绑定。

## 阴影帧参数

`runtime/render/shadow.h` 提供消费者设置 `ShadowSettings`、值快照 `ShadowFrame`、自适应包围盒入口 `makeShadowFrameForBounds` 及多级联视锥入口 `makeCascadedShadowFrame(settings, direction, camera, nearPlane, farPlane, sceneBounds)`（上限 `MAX_SHADOW_CASCADES = 4`）。默认 `resolution = 1024`、`depthBias = 0.001`、`normalBias = 0.0f`、`cascadeCount = 1`、`fitToBounds = false` 以兼容既有基线；开启时支持 `[512, 4096]` 2 的幂次分辨率、纹素网格对齐防抖、1–4 级 PSSM 混合切分、`2D_ARRAY` 多层阴影渲染与 3×3 亚像素 Tent PCF 平滑过滤（结合 `worldNormal * normalBias` 采样与远距 90%–100% 淡出）。

内部阴影采样器继续使用 nearest / ClampToEdge / 非比较模式，阴影图按 `VK_IMAGE_VIEW_TYPE_2D_ARRAY`（每级联一个 array layer）按帧槽隔离创建并在分辨率或级联数变化时于对应 Fence 完成后安全重建；片元基于视图空间负深度选择级联层，再通过 `texelFetch(..., ivec3(coord, int(layer)), 0)` 执行 3×3 Tent PCF，Lambert 与 PBR 直接光共用该可见度结果；关闭时绑定 1×1 全亮白图（`2D_ARRAY`）。

`ShadowSettings::cascadeBlendRatio` 取有限值 `[0.0, 0.5]`。默认 `0.0` 保持原有硬切换。多级联启用混合时，下一级联的投影覆盖前一级联末端的过渡带。片元在带内按视图深度线性混合两级 PCF 可见度，再应用远距淡出。比例通过 `FrameData.shadowMeta.z` 传递。
[CSM 级联混合原理](https://learn.microsoft.com/en-us/windows/win32/dxtecharts/cascaded-shadow-maps#blend-between-cascades)

离屏 `drawSceneTarget` 按局部光源列表顺序，为最多四盏启用且设置 `castShadow` 的有效聚光灯分配阴影层。
正强度、非零外锥角及大于 0.05 的范围是分配条件。其余局部光源保留受光计算，阴影层索引为 `-1`。
`FrameInput` 的聚光灯阴影分辨率默认 512，接收深度与法线偏移默认分别为 0.001 和 0.02。
聚光灯可独立于方向光阴影运行。帧槽在首次需要时配置分层深度图，无有效层时绑定共用白图。
每层使用独立光源透视矩阵，Lambert 与 PBR 仅按对应层的 3×3 Tent PCF 衰减该盏灯的直接光。
[Vulkan 动态渲染附件](https://docs.vulkan.org/refpages/latest/refpages/source/VkRenderingInfo.html)
