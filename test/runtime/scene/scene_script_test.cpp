#include "runtime/scene/scene.h"

#include <gtest/gtest.h>

#include <array>
#include <string>

#include "runtime/core/error/error.h"
#include "runtime/scene/scene_description.h"
#include "runtime/scene/scene_file.h"
#include "runtime/scene/scene_rebuild.h"

namespace Incubator::Scene
{
    namespace
    {
        std::string replaceFirst(std::string text, std::string_view from, std::string_view to)
        {
            const auto pos = text.find(from);
            EXPECT_NE(pos, std::string::npos) << "Missing token: " << from;
            if (pos != std::string::npos)
                text.replace(pos, from.size(), to);
            return text;
        }

        void expectDecodeError(std::string_view json, std::string_view expectedField)
        {
            try
            {
                (void)decodeScene(json);
                FAIL() << "Expected decode error containing: " << expectedField;
            }
            catch (const Error::Exception& ex)
            {
                EXPECT_NE(ex.message().find(expectedField), std::string::npos) << ex.message();
            }
        }
    }  // namespace

    TEST(SceneScriptTest, ManagesScriptComponentLifecycleCloneDuplicateAndRestore)
    {
        Scene scene;
        const auto invalidId = EntityId{};
        EXPECT_FALSE(scene.setScriptComponent(invalidId, "scripts/player.lua"));
        EXPECT_FALSE(scene.removeScriptComponent(invalidId));

        const auto parent = scene.createEntity(nullptr, Transform{}, true, "Parent");
        const auto child = scene.createEntity(nullptr, Transform{}, false, "Child");
        ASSERT_TRUE(scene.setParent(child, parent));
        ASSERT_TRUE(scene.setCameraComponent(child, CameraComponent{Perspective{}, true}));
        ASSERT_TRUE(scene.setScriptComponent(child, "Scripts\\Player.LUA"));

        auto view = scene.lookup(child);
        ASSERT_TRUE(view.has_value());
        ASSERT_TRUE(view->script.has_value());
        EXPECT_EQ(view->script->path, "scripts/player.lua");
        EXPECT_FALSE(view->visible);

        // 非法替换必须抛出 CONFIG 且保留原组件不变。
        EXPECT_THROW(scene.setScriptComponent(child, "../escape.lua"), Error::Exception);
        EXPECT_THROW(scene.setScriptComponent(child, "scripts/not_lua.txt"), Error::Exception);
        EXPECT_THROW(scene.setScriptComponent(child, ""), Error::Exception);
        const auto afterInvalid = scene.lookup(child);
        ASSERT_TRUE(afterInvalid->script.has_value());
        EXPECT_EQ(afterInvalid->script->path, "scripts/player.lua");

        // 快照捕获与恢复保留规范路径。
        const auto snapshot = scene.captureEntities();
        ASSERT_TRUE(scene.setScriptComponent(child, "scripts/other.lua"));
        EXPECT_EQ(scene.lookup(child)->script->path, "scripts/other.lua");
        scene.restoreEntities(snapshot);
        EXPECT_EQ(scene.lookup(child)->script->path, "scripts/player.lua");

        // 复制保留引用，修改副本不影响源实体。
        const auto copy = scene.duplicateEntity(child);
        ASSERT_TRUE(copy.valid());
        ASSERT_TRUE(scene.lookup(copy)->script.has_value());
        EXPECT_EQ(scene.lookup(copy)->script->path, "scripts/player.lua");
        ASSERT_TRUE(scene.setScriptComponent(copy, "scripts/spin.lua"));
        EXPECT_EQ(scene.lookup(child)->script->path, "scripts/player.lua");
        EXPECT_EQ(scene.lookup(copy)->script->path, "scripts/spin.lua");

        // cloneForPlay 保留脚本引用且与源场景隔离。
        const auto playCopy = scene.cloneForPlay();
        ASSERT_NE(playCopy.scene, nullptr);
        ASSERT_EQ(playCopy.scene->entityCount(), scene.entityCount());
        ASSERT_TRUE(playCopy.scene->entityAt(1).script.has_value());
        EXPECT_EQ(playCopy.scene->entityAt(1).script->path, "scripts/player.lua");
        ASSERT_TRUE(playCopy.scene->setScriptComponent(playCopy.scene->entityAt(1).id, "scripts/play_only.lua"));
        EXPECT_EQ(scene.lookup(child)->script->path, "scripts/player.lua");

        // 移除脚本不影响实体和相机组件。
        EXPECT_TRUE(scene.removeScriptComponent(child));
        EXPECT_FALSE(scene.removeScriptComponent(child));
        EXPECT_FALSE(scene.lookup(child)->script.has_value());
        EXPECT_TRUE(scene.lookup(child)->camera.has_value());
    }

