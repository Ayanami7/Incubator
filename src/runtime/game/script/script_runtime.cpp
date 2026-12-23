#include "runtime/game/script/script_runtime.h"

#include <spdlog/fmt/fmt.h>

#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

extern "C"
{
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

#include "runtime/game/script/script_bindings.h"
#include "runtime/scene/scene.h"

namespace Incubator::Game
{
    namespace
    {
        constexpr std::array<const char*, 9> kAllowedBaseFunctions = {
            "assert", "error", "ipairs", "pairs", "next", "select", "tonumber", "tostring", "type",
        };

        constexpr std::array<const char*, 3> kCopiedLibraries = {
            "string",
            "table",
            "utf8",
        };

        struct ScriptInstance
        {
            Scene::EntityId entityId;
            std::string virtualPath;
            std::string entityLabel;
            int behaviorRef = LUA_NOREF;
            int entityRef = LUA_NOREF;
            int startRef = LUA_NOREF;
            int updateRef = LUA_NOREF;
            bool started = false;
        };

        std::string makeChunkName(std::string_view virtualPath)
        {
            if (virtualPath.empty())
                return "@<unnamed>";
            if (virtualPath.front() == '@')
                return std::string(virtualPath);
            std::string name;
            name.reserve(virtualPath.size() + 1);
            name.push_back('@');
            name.append(virtualPath);
            return name;
        }

        std::string makeEntityLabel(const Scene::Scene& scene, Scene::EntityId entityId)
        {
            if (const auto view = scene.lookup(entityId))
            {
                if (!view->name.empty())
                    return fmt::format("{}#{}", view->name, entityId.value());
            }
            return fmt::format("#{}", entityId.value());
        }

        std::string formatStageError(std::string_view virtualPath, std::string_view entityLabel, std::string_view stage,
                                     std::string_view detail)
        {
            return fmt::format("{} [{} | {}]: {}", virtualPath, entityLabel, stage, detail);
        }

        std::string popErrorString(lua_State* state)
        {
            size_t len = 0;
            const char* message = lua_tolstring(state, -1, &len);
            std::string result = message ? std::string(message, len) : std::string("Lua error (non-string object)");
            lua_pop(state, 1);
            return result;
        }

        int tracebackHandler(lua_State* state)
        {
            const char* message = lua_tostring(state, 1);
            if (!message)
            {
                if (luaL_callmeta(state, 1, "__tostring") && lua_type(state, -1) == LUA_TSTRING)
                    return 1;
                message = lua_pushfstring(state, "(error object is a %s value)", luaL_typename(state, 1));
            }
            luaL_traceback(state, state, message, 1);
            return 1;
        }

        void copyTableShallow(lua_State* state, int sourceIndex)
        {
            const int absSource = lua_absindex(state, sourceIndex);
            lua_newtable(state);
            const int absDest = lua_gettop(state);
            lua_pushnil(state);
            while (lua_next(state, absSource) != 0)
            {
                lua_pushvalue(state, -2);
                lua_insert(state, -2);
                lua_rawset(state, absDest);
            }
        }

        /// @brief 为单次脚本执行构建隔离的 _ENV 表，仅开放白名单内的函数与库。
        void pushIsolatedEnvironment(lua_State* state, Detail::ScriptBindingContext* context,
                                     const std::string* sourceLabel)
        {
            lua_newtable(state);
            const int envIndex = lua_gettop(state);

            lua_rawgeti(state, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
            const int globalsIndex = lua_gettop(state);

            for (const char* name : kAllowedBaseFunctions)
            {
                lua_getfield(state, globalsIndex, name);
                if (!lua_isnil(state, -1))
                    lua_setfield(state, envIndex, name);
                else
                    lua_pop(state, 1);
            }

            // random 和 randomseed 通过闭包共享状态，浅拷贝库表无法隔离随机序列。
            luaopen_math(state);
            lua_setfield(state, envIndex, LUA_MATHLIBNAME);

            for (const char* libName : kCopiedLibraries)
            {
                lua_getfield(state, globalsIndex, libName);
                if (lua_istable(state, -1))
                {
                    copyTableShallow(state, -1);
                    lua_setfield(state, envIndex, libName);
                }
                lua_pop(state, 1);
            }

            lua_pop(state, 1);  // 弹出 globals

            if (context)
            {
                Detail::pushInputTable(state, context);
                lua_setfield(state, envIndex, "Input");
            }
            if (sourceLabel)
            {
                Detail::pushPrintFunction(state, *sourceLabel);
                lua_setfield(state, envIndex, "print");
            }
        }

        void releaseRef(lua_State* state, int& ref) noexcept
        {
            if (state && ref != LUA_NOREF)
            {
                luaL_unref(state, LUA_REGISTRYINDEX, ref);
                ref = LUA_NOREF;
            }
        }
    }  // namespace

    struct ScriptRuntime::Impl
    {
        lua_State* state = nullptr;
        Detail::ScriptBindingContext bindingContext;
        std::vector<ScriptInstance> instances;

        Impl()
        {
            state = luaL_newstate();
            if (!state)
                return;

            // 仅装载白名单所需的基础库与纯计算库，不装载 io/os/debug/package/coroutine。
            luaL_requiref(state, LUA_GNAME, luaopen_base, 1);
            lua_pop(state, 1);
            luaL_requiref(state, LUA_STRLIBNAME, luaopen_string, 1);
            lua_pop(state, 1);
            luaL_requiref(state, LUA_TABLIBNAME, luaopen_table, 1);
            lua_pop(state, 1);
            luaL_requiref(state, LUA_UTF8LIBNAME, luaopen_utf8, 1);
            lua_pop(state, 1);

            Detail::registerEntityMetatable(state);
        }

        ~Impl()
        {
            clear();
            if (state)
            {
                lua_close(state);
                state = nullptr;
            }
        }

        void clear() noexcept
        {
            for (auto& instance : instances)
            {
                releaseRef(state, instance.behaviorRef);
                releaseRef(state, instance.entityRef);
                releaseRef(state, instance.startRef);
                releaseRef(state, instance.updateRef);
            }
            instances.clear();
            bindingContext.scene = nullptr;
            bindingContext.movement = {0.0f, 0.0f};
            bindingContext.inputActive = false;
        }
    };

    ScriptRuntime::ScriptRuntime() : impl_(std::make_unique<Impl>()) {}
    ScriptRuntime::~ScriptRuntime() = default;
    ScriptRuntime::ScriptRuntime(ScriptRuntime&&) noexcept = default;
    ScriptRuntime& ScriptRuntime::operator=(ScriptRuntime&&) noexcept = default;

    int ScriptRuntime::stackTop() const noexcept
    {
        return (impl_ && impl_->state) ? lua_gettop(impl_->state) : 0;
    }

    size_t ScriptRuntime::instanceCount() const noexcept
    {
        return impl_ ? impl_->instances.size() : 0u;
    }

    void ScriptRuntime::clearInstances() noexcept
    {
        if (impl_)
            impl_->clear();
    }

    ScriptExecuteResult ScriptRuntime::executeChunk(std::string_view source, std::string_view virtualPath)
    {
        if (!impl_ || !impl_->state)
            return {false, "Lua state is not initialized"};

        lua_State* state = impl_->state;
        const int savedTop = lua_gettop(state);
        const std::string chunkName = makeChunkName(virtualPath);

        // "t" 模式严格拒绝预编译字节码。
        const int loadStatus = luaL_loadbufferx(state, source.data(), source.size(), chunkName.c_str(), "t");
        if (loadStatus != LUA_OK)
        {
            std::string error = popErrorString(state);
            lua_settop(state, savedTop);
            return {false, std::move(error)};
        }

        pushIsolatedEnvironment(state, nullptr, nullptr);
        if (!lua_setupvalue(state, -2, 1))
        {
            lua_settop(state, savedTop);
            return {false, "Failed to bind isolated environment for " + chunkName};
        }

        lua_pushcfunction(state, tracebackHandler);
        lua_insert(state, -2);
        const int handlerIndex = lua_gettop(state) - 1;

        const int callStatus = lua_pcall(state, 0, 0, handlerIndex);
        if (callStatus != LUA_OK)
        {
            std::string error = popErrorString(state);
            lua_settop(state, savedTop);
            return {false, std::move(error)};
        }

        lua_settop(state, savedTop);
        return {true, {}};
    }

    ScriptExecuteResult ScriptRuntime::loadInstance(Scene::Scene& scene, Scene::EntityId entityId,
                                                    std::string_view source, std::string_view virtualPath,
                                                    size_t& outInstanceId)
    {
        if (!impl_ || !impl_->state)
            return {false, "Lua state is not initialized"};
        if (!entityId.valid() || !scene.lookup(entityId))
            return {false, formatStageError(virtualPath, fmt::format("#{}", entityId.value()), "load",
                                            "entity does not exist")};

        const std::string entityLabel = makeEntityLabel(scene, entityId);
        if (impl_->bindingContext.scene && impl_->bindingContext.scene != &scene)
            return {false, formatStageError(virtualPath, entityLabel, "load",
                                            "script runtime is bound to a different scene")};

        lua_State* state = impl_->state;
        const int savedTop = lua_gettop(state);
        const std::string chunkName = makeChunkName(virtualPath);
        const std::string sourceLabel = fmt::format("{} | {}", virtualPath, entityLabel);

        const int loadStatus = luaL_loadbufferx(state, source.data(), source.size(), chunkName.c_str(), "t");
        if (loadStatus != LUA_OK)
        {
            std::string error = popErrorString(state);
            lua_settop(state, savedTop);
            return {false, formatStageError(virtualPath, entityLabel, "load", error)};
        }

        pushIsolatedEnvironment(state, &impl_->bindingContext, &sourceLabel);
        if (!lua_setupvalue(state, -2, 1))
        {
            lua_settop(state, savedTop);
            return {false, formatStageError(virtualPath, entityLabel, "load", "failed to bind isolated environment")};
        }

        lua_pushcfunction(state, tracebackHandler);
        lua_insert(state, -2);
        const int handlerIndex = lua_gettop(state) - 1;

        const int callStatus = lua_pcall(state, 0, LUA_MULTRET, handlerIndex);
        if (callStatus != LUA_OK)
        {
            std::string error = popErrorString(state);
            lua_settop(state, savedTop);
            return {false, formatStageError(virtualPath, entityLabel, "load", error)};
        }

        const int behaviorIndex = lua_gettop(state);
        const int resultCount = behaviorIndex - handlerIndex;
        if (resultCount != 1)
        {
            lua_settop(state, savedTop);
            return {false, formatStageError(virtualPath, entityLabel, "load",
                                            fmt::format("script must return exactly one table, got {} values",
                                                        resultCount))};
        }
        if (!lua_istable(state, behaviorIndex))
        {
            const std::string typeName = luaL_typename(state, behaviorIndex);
            lua_settop(state, savedTop);
            return {false, formatStageError(virtualPath, entityLabel, "load",
                                            fmt::format("script must return a table, got {}", typeName))};
        }

        ScriptInstance instance;
        instance.entityId = entityId;
        instance.virtualPath = std::string(virtualPath);
        instance.entityLabel = entityLabel;

        // 校验 start 与 update 类型，至少一个存在。
        lua_getfield(state, behaviorIndex, "start");
        const bool hasStart = !lua_isnil(state, -1);
        if (hasStart && !lua_isfunction(state, -1))
        {
            const std::string typeName = luaL_typename(state, -1);
            lua_settop(state, savedTop);
            return {false, formatStageError(virtualPath, entityLabel, "load",
                                            fmt::format("'start' must be a function, got {}", typeName))};
        }
        if (hasStart)
            instance.startRef = luaL_ref(state, LUA_REGISTRYINDEX);
        else
            lua_pop(state, 1);

        lua_getfield(state, behaviorIndex, "update");
        const bool hasUpdate = !lua_isnil(state, -1);
        if (hasUpdate && !lua_isfunction(state, -1))
        {
            const std::string typeName = luaL_typename(state, -1);
            releaseRef(state, instance.startRef);
            lua_settop(state, savedTop);
            return {false, formatStageError(virtualPath, entityLabel, "load",
                                            fmt::format("'update' must be a function, got {}", typeName))};
        }
        if (hasUpdate)
            instance.updateRef = luaL_ref(state, LUA_REGISTRYINDEX);
        else
            lua_pop(state, 1);

        if (!hasStart && !hasUpdate)
        {
            lua_settop(state, savedTop);
            return {false, formatStageError(virtualPath, entityLabel, "load",
                                            "script table must define 'start' or 'update'")};
        }

        // 创建并注入 self.entity（保持与 start(entity) 相同的 userdata 引用）。
        Detail::pushEntityUserdata(state, &impl_->bindingContext, entityId, entityLabel);
        lua_pushvalue(state, -1);
        lua_setfield(state, behaviorIndex, "entity");
        instance.entityRef = luaL_ref(state, LUA_REGISTRYINDEX);

        lua_pushvalue(state, behaviorIndex);
        instance.behaviorRef = luaL_ref(state, LUA_REGISTRYINDEX);

        lua_settop(state, savedTop);
        outInstanceId = impl_->instances.size();
        impl_->instances.push_back(std::move(instance));
        impl_->bindingContext.scene = &scene;
        return {true, {}};
    }

    ScriptExecuteResult ScriptRuntime::startInstance(size_t instanceId)
    {
        if (!impl_ || !impl_->state)
            return {false, "Lua state is not initialized"};
        if (instanceId >= impl_->instances.size())
            return {false, "invalid script instance id"};

        ScriptInstance& instance = impl_->instances[instanceId];
        if (instance.started)
            return {true, {}};
        instance.started = true;
        if (instance.startRef == LUA_NOREF)
            return {true, {}};

        impl_->bindingContext.inputActive = false;
        impl_->bindingContext.movement = {0.0f, 0.0f};

        lua_State* state = impl_->state;
        const int savedTop = lua_gettop(state);
        lua_pushcfunction(state, tracebackHandler);
        const int handlerIndex = lua_gettop(state);

        lua_rawgeti(state, LUA_REGISTRYINDEX, instance.startRef);
        lua_rawgeti(state, LUA_REGISTRYINDEX, instance.behaviorRef);
        lua_rawgeti(state, LUA_REGISTRYINDEX, instance.entityRef);

        const int callStatus = lua_pcall(state, 2, 0, handlerIndex);
        if (callStatus != LUA_OK)
        {
            std::string error = popErrorString(state);
            lua_settop(state, savedTop);
            return {false, formatStageError(instance.virtualPath, instance.entityLabel, "start", error)};
        }

        lua_settop(state, savedTop);
        return {true, {}};
    }

    ScriptExecuteResult ScriptRuntime::updateInstance(size_t instanceId, double deltaSeconds, glm::vec2 movement)
    {
        if (!impl_ || !impl_->state)
            return {false, "Lua state is not initialized"};
        if (instanceId >= impl_->instances.size())
            return {false, "invalid script instance id"};
        if (!std::isfinite(deltaSeconds) || deltaSeconds <= 0.0)
            return {true, {}};

        ScriptInstance& instance = impl_->instances[instanceId];
        if (instance.updateRef == LUA_NOREF)
            return {true, {}};

        impl_->bindingContext.movement = Detail::clampMovement(movement);
        impl_->bindingContext.inputActive = true;

        lua_State* state = impl_->state;
        const int savedTop = lua_gettop(state);
        lua_pushcfunction(state, tracebackHandler);
        const int handlerIndex = lua_gettop(state);

        lua_rawgeti(state, LUA_REGISTRYINDEX, instance.updateRef);
        lua_rawgeti(state, LUA_REGISTRYINDEX, instance.behaviorRef);
        lua_pushnumber(state, static_cast<lua_Number>(deltaSeconds));

        const int callStatus = lua_pcall(state, 2, 0, handlerIndex);
        impl_->bindingContext.inputActive = false;
        if (callStatus != LUA_OK)
        {
            std::string error = popErrorString(state);
            lua_settop(state, savedTop);
            return {false, formatStageError(instance.virtualPath, instance.entityLabel, "update", error)};
        }

        lua_settop(state, savedTop);
        return {true, {}};
    }
}  // namespace Incubator::Game
