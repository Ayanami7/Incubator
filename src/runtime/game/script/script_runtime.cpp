#include "runtime/game/script/script_runtime.h"

#include <array>
#include <string>
#include <string_view>

extern "C"
{
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

namespace Incubator::Game
{
    namespace
    {
        constexpr std::array<const char*, 9> kAllowedBaseFunctions = {
            "assert", "error", "ipairs", "pairs", "next", "select", "tonumber", "tostring", "type",
        };

        constexpr std::array<const char*, 4> kAllowedLibraries = {
            "math",
            "string",
            "table",
            "utf8",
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

        /// @brief 为单次脚本执行构建隔离的 _ENV 表，仅放入白名单基础函数与库浅拷贝。
        void pushIsolatedEnvironment(lua_State* state)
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

            for (const char* libName : kAllowedLibraries)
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
        }
    }  // namespace

    struct ScriptRuntime::Impl
    {
        lua_State* state = nullptr;

        Impl()
        {
            state = luaL_newstate();
            if (!state)
                return;

            // 仅装载白名单所需的基础库与纯计算库，不装载 io/os/debug/package/coroutine。
            luaL_requiref(state, LUA_GNAME, luaopen_base, 1);
            lua_pop(state, 1);
            luaL_requiref(state, LUA_MATHLIBNAME, luaopen_math, 1);
            lua_pop(state, 1);
            luaL_requiref(state, LUA_STRLIBNAME, luaopen_string, 1);
            lua_pop(state, 1);
            luaL_requiref(state, LUA_TABLIBNAME, luaopen_table, 1);
            lua_pop(state, 1);
            luaL_requiref(state, LUA_UTF8LIBNAME, luaopen_utf8, 1);
            lua_pop(state, 1);
        }

        ~Impl()
        {
            if (state)
            {
                lua_close(state);
                state = nullptr;
            }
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

        pushIsolatedEnvironment(state);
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
}  // namespace Incubator::Game
