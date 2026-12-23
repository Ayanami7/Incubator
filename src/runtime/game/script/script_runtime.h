#pragma once

#include <glm/vec2.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "runtime/scene/entity.h"

namespace Incubator::Scene
{
    class Scene;
}

namespace Incubator::Game
{
    /// @brief 脚本失败时的结构化位置信息（行号为一基，仅当能与当前脚本 chunk 严格匹配时提供）。
    struct ScriptErrorLocation
    {
        std::string virtualPath;
        std::optional<uint32_t> line;
    };

    /// @brief 受保护 Lua 文本块或回调执行结果。
    struct ScriptExecuteResult
    {
        bool ok = false;
        std::string error;
        std::optional<ScriptErrorLocation> location;
    };

    /// @brief 管理单个 Lua 5.5.1 虚拟机与实体行为实例，提供隔离环境与受保护调用。
    /// @note 公开头文件不暴露 Lua 头文件或裸 lua_State*，仅在内部实现使用原生 C API。
    class ScriptRuntime
    {
    public:
        ScriptRuntime();
        ~ScriptRuntime();

        ScriptRuntime(const ScriptRuntime&) = delete;
        ScriptRuntime& operator=(const ScriptRuntime&) = delete;
        ScriptRuntime(ScriptRuntime&&) noexcept;
        ScriptRuntime& operator=(ScriptRuntime&&) noexcept;

        /// @brief 仅以文本模式执行 Lua 语法编译检查（不运行顶层代码、不创建实例、不调用回调）。
        ScriptExecuteResult checkSyntax(std::string_view source, std::string_view virtualPath);

        /// @brief 按长度加载并受保护地执行无绑定 UTF-8 Lua 文本块（拒绝字节码）。
        ScriptExecuteResult executeChunk(std::string_view source, std::string_view virtualPath);

        /// @brief 为目标实体装载脚本并创建独立实例（校验返回表、注入 self.entity）。
        /// @note 首次成功装载后绑定场景，调用 clearInstances() 前拒绝其他场景的装载请求。
        /// @param scene 本次运行独占的场景，须在实例存活期间保持有效。
        /// @param entityId 实体在运行副本中的逻辑身份。
        /// @param source UTF-8 Lua 源码文本。
        /// @param virtualPath 资产虚拟路径（用于 chunk 名与错误定位）。
        /// @param outInstanceId 成功时写入实例句柄（从 0 起的顺序索引）。
        ScriptExecuteResult loadInstance(Scene::Scene& scene, Scene::EntityId entityId, std::string_view source,
                                         std::string_view virtualPath, size_t& outInstanceId);

        /// @brief 按冒号语义调用指定实例的 start(entity)（未定义时视为成功；输入返回 (0,0)）。
        ScriptExecuteResult startInstance(size_t instanceId);

        /// @brief 按冒号语义调用指定实例的 update(dt)（未定义时视为成功；启用当帧输入）。
        ScriptExecuteResult updateInstance(size_t instanceId, double deltaSeconds, glm::vec2 movement);

        /// @brief 释放全部实例回调引用并解除场景绑定。
        void clearInstances() noexcept;

        /// @brief 当前已装载的实例数量。
        size_t instanceCount() const noexcept;

        /// @brief 返回当前 Lua 栈深度，用于校验受保护调用前后的栈平衡。
        int stackTop() const noexcept;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
}  // namespace Incubator::Game
