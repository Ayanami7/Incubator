#pragma once

#include <glm/vec2.hpp>
#include <string>

#include "runtime/scene/entity.h"

struct lua_State;

namespace Incubator::Scene
{
    class Scene;
}

namespace Incubator::Game::Detail
{
    /// @brief 传给 Lua C API 绑定的共享运行时上下文（生命周期由 ScriptRuntime 独占管理）。
    struct ScriptBindingContext
    {
        Scene::Scene* scene = nullptr;
        glm::vec2 movement{0.0f, 0.0f};
        bool inputActive = false;  ///< 仅在 update 阶段为 true，顶层及 start 阶段返回 (0, 0)。
    };

    /// @brief 绑定到单个实体实例 userdata 的身份数据（不缓存 ECS 组件地址，不把 64 位 ID 转为浮点）。
    struct EntityUserdata
    {
        ScriptBindingContext* context = nullptr;
        Scene::EntityId entityId;
        char label[128]{};
    };

    /// @brief 注册 Entity userdata 元表（幂等）。
    void registerEntityMetatable(lua_State* state);

    /// @brief 将指定实体的 userdata 压入 Lua 栈。
    void pushEntityUserdata(lua_State* state, ScriptBindingContext* context, Scene::EntityId entityId,
                            const std::string& label);

    /// @brief 将实例专属的 Input 表（含 movement 函数）压入 Lua 栈。
    void pushInputTable(lua_State* state, ScriptBindingContext* context);

    /// @brief 将绑定了实例来源标签的 print 函数压入 Lua 栈。
    void pushPrintFunction(lua_State* state, const std::string& sourceLabel);

    /// @brief 归一化移动向量：非有限分量视为 0，仅当长度超过 1 时归一化。
    glm::vec2 clampMovement(glm::vec2 movement) noexcept;
}  // namespace Incubator::Game::Detail