    TEST(SceneScriptTest, EncodesVersion18DowngradesProperlyAndValidatesInvalidFields)
    {
        Scene scene;
        const auto entity = scene.createEntity(nullptr, Transform{}, true, "Actor");
        const std::array<float, 4> clear{0.1f, 0.2f, 0.3f, 1.0f};

        // 无相机无脚本写出 1.6。
        const std::string json16 = encodeScene(captureScene(scene, clear));
        EXPECT_NE(json16.find("\"minorVersion\": 6"), std::string::npos);

        // 仅相机写出 1.7。
        ASSERT_TRUE(scene.setCameraComponent(entity, CameraComponent{Perspective{}, true}));
        const std::string json17 = encodeScene(captureScene(scene, clear));
        EXPECT_NE(json17.find("\"minorVersion\": 7"), std::string::npos);

        // 脚本与相机共存写出 1.8，即使文件不存在也可正常保存、解码与重建。
        ASSERT_TRUE(scene.setScriptComponent(entity, "scripts/missing_file.lua"));
        const std::string json18 = encodeScene(captureScene(scene, clear));
        EXPECT_NE(json18.find("\"minorVersion\": 8"), std::string::npos);
        EXPECT_NE(json18.find("\"path\": \"scripts/missing_file.lua\""), std::string::npos);

        const auto decoded = decodeScene(json18);
        ASSERT_EQ(decoded.entities.size(), 1u);
        ASSERT_TRUE(decoded.entities[0].script.has_value());
        EXPECT_EQ(decoded.entities[0].script->path, "scripts/missing_file.lua");
        ASSERT_TRUE(decoded.entities[0].camera.has_value());

        const auto rebuilt = rebuildScene(decoded, {});
        ASSERT_NE(rebuilt.scene, nullptr);
        ASSERT_TRUE(rebuilt.scene->entityAt(0).script.has_value());
        EXPECT_EQ(rebuilt.scene->entityAt(0).script->path, "scripts/missing_file.lua");
        ASSERT_TRUE(rebuilt.scene->entityAt(0).camera.has_value());

        // 移除脚本后降回 1.7，再移除相机后降回 1.6。
        ASSERT_TRUE(rebuilt.scene->removeScriptComponent(rebuilt.scene->entityAt(0).id));
        EXPECT_NE(encodeScene(captureScene(*rebuilt.scene, clear)).find("\"minorVersion\": 7"), std::string::npos);
        ASSERT_TRUE(rebuilt.scene->removeCameraComponent(rebuilt.scene->entityAt(0).id));
        EXPECT_NE(encodeScene(captureScene(*rebuilt.scene, clear)).find("\"minorVersion\": 6"), std::string::npos);

        // 非法字段验证（null、非对象、空串、错误类型、非 lua 后缀、越根路径）。
        const std::string scriptObj = "\"script\": {\n                \"path\": \"scripts/missing_file.lua\"\n            }";
        expectDecodeError(replaceFirst(json18, scriptObj, "\"script\": null"), "entities[0].script");
        expectDecodeError(replaceFirst(json18, scriptObj, "\"script\": \"scripts/a.lua\""), "entities[0].script");
        expectDecodeError(replaceFirst(json18, scriptObj, "\"script\": {}"), "entities[0].script.path");
        expectDecodeError(replaceFirst(json18, scriptObj, "\"script\": { \"path\": 123 }"), "entities[0].script.path");
        expectDecodeError(replaceFirst(json18, "\"scripts/missing_file.lua\"", "\"\""), "entities[0].script.path");
        expectDecodeError(replaceFirst(json18, "\"scripts/missing_file.lua\"", "\"scripts/bad.txt\""),
                          "entities[0].script.path");
        expectDecodeError(replaceFirst(json18, "\"scripts/missing_file.lua\"", "\"../bad.lua\""),
                          "entities[0].script.path");
    }
}  // namespace Incubator::Scene
