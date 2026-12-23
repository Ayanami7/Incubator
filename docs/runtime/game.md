# 游戏会话

`runtime/game/game_session.h` 中的 `Incubator::Game::GameSession` 表示一次运行。调用方持有会话，销毁即停止，运行改动不写回。可用 `std::optional` 的空状态表示编辑模式。

```cpp
std::optional<Incubator::Game::GameSession> game;
game.emplace(editScene, clearColor);
game->tick(deltaSeconds); // 启动首帧只同步相机
game->tick(deltaSeconds); // 下一帧开始计时
game->pause();
game->resume();
game->tick(deltaSeconds); // 恢复首帧不累计暂停时间
game.reset();
```

构造时通过 [Scene](./scene.md) 复制当前内存场景，单独保存背景色和开局观察相机。移动示例通过可选第三个参数传入源根实体 ID，会话只保留其在副本中的新 ID。目标不存在时抛出 `CONFIG`。在空会话上启动失败后仍可重试。

- 每帧由调用方提供秒数，调用一次 `tick`。启动和恢复首帧只同步相机，此后有限正间隔计入 `elapsedSeconds()`。暂停期间画面与时间保持不变。
- `tick(deltaSeconds, movement)` 的可选 `glm::vec2` 参数表示世界 X、Z 方向的意图。有效更新先把合成长度限制为 1，再按每秒 3 个单位平移根实体，保留高度、旋转和缩放。未绑定目标、目标已删除或已有父级时跳过移动。
- 构造时及每次非暂停更新结束时，以实体主相机更新副本的观察相机。没有主相机或主相机被移除时，使用开局观察相机。
- 从 `scene()` 和 `clearColor()` 借用渲染数据，借用期不超过会话。会话本身无需窗口、文件或系统时钟。

接入 [AppSession](../app/common.md#当帧场景选择) 时，由帧循环调用 `tick`。在下一次 `beginFrame` 内销毁会话即可停止，运行目标 ID 随副本一起失效。共享模型和覆盖材质仍由编辑场景及其历史持有。
