#include "runtime/game/script/script_bindings.h"

#include <glm/gtc/quaternion.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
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

        float checkFiniteNumber(lua_State* state, int argIndex, const char* name)
        {
            const lua_Number value = luaL_checknumber(state, argIndex);
            if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
                luaL_error(state, "expected finite float for '%s'", name);
            return static_cast<float>(value);
        }

        EntityUserdata* checkEntity(lua_State* state)
        {
            auto* ud = static_cast<EntityUserdata*>(luaL_checkudata(state, 1, kEntityMetatableName));
            if (!ud || !ud->context || !ud->context->scene || !ud->entityId.valid())
                return luaL_error(state, "invalid or expired entity handle"), nullptr;
            return ud;
        }

        int editTransform(lua_State* state, const EntityUserdata& ud, const auto& edit)
        {
            char errorBuf[512]{};
            try
            {
                const auto view = ud.context->scene->lookup(ud.entityId);
                if (!view)
                {
                    copyCString(errorBuf, sizeof(errorBuf), std::string("entity '") + ud.label + "' no longer exists");
                }
                else
                {
                    Scene::Transform transform = view->transform;
                    edit(transform);
                    if (ud.context->scene->setTransform(ud.entityId, transform))
                        return 0;
                    copyCString(errorBuf, sizeof(errorBuf),
                                std::string("failed to update transform for '") + ud.label + "'");
                }
            }
            catch (const Error::Exception& error)
            {
                copyCString(errorBuf, sizeof(errorBuf), error.message());
            }
            // luaL_error 可能通过 longjmp 返回，必须先释放实体快照并退出异常处理。
            return luaL_error(state, "%s", errorBuf);
        }

        int entityTranslate(lua_State* state)
        {
            const EntityUserdata* ud = checkEntity(state);
            const float dx = checkFiniteNumber(state, 2, "x");
            const float dy = checkFiniteNumber(state, 3, "y");
            const float dz = checkFiniteNumber(state, 4, "z");
            return editTransform(state, *ud, [=](Scene::Transform& transform) {
                transform.setPosition(transform.position() + glm::vec3(dx, dy, dz));
            });
        }

        int entityRotateY(lua_State* state)
        {
            const EntityUserdata* ud = checkEntity(state);
            const float radians = checkFiniteNumber(state, 2, "radians");
            return editTransform(state, *ud, [=](Scene::Transform& transform) {
                const glm::quat delta = glm::angleAxis(radians, glm::vec3(0.0f, 1.0f, 0.0f));
                transform.setRotation(transform.rotation() * delta);
            });
        }

        int entityGetPosition(lua_State* state)
        {
            const EntityUserdata* ud = checkEntity(state);
            glm::vec3 position{0.0f};
            bool ok = false;
            char errorBuf[512]{};
            {
                if (const auto view = ud->context->scene->lookup(ud->entityId))
                {
                    position = view->transform.position();
                    ok = true;
                }
                else
                {
                    copyCString(errorBuf, sizeof(errorBuf),
                                std::string("entity '") + ud->label + "' no longer exists");
                }
            }
            if (!ok)
                return luaL_error(state, "%s", errorBuf);
            lua_pushnumber(state, static_cast<lua_Number>(position.x));
            lua_pushnumber(state, static_cast<lua_Number>(position.y));
            lua_pushnumber(state, static_cast<lua_Number>(position.z));
            return 3;
        }

        int entitySetPosition(lua_State* state)
        {
            const EntityUserdata* ud = checkEntity(state);
            const float x = checkFiniteNumber(state, 2, "x");
            const float y = checkFiniteNumber(state, 3, "y");
            const float z = checkFiniteNumber(state, 4, "z");
            return editTransform(state, *ud, [=](Scene::Transform& transform) {
                transform.setPosition(glm::vec3(x, y, z));
            });
        }

        int entityGetScale(lua_State* state)
        {
            const EntityUserdata* ud = checkEntity(state);
            glm::vec3 scale{1.0f};
            bool ok = false;
            char errorBuf[512]{};
            {
                if (const auto view = ud->context->scene->lookup(ud->entityId))
                {
                    scale = view->transform.scale();
                    ok = true;
                }
                else
                {
                    copyCString(errorBuf, sizeof(errorBuf),
                                std::string("entity '") + ud->label + "' no longer exists");
                }
            }
            if (!ok)
                return luaL_error(state, "%s", errorBuf);
            lua_pushnumber(state, static_cast<lua_Number>(scale.x));
            lua_pushnumber(state, static_cast<lua_Number>(scale.y));
            lua_pushnumber(state, static_cast<lua_Number>(scale.z));
            return 3;
        }

        int entitySetScale(lua_State* state)
        {
            const EntityUserdata* ud = checkEntity(state);
            const float x = checkFiniteNumber(state, 2, "x");
            const float y = checkFiniteNumber(state, 3, "y");
            const float z = checkFiniteNumber(state, 4, "z");
            return editTransform(state, *ud, [=](Scene::Transform& transform) {
                transform.setScale(glm::vec3(x, y, z));
            });
        }

        int entityGetWorldPosition(lua_State* state)
        {
            const EntityUserdata* ud = checkEntity(state);
            glm::vec3 worldPos{0.0f};
            bool ok = false;
            char errorBuf[512]{};
            {
                if (const auto matrix = ud->context->scene->worldMatrix(ud->entityId))
                {
                    worldPos = glm::vec3((*matrix)[3]);
                    ok = true;
                }
                else
                {
                    copyCString(errorBuf, sizeof(errorBuf),
                                std::string("entity '") + ud->label + "' no longer exists");
                }
            }
            if (!ok)
                return luaL_error(state, "%s", errorBuf);
            lua_pushnumber(state, static_cast<lua_Number>(worldPos.x));
            lua_pushnumber(state, static_cast<lua_Number>(worldPos.y));
            lua_pushnumber(state, static_cast<lua_Number>(worldPos.z));
            return 3;
        }

        int entityIsVisible(lua_State* state)
        {
            const EntityUserdata* ud = checkEntity(state);
            bool visible = false;
            bool ok = false;
            char errorBuf[512]{};
            {
                if (const auto view = ud->context->scene->lookup(ud->entityId))
                {
                    visible = view->visible;
                    ok = true;
                }
                else
                {
                    copyCString(errorBuf, sizeof(errorBuf),
                                std::string("entity '") + ud->label + "' no longer exists");
                }
            }
            if (!ok)
                return luaL_error(state, "%s", errorBuf);
            lua_pushboolean(state, visible ? 1 : 0);
            return 1;
        }

        int entitySetVisible(lua_State* state)
        {
            const EntityUserdata* ud = checkEntity(state);
            if (lua_type(state, 2) != LUA_TBOOLEAN)
                return luaL_error(state, "expected boolean for 'visible'");
            const bool visible = lua_toboolean(state, 2) != 0;
            bool ok = false;
            char errorBuf[512]{};
            try
            {
                if (ud->context->scene->setVisible(ud->entityId, visible))
                    ok = true;
                else
                    copyCString(errorBuf, sizeof(errorBuf),
                                std::string("entity '") + ud->label + "' no longer exists");
            }
            catch (const Error::Exception& error)
            {
                copyCString(errorBuf, sizeof(errorBuf), error.message());
            }
            if (!ok)
                return luaL_error(state, "%s", errorBuf);
            return 0;
        }

        int entityGetName(lua_State* state)
        {
            const EntityUserdata* ud = checkEntity(state);
            char nameBuf[512]{};
            size_t nameLen = 0;
            bool ok = false;
            bool truncatedToHeap = false;
            std::string_view nameView;
            char errorBuf[512]{};
            {
                if (const auto view = ud->context->scene->lookup(ud->entityId))
                {
                    ok = true;
                    if (view->name.size() < sizeof(nameBuf))
                    {
                        nameLen = view->name.size();
                        if (nameLen > 0)
                            std::memcpy(nameBuf, view->name.data(), nameLen);
                        nameBuf[nameLen] = '\0';
                    }
                    else
                    {
                        truncatedToHeap = true;
                    }
                }
                else
                {
                    copyCString(errorBuf, sizeof(errorBuf),
                                std::string("entity '") + ud->label + "' no longer exists");
                }
            }
            if (!ok)
                return luaL_error(state, "%s", errorBuf);
            if (!truncatedToHeap)
            {
                lua_pushlstring(state, nameBuf, nameLen);
                return 1;
            }
            // 超长名称直接在无活跃 EntityView 的情况下从 scene 读取至字符串并压栈。
            std::string fullName;
            {
                if (const auto view = ud->context->scene->lookup(ud->entityId))
                    fullName = view->name;
            }
            nameView = fullName;
            lua_pushlstring(state, nameView.data(), nameView.size());
            return 1;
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
            lua_pushcfunction(state, entityGetPosition);
            lua_setfield(state, -2, "getPosition");
            lua_pushcfunction(state, entitySetPosition);
            lua_setfield(state, -2, "setPosition");
            lua_pushcfunction(state, entityGetScale);
            lua_setfield(state, -2, "getScale");
            lua_pushcfunction(state, entitySetScale);
            lua_setfield(state, -2, "setScale");
            lua_pushcfunction(state, entityGetWorldPosition);
            lua_setfield(state, -2, "getWorldPosition");
            lua_pushcfunction(state, entityIsVisible);
            lua_setfield(state, -2, "isVisible");
            lua_pushcfunction(state, entitySetVisible);
            lua_setfield(state, -2, "setVisible");
            lua_pushcfunction(state, entityGetName);
            lua_setfield(state, -2, "getName");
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
