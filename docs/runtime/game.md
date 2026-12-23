# 游戏会话与 Lua 实体脚本

`runtime/game/game_session.h` 中的 `Incubator::Game::GameSession` 表示一次独立运行。调用方持有会话，销毁即停止，运行改动不写回编辑场景。可用 `std::optional` 的空状态表示编辑模式。

```cpp
std::optional<Incubator::Game::GameSession> game;
game.emplace(editScene, clearColor, assetSource); // 含脚本时必须传入当前项目资产源
game->tick(deltaSeconds, movement);               // 启动首帧只同步相机
game->tick(deltaSeconds, movement);               // 下一帧开始执行 update 与计时
game->pause();
game->resume();
game->tick(deltaSeconds, movement);               // 恢复首帧不累计暂停时间
game.reset();                                     // 先释放 Lua VM，再释放运行副本
```

构造时通过 [Scene](./scene.md) 的 `cloneForPlay()` 复制当前内存场景，单独保存背景色和开局观察相机。若场景包含任何 `ScriptComponent`，须使用三参重载传入当前项目的 `Resource::AssetSource`；无资产源启动含脚本场景抛出 `CONFIG`。无脚本场景不创建 Lua 虚拟机。

## 时序与生命周期

- **启动**：按场景实体顺序一次扫描并读取全部脚本 → 创建独立 `_ENV` 与行为表 → 全部装载成功后顺序调用一次 `start(entity)` → 同步主相机 → 发布会话。构造完成后不保留 `AssetSource` 借用。
- **更新**：每帧调用 `tick(deltaSeconds, movement)`。零、负值及非有限 `deltaSeconds` 不执行 `update` 或累加 `elapsedSeconds()`；启动和恢复首帧只同步相机。暂停期间画面与时间保持不变。
- **销毁**：析构时先释放脚本状态与 Lua VM，再销毁运行场景副本。停止后再次 Play 会从当前编辑场景重新复制并重新读取脚本文件，无需重启程序或重新编译 C++。
- **错误与信任边界**：仅执行用户主动 Play 的本地受信任项目脚本；加载场景、编辑、缩略图与 Demo 均不执行脚本。读取、编译、顶层或 `start` 失败不发布会话；`update` 失败会记录在 `scriptError()`（只读视图）并立即停止本次会话的后续回调，允许当帧完成绘制，由调用方在下一帧起始安全退回编辑模式。受保护调用无法中断死循环，首版不支持运行不受信任代码。

## Lua 5.5.1 脚本协议

引擎在 `3rdparty/lua-5.5.1/` 静态集成官方 Lua 5.5.1（仅原生 C API，不暴露 Lua 头文件给公开接口）。每个实体拥有独立的 `_ENV` 和 `math` 随机数状态，`string`、`table`、`utf8` 使用各自的库表浅拷贝（仅开放 `assert`、`error`、`ipairs`、`pairs`、`next`、`select`、`tonumber`、`tostring`、`type`、`math`、`string`、`table`、`utf8`、`Input` 和接入 `Script` 日志模块的 `print`；禁用 `_G`、`io`、`os`、`debug`、`package`、`require`、`load`、`loadfile`、`dofile`，拒绝字节码）。

`ScriptRuntime` 同时提供 `checkSyntax(source, virtualPath)` 纯文本编译检查（仅执行 `luaL_loadbufferx(..., "t")`，不运行顶层代码、不创建实例、不调用回调，成功与失败均恢复栈）。`ScriptExecuteResult` 与 `GameSession` 的 `ScriptLoadException` / `scriptErrorLocation()` 携带最小结构化定位信息（`virtualPath` 与可选一基 `line`）；仅当 Lua 原始错误或 traceback 帧严格匹配当前 chunk 文件名时才填充行号，读取失败或协议错误仅保留路径。

`ScriptRuntime` 首次成功装载实体脚本后绑定该场景。其他场景的请求会在执行脚本前被拒绝，已有实例可以继续运行。调用 `clearInstances()` 后可重新绑定场景。

每个 UTF-8 文本块恰好返回一张表，至少实现 `start(entity)` 或 `update(dt)` 之一（存在者须为函数）。回调以冒号语义调用，首次回调前已注入 `self.entity`（与 `start` 的参数相同）。

### 开放 API

| 接口 | 行为 |
|---|---|
| `entity:translate(x, y, z)` | 在父坐标系累加局部位置，保留旋转与缩放；参数须为有限 float |
| `entity:rotateY(radians)` | 绕实体自身 Y 轴追加旋转（弧度），保留位置与缩放；参数须为有限 float |
| `entity:getPosition()` | 读取父坐标系中的局部位置，返回 3 个独立 Lua number（`x, y, z`） |
| `entity:setPosition(x, y, z)` | 覆盖父坐标系中的局部位置，保留旋转与缩放；参数须为有限 float，返回零项 |
| `entity:getScale()` | 读取局部缩放，返回 3 个独立 Lua number（`x, y, z`） |
| `entity:setScale(x, y, z)` | 覆盖局部缩放（允许负值和零），保留位置与旋转；参数须为有限 float，返回零项 |
| `entity:getWorldPosition()` | 用 `Scene::worldMatrix` 读取实体原点世界位置（含父级旋转与缩放，只读），返回 `x, y, z` |
| `entity:isVisible()` | 返回实体自身 `visible` 布尔值，与父级可见性、视锥和渲染结果无关 |
| `entity:setVisible(visible)` | 只接受 Lua `boolean`，写自身可见性；隐藏后脚本仍继续更新，返回零项 |
| `entity:getName()` | 返回当前实体的 UTF-8 名称原值（不拼接 ID） |
| `Input.movement()` | 返回世界 X、Z 移动意图（W/S 为 `−Z/+Z`，A/D 为 `−X/+X`）；长度超过 1 时归一化；顶层与 `start` 阶段返回 `(0, 0)` |
| `print(...)` | 格式化输出到项目日志（`Script` 模块，附脚本路径与实体标签） |

所有实体方法仅作用于当前实例绑定的运行实体，每次按 `EntityId` 查询且不缓存组件地址。缺参、类型错误（例如 `setVisible` 传入非 boolean）、非有限数或超出 `float` 范围、实体已失效均通过受保护调用报错，不会产生部分写入。

> 配套 LuaLS 静态类型声明源文件位于 `docs/scripting/incubator.lua`（`---@meta`），仅供编辑补全使用，运行时不会加载声明文件，补全声明也不会改变上述白名单。

### 完整示例

将脚本放在项目的 `assets/scripts/` 下（组件存相对路径如 `scripts/player.lua`）。

`assets/scripts/player.lua`（挂载到根实体，子主相机局部位置 `(0, 2, 5)` 略向下看）：

```lua
local Player = {}
function Player:start(entity)
    self.speed = 3
end
function Player:update(dt)
    local x, z = Input.movement()
    self.entity:translate(x * self.speed * dt, 0, z * self.speed * dt)
end
return Player
```

`assets/scripts/spin.lua`（挂载到另一实体，仅实现 `update` 即可使用 `self.entity`）：

```lua
local Spin = {}
function Spin:update(dt)
    self.entity:rotateY(dt)
end
return Spin
```

> **首版范围限制**：不支持 `require` 模块、运行中热重载、跨实体访问、动态增删脚本、参数反射、内置代码编辑器、物理或独立 Player 打包。
