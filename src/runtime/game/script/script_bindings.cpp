#include "runtime/game/script/script_bindings.h"

#include <glm/gtc/quaternion.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

extern "C"
{
#include "lauxlib.h"
#include "lua.h"
}

#include "runtime/core/error/error.h"
#include "runtime/core/log/logger.h"
#include "runtime/scene/scene.h"

namespace Incubator::Game::Detail
{
    namespace
    {
        constexpr const char* kEntityMetatableName = "Incubator.Game.Entity";

        void copyLabel(char (&dest)[128], const std::string& source) noexcept
        {
            const size_t n = std::min(source.size(), sizeof(dest) - 1);
            if (n > 0)
                std::memcpy(dest, source.data(), n);
            dest[n] = '\0';
        }

        void copyCString(char* dest, size_t capacity, const std::string& source) noexcept
        {
            const size_t n = std::min(source.size(), capacity - 1);
            if (n > 0)
                std::memcpy(dest, source.data(), n);
            dest[n] = '\0';
        }

        double checkFiniteNumber(lua_State* state, int argIndex, const char* name)
        {
            const lua_Number value = luaL_checknumber(state, argIndex);
            if (!std::isfinite(static_cast<double>(value)))
                luaL_error(state, "expected finite number for '%s'", name);
            return static_cast<double>(value);
        }

        EntityUserdata* checkEntity(lua_State* state)
        {
            auto* ud = static_cast<EntityUserdata*>(luaL_checkudata(state, 1, kEntityMetatableName));
            if (!ud || !ud->context || !ud->context->scene || !ud->entityId.valid())
                return luaL_error(state, "invalid or expired entity handle"), nullptr;
            return ud;
        }

        int entityTranslate(lua_State* state)
        {
            const EntityUserdata* ud = checkEntity(state);
            const double dx = checkFiniteNumber(state, 2, "x");
            const double dy = checkFiniteNumber(state, 3, "y");
            const double dz = checkFiniteNumber(state, 4, "z");

            const auto view = ud->context->scene->lookup(ud->entityId);
            if (!view)
                return luaL_error(state, "entity '%s' no longer exists", ud->label);

            Scene::Transform transform = view->transform;
            const glm::vec3 nextPos = transform.position() +
                                      glm::vec3(static_cast<float>(dx), static_cast<float>(dy), static_cast<float>(dz));
            if (!std::isfinite(nextPos.x) || !std::isfinite(nextPos.y) || !std::isfinite(nextPos.z))
                return luaL_error(state, "translate produced non-finite position for '%s'", ud->label);

            char errorBuf[512]{};
            bool failed = false;
            try
            {
                transform.setPosition(nextPos);
                if (!ud->context->scene->setTransform(ud->entityId, transform))
                    copyCString(errorBuf, sizeof(errorBuf),
                                std::string("failed to update transform for '") + ud->label + "'"),
                        failed = true;
            }
            catch (const Error::Exception& error)
            {
                copyCString(errorBuf, sizeof(errorBuf), error.message());
                failed = true;
            }
            if (failed)
                return luaL_error(state, "%s", errorBuf);
            return 0;
        }

        int entityRotateY(lua_State* state)
        {
            const EntityUserdata* ud = checkEntity(state);
            const double radians = checkFiniteNumber(state, 2, "radians");

            const auto view = ud->context->scene->lookup(ud->entityId);
            if (!view)
                return luaL_error(state, "entity '%s' no longer exists", ud->label);

            Scene::Transform transform = view->transform;
            const glm::quat delta = glm::angleAxis(static_cast<float>(radians), glm::vec3(0.0f, 1.0f, 0.0f));
            char errorBuf[512]{};
            bool failed = false;
            try
            {
                transform.setRotation(transform.rotation() * delta);
                if (!ud->context->scene->setTransform(ud->entityId, transform))
                    copyCString(errorBuf, sizeof(errorBuf),
                                std::string("failed to update transform for '") + ud->label + "'"),
                        failed = true;
            }
            catch (const Error::Exception& error)
            {
                copyCString(errorBuf, sizeof(errorBuf), error.message());
                failed = true;
            }
            if (failed)
                return luaL_error(state, "%s", errorBuf);
            return 0;
        }

        int inputMovement(lua_State* state)
        {
            const auto* context = static_cast<const ScriptBindingContext*>(lua_touserdata(state, lua_upvalueindex(1)));
            if (!context || !context->inputActive)
            {
                lua_pushnumber(state, 0.0);
                lua_pushnumber(state, 0.0);
                return 2;
            }
            const glm::vec2 move = clampMovement(context->movement);
            lua_pushnumber(state, static_cast<lua_Number>(move.x));
            lua_pushnumber(state, static_cast<lua_Number>(move.y));
            return 2;
        }

        int scriptPrint(lua_State* state)
        {
            const char* source = lua_tostring(state, lua_upvalueindex(1));
            const int count = lua_gettop(state);
            // 先在无非平凡析构 C++ 局部对象的作用域内完成全部 tostring 转换，避免 __tostring 抛错导致 longjmp 泄漏。
            if (count > 0)
                luaL_checkstack(state, count, "too many arguments to print");
            for (int i = 1; i <= count; ++i)
            {
                luaL_tolstring(state, i, nullptr);
            }

            std::string message;
            for (int i = 1; i <= count; ++i)
            {
                if (i > 1)
                    message.push_back('\t');
                size_t len = 0;
                const char* text = lua_tolstring(state, count + i, &len);
                if (text)
                    message.append(text, len);
            }
            lua_pop(state, count);
            auto logger = Log::Registry::get("Script");
            logger.info("[{}] {}", source ? source : "script", message);
            return 0;
        }
    }  // namespace

    glm::vec2 clampMovement(glm::vec2 movement) noexcept
    {
        if (!std::isfinite(movement.x) || !std::isfinite(movement.y))
            return {0.0f, 0.0f};
        const float length = glm::length(movement);
        if (length > 1.0f)
            return movement / length;
        return movement;
    }

    void registerEntityMetatable(lua_State* state)
    {
        if (luaL_newmetatable(state, kEntityMetatableName) != 0)
        {
            lua_newtable(state);
            lua_pushcfunction(state, entityTranslate);
            lua_setfield(state, -2, "translate");
            lua_pushcfunction(state, entityRotateY);
            lua_setfield(state, -2, "rotateY");
            lua_setfield(state, -2, "__index");
        }
        lua_pop(state, 1);
    }

    void pushEntityUserdata(lua_State* state, ScriptBindingContext* context, Scene::EntityId entityId,
                            const std::string& label)
    {
        auto* ud = static_cast<EntityUserdata*>(lua_newuserdatauv(state, sizeof(EntityUserdata), 0));
        ud->context = context;
        ud->entityId = entityId;
        copyLabel(ud->label, label);
        luaL_setmetatable(state, kEntityMetatableName);
    }

    void pushInputTable(lua_State* state, ScriptBindingContext* context)
    {
        lua_newtable(state);
        lua_pushlightuserdata(state, context);
        lua_pushcclosure(state, inputMovement, 1);
        lua_setfield(state, -2, "movement");
    }

    void pushPrintFunction(lua_State* state, const std::string& sourceLabel)
    {
        lua_pushlstring(state, sourceLabel.data(), sourceLabel.size());
        lua_pushcclosure(state, scriptPrint, 1);
    }
}  // namespace Incubator::Game::Detail
