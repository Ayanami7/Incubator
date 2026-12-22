# 游戏会话

`runtime/game/game_session.h` 中的 `Incubator::Game::GameSession` 表示一次运行。调用方持有会话，销毁即停止，运行改动不写回。可用 `std::optional` 的空状态表示编辑模式。

```cpp
std::optional<Incubator::Game::GameSession> game;
game.emplace(editScene, clearColor);
game->tick(deltaSeconds);
game->pause();
game->resume();
game->tick(deltaSeconds);
game.reset();
```

构造时通过 [Scene](./scene.md) 复制当前内存场景，单独保存背景色和开局观察相机。可选第三个参数是源实体 ID，目标不存在时抛出 `CONFIG`。在空会话上启动失败后仍可重试。

- 每帧由调用方提供秒数，调用一次 `tick`。启动和恢复首帧只同步相机，此后有限正间隔计入 `elapsedSeconds()`。暂停期间画面与时间保持不变。
- 构造时及每次非暂停更新结束时，以实体主相机更新副本的观察相机。没有主相机或主相机被移除时，使用开局观察相机。
- 从 `scene()` 和 `clearColor()` 借用渲染数据，借用期不超过会话。会话本身无需窗口、文件或系统时钟。
