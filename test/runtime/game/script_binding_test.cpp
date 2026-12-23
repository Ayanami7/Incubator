#include "runtime/game/script/script_runtime.h"

#include <gtest/gtest.h>

#include <glm/gtc/quaternion.hpp>
#include <limits>
#include <string>

#include "runtime/scene/scene.h"

namespace Incubator::Game
{
    namespace
    {
        constexpr const char* kPlayerScript = R"lua(
local Player = {}
function Player:start(entity)
    assert(entity == self.entity)
    local ix, iz = Input.movement()
    assert(ix == 0 and iz == 0)
    self.speed = 3
end
function Player:update(dt)
    local x, z = Input.movement()
    self.entity:translate(x * self.speed * dt, 0, z * self.speed * dt)
end
return Player
)lua";

        constexpr const char* kSpinScript = R"lua(
local Spin = {}
function Spin:update(dt)
    self.entity:rotateY(dt)
end
return Spin
)lua";
    }  // namespace

    TEST(ScriptBindingTest, RunsReferencePlayerAndSpinScriptsWithExactMath)
    {
        Scene::Scene scene;
        Scene::Transform playerInitial;
        playerInitial.setScale({2.0f, 3.0f, 4.0f});
        const auto playerId = scene.createEntity(nullptr, playerInitial, true, "Player");

        Scene::Transform spinInitial;
        spinInitial.setPosition({1.0f, 2.0f, 3.0f});
        spinInitial.setScale({0.5f, 0.5f, 0.5f});
        const auto spinId = scene.createEntity(nullptr, spinInitial, false, "Spinner");  // 隐藏实体仍应更新。

        ScriptRuntime runtime;
        size_t playerInst = 0;
        size_t spinInst = 0;
        auto res = runtime.loadInstance(scene, playerId, kPlayerScript, "scripts/player.lua", playerInst);
        ASSERT_TRUE(res.ok) << res.error;
        res = runtime.loadInstance(scene, spinId, kSpinScript, "scripts/spin.lua", spinInst);
        ASSERT_TRUE(res.ok) << res.error;

        ASSERT_TRUE((res = runtime.startInstance(playerInst)).ok) << res.error;
        ASSERT_TRUE((res = runtime.startInstance(spinInst)).ok) << res.error;

        // 仅按 W (0, -1)，dt = 0.5，速度 3 -> 沿 -Z 移动 1.5，保留缩放。
        ASSERT_TRUE((res = runtime.updateInstance(playerInst, 0.5, {0.0f, -1.0f})).ok) << res.error;
        const auto playerPos = scene.lookup(playerId)->transform.position();
        EXPECT_NEAR(playerPos.x, 0.0f, 1e-5f);
        EXPECT_NEAR(playerPos.y, 0.0f, 1e-5f);
        EXPECT_NEAR(playerPos.z, -1.5f, 1e-5f);
        EXPECT_EQ(scene.lookup(playerId)->transform.scale(), glm::vec3(2.0f, 3.0f, 4.0f));

        // 斜向输入超过单位长度时归一化。
        ASSERT_TRUE((res = runtime.updateInstance(playerInst, 1.0, {1.0f, 1.0f})).ok) << res.error;
        const auto diagPos = scene.lookup(playerId)->transform.position();
        const float expectedStep = 3.0f / std::sqrt(2.0f);
        EXPECT_NEAR(diagPos.x, expectedStep, 1e-4f);
        EXPECT_NEAR(diagPos.z, -1.5f + expectedStep, 1e-4f);

        // 隐藏实体绕自身 Y 轴追加 0.5 弧度，位置与缩放保留。
        ASSERT_TRUE((res = runtime.updateInstance(spinInst, 0.5, {0.0f, 0.0f})).ok) << res.error;
        const auto expectedRot = glm::angleAxis(0.5f, glm::vec3(0.0f, 1.0f, 0.0f));
        const auto spinRot = scene.lookup(spinId)->transform.rotation();
        EXPECT_NEAR(std::abs(glm::dot(spinRot, expectedRot)), 1.0f, 1e-5f);
        EXPECT_EQ(scene.lookup(spinId)->transform.position(), glm::vec3(1.0f, 2.0f, 3.0f));
        EXPECT_EQ(scene.lookup(spinId)->transform.scale(), glm::vec3(0.5f, 0.5f, 0.5f));
        EXPECT_EQ(runtime.stackTop(), 0);
    }

    TEST(ScriptBindingTest, IsolatesMultipleInstancesOfSameSourceAndSupportsChildLocalRotation)
    {
        Scene::Scene scene;
        const auto root = scene.createEntity(nullptr, Scene::Transform{}, true, "Root");
        const auto childA = scene.createEntity(nullptr, Scene::Transform{}, true, "ChildA");
        const auto childB = scene.createEntity(nullptr, Scene::Transform{}, true, "ChildB");
        ASSERT_TRUE(scene.setParent(childA, root));
        ASSERT_TRUE(scene.setParent(childB, root));

        const char* source = R"lua(
local count = 0
local Behavior = {}
function Behavior:start(entity)
    count = count + 1
    self.count = count
    sharedGlobal = (sharedGlobal or 0) + 1
    print("started", self.count, sharedGlobal)
end
function Behavior:update(dt)
    count = count + 1
    self.count = self.count + 1
    assert(count == self.count)
    assert(sharedGlobal == 1)
    self.entity:translate(dt, 0, 0)
end
return Behavior
)lua";

        ScriptRuntime runtime;
        size_t instA = 0;
        size_t instB = 0;
        ASSERT_TRUE(runtime.loadInstance(scene, childA, source, "scripts/shared.lua", instA).ok);
        ASSERT_TRUE(runtime.loadInstance(scene, childB, source, "scripts/shared.lua", instB).ok);
        ASSERT_TRUE(runtime.startInstance(instA).ok);
        ASSERT_TRUE(runtime.startInstance(instB).ok);

        const auto updA = runtime.updateInstance(instA, 1.0, {0.0f, 0.0f});
        ASSERT_TRUE(updA.ok) << updA.error;
        const auto updB = runtime.updateInstance(instB, 2.0, {0.0f, 0.0f});
        ASSERT_TRUE(updB.ok) << updB.error;

        EXPECT_NEAR(scene.lookup(childA)->transform.position().x, 1.0f, 1e-5f);
        EXPECT_NEAR(scene.lookup(childB)->transform.position().x, 2.0f, 1e-5f);
        EXPECT_EQ(runtime.stackTop(), 0);
    }

    TEST(ScriptBindingTest, RandomSequencesAreIndependentAcrossInstances)
    {
        Scene::Scene scene;
        const auto first = scene.createEntity();
        const auto second = scene.createEntity();
        ScriptRuntime runtime;
        size_t a = 0, b = 0;
        constexpr auto source = R"lua(
math.randomseed(42)
local expected = {math.random(), math.random()}
math.randomseed(42)
local index = 0
return { update = function()
    index = index + 1
    assert(math.random() == expected[index], "random sequence changed")
end }
)lua";
        ASSERT_TRUE(runtime.loadInstance(scene, first, source, "scripts/random.lua", a).ok);
        ASSERT_TRUE(runtime.loadInstance(scene, second, source, "scripts/random.lua", b).ok);
        for (const auto id : {a, b, a, b})
        {
            const auto result = runtime.updateInstance(id, 0.5, {});
            EXPECT_TRUE(result.ok) << result.error;
        }
        EXPECT_EQ(runtime.stackTop(), 0);
    }

    TEST(ScriptBindingTest, BindsOnlyOnSuccessfulLoadAndRejectsAnotherSceneUntilCleared)
    {
        Scene::Scene first, second;
        const auto a = first.createEntity();
        const auto b = second.createEntity();
        ScriptRuntime runtime;
        size_t active = 0, other = 0;
        constexpr auto move = "return {update = function(self) self.entity:translate(1, 0, 0) end}";
        ASSERT_FALSE(runtime.loadInstance(second, b, "return 42", "scripts/bad.lua", other).ok);
        ASSERT_TRUE(runtime.loadInstance(first, a, move, "scripts/move.lua", active).ok);
        for (const auto source : {"return 42", move})
        {
            const auto result = runtime.loadInstance(second, b, source, "scripts/other.lua", other);
            EXPECT_FALSE(result.ok);
            EXPECT_NE(result.error.find("different scene"), std::string::npos);
            EXPECT_EQ(runtime.instanceCount(), 1u);
            EXPECT_TRUE(runtime.updateInstance(active, 0.5, {}).ok);
        }
        EXPECT_EQ(first.lookup(a)->transform.position().x, 2.0f);
        EXPECT_EQ(second.lookup(b)->transform.position().x, 0.0f);
        runtime.clearInstances();
        ASSERT_TRUE(runtime.loadInstance(second, b, move, "scripts/move.lua", other).ok);
        ASSERT_TRUE(runtime.updateInstance(other, 0.5, {}).ok);
        EXPECT_EQ(second.lookup(b)->transform.position().x, 1.0f);
        EXPECT_EQ(runtime.stackTop(), 0);
    }

    TEST(ScriptBindingTest, RequiresExactlyOneBehaviorTableAndRestoresStack)
    {
        Scene::Scene scene;
        const auto id = scene.createEntity();
        ScriptRuntime runtime;
        size_t inst = 0;
        for (const char* source : {"return", "return { update = function() end }, 123",
                                   "return { start = function() end }, nil"})
        {
            const auto result = runtime.loadInstance(scene, id, source, "scripts/count.lua", inst);
            EXPECT_FALSE(result.ok);
            EXPECT_NE(result.error.find("exactly one"), std::string::npos);
            EXPECT_EQ(runtime.stackTop(), 0);
        }
        ASSERT_TRUE(runtime.loadInstance(scene, id, kSpinScript, "scripts/spin.lua", inst).ok);
        EXPECT_EQ(runtime.stackTop(), 0);
    }

    TEST(ScriptBindingTest, TransformErrorsPreserveStateAndAllowRetry)
    {
        Scene::Scene scene;
        Scene::Transform initial;
        initial.setPosition({3e38f, 0, 0});
        const auto id = scene.createEntity({}, initial, true, "Actor");
        ASSERT_TRUE(scene.setScriptComponent(id, "scripts/transform.lua"));
        ScriptRuntime runtime;
        size_t inst = 0;
        const auto loaded = runtime.loadInstance(scene, id, R"lua(
return { update = function(self, dt)
    if dt == 1 then self.entity:translate(3e38, 0, 0)
    elseif dt == 2 then self.entity:rotateY(1e100)
    else self.entity:translate(0, 1, 0) end
end }
)lua", "scripts/transform.lua", inst);
        ASSERT_TRUE(loaded.ok) << loaded.error;
        ASSERT_TRUE(runtime.startInstance(inst).ok);
        for (const double dt : {1.0, 2.0, 1.0, 2.0})
        {
            const auto result = runtime.updateInstance(inst, dt, {});
            EXPECT_FALSE(result.ok);
            EXPECT_NE(result.error.find("Actor#"), std::string::npos);
            EXPECT_EQ(runtime.stackTop(), 0);
            EXPECT_EQ(scene.lookup(id)->transform.position(), initial.position());
            EXPECT_EQ(scene.lookup(id)->transform.rotation(), initial.rotation());
        }
        ASSERT_TRUE(runtime.updateInstance(inst, 0.5, {}).ok);
        EXPECT_EQ(scene.lookup(id)->transform.position().y, 1.0f);
        ASSERT_TRUE(scene.destroyEntity(id));
        EXPECT_FALSE(runtime.updateInstance(inst, 0.5, {}).ok);
        EXPECT_EQ(runtime.stackTop(), 0);
    }

    TEST(ScriptBindingTest, RejectsInvalidBehaviorTablesBadArgumentsAndDeletedEntity)
    {
        Scene::Scene scene;
        const auto id = scene.createEntity(nullptr, Scene::Transform{}, true, "Victim");
        ScriptRuntime runtime;
        size_t inst = 0;

        auto res = runtime.loadInstance(scene, id, "return 42", "scripts/not_table.lua", inst);
        EXPECT_FALSE(res.ok);
        EXPECT_NE(res.error.find("scripts/not_table.lua"), std::string::npos);

        res = runtime.loadInstance(scene, id, "return {}", "scripts/empty.lua", inst);
        EXPECT_FALSE(res.ok);
        EXPECT_NE(res.error.find("scripts/empty.lua"), std::string::npos);

        res = runtime.loadInstance(scene, id, "return { start = 123 }", "scripts/bad_start.lua", inst);
        EXPECT_FALSE(res.ok);

        res = runtime.loadInstance(scene, id, "return { update = 'nope' }", "scripts/bad_update.lua", inst);
        EXPECT_FALSE(res.ok);

        // 非法变换参数应通过受保护调用报错。
        res = runtime.loadInstance(scene, id,
                                   "return { update = function(self, dt) self.entity:translate(0/0, 0, 0) end }",
                                   "scripts/nan.lua", inst);
        ASSERT_TRUE(res.ok) << res.error;
        res = runtime.updateInstance(inst, 0.1, {0.0f, 0.0f});
        EXPECT_FALSE(res.ok);
        EXPECT_NE(res.error.find("scripts/nan.lua"), std::string::npos);
        EXPECT_NE(res.error.find("Victim"), std::string::npos);
        EXPECT_NE(res.error.find("update"), std::string::npos);

        // 删除实体后再次调用不得访问过期对象。
        ASSERT_TRUE(scene.destroyEntity(id));
        res = runtime.loadInstance(scene, id, kSpinScript, "scripts/deleted.lua", inst);
        EXPECT_FALSE(res.ok);
        EXPECT_EQ(runtime.stackTop(), 0);
    }

    TEST(ScriptBindingTest, PrintHandlesEmptyAndMultipleArgumentsWithoutLeakingStack)
    {
        Scene::Scene scene;
        const auto id = scene.createEntity(nullptr, Scene::Transform{}, true, "Printer");
        ScriptRuntime runtime;
        size_t inst = 0;
        const auto res = runtime.loadInstance(
            scene, id, "return { start = function(self) print(); print('hello', 42, true, nil, '中文') end }",
            "scripts/print_ok.lua", inst);
        ASSERT_TRUE(res.ok) << res.error;
        ASSERT_TRUE(runtime.startInstance(inst).ok);
        EXPECT_EQ(runtime.stackTop(), 0);
    }

    TEST(ScriptBindingTest, SupportsExtendedEntityAccessorsMutatorsWorldPositionAndIsolation)
    {
        Scene::Scene scene;
        Scene::Transform parentTransform;
        parentTransform.setPosition({10.0f, 0.0f, 0.0f});
        parentTransform.setRotation(glm::angleAxis(glm::half_pi<float>(), glm::vec3(0.0f, 1.0f, 0.0f)));
        parentTransform.setScale({2.0f, 3.0f, 4.0f});
        const auto parentId = scene.createEntity(nullptr, parentTransform, true, "Parent");

        Scene::Transform childInitial;
        childInitial.setPosition({1.0f, 2.0f, 3.0f});
        const glm::quat childRot = glm::angleAxis(0.4f, glm::vec3(0.0f, 1.0f, 0.0f));
        childInitial.setRotation(childRot);
        childInitial.setScale({1.5f, 2.0f, 2.5f});
        const auto childId = scene.createEntity(nullptr, childInitial, true, "角色_玩家");
        ASSERT_TRUE(scene.setParent(childId, parentId));
        // 父级隐藏不影响子级自身 isVisible()。
        ASSERT_TRUE(scene.setVisible(parentId, false));

        const glm::mat4 expectedWorld = *scene.worldMatrix(childId);
        const auto otherId = scene.createEntity(nullptr, Scene::Transform(glm::vec3(5.0f, 6.0f, 7.0f)), true, "Other");
        const std::string longName(700, 'L');
        const auto longId = scene.createEntity(nullptr, Scene::Transform{}, true, longName);

        ScriptRuntime runtime;
        size_t childInst = 0;
        size_t otherInst = 0;
        const std::string script = R"lua(
local B = {}
function B:start(entity)
    local px, py, pz = entity:getPosition()
    assert(math.abs(px - 1.0) < 1e-5 and math.abs(py - 2.0) < 1e-5 and math.abs(pz - 3.0) < 1e-5)
    local sx, sy, sz = entity:getScale()
    assert(math.abs(sx - 1.5) < 1e-5 and math.abs(sy - 2.0) < 1e-5 and math.abs(sz - 2.5) < 1e-5)
    assert(entity:isVisible() == true)
    assert(entity:getName() == "角色_玩家")
    assert(select('#', entity:getPosition()) == 3)
    assert(select('#', entity:getScale()) == 3)
    assert(select('#', entity:getWorldPosition()) == 3)
    assert(select('#', entity:setPosition(2.0, -1.0, 0.5)) == 0)
    assert(select('#', entity:setScale(-1.0, 0.0, 2.0)) == 0)
    assert(select('#', entity:setVisible(false)) == 0)
    assert(entity:isVisible() == false)
    self.ticks = 0
end
function B:update(dt)
    -- 隐藏后脚本继续更新并可恢复可见性。
    self.ticks = self.ticks + 1
    if self.ticks == 1 then
        assert(self.entity:isVisible() == false)
        self.entity:setVisible(true)
        assert(self.entity:isVisible() == true)
    end
end
return B
)lua";
        const auto loadChild = runtime.loadInstance(scene, childId, script, "scripts/ext.lua", childInst);
        ASSERT_TRUE(loadChild.ok) << loadChild.error;
        const auto loadOther =
            runtime.loadInstance(scene, otherId,
                                 "return { start = function(self, e) assert(e:getName() == 'Other') end }",
                                 "scripts/other.lua", otherInst);
        ASSERT_TRUE(loadOther.ok) << loadOther.error;

        // 对照 worldMatrix 验证 getWorldPosition 含父级平移、旋转与非均匀缩放。
        size_t worldCheckInst = 0;
        const std::string worldScript =
            "return { start = function(self, e)\n"
            "    local wx, wy, wz = e:getWorldPosition()\n"
            "    assert(math.abs(wx - (" + std::to_string(expectedWorld[3][0]) + ")) < 1e-4)\n"
            "    assert(math.abs(wy - (" + std::to_string(expectedWorld[3][1]) + ")) < 1e-4)\n"
            "    assert(math.abs(wz - (" + std::to_string(expectedWorld[3][2]) + ")) < 1e-4)\n"
            "end }\n";
        ASSERT_TRUE(runtime.loadInstance(scene, childId, worldScript, "scripts/world.lua", worldCheckInst).ok);
        const auto startWorld = runtime.startInstance(worldCheckInst);
        ASSERT_TRUE(startWorld.ok) << startWorld.error;

        const auto startChild = runtime.startInstance(childInst);
        ASSERT_TRUE(startChild.ok) << startChild.error;
        EXPECT_EQ(scene.lookup(childId)->transform.position(), glm::vec3(2.0f, -1.0f, 0.5f));
        EXPECT_EQ(scene.lookup(childId)->transform.scale(), glm::vec3(-1.0f, 0.0f, 2.0f));
        EXPECT_NEAR(std::abs(glm::dot(scene.lookup(childId)->transform.rotation(), childRot)), 1.0f, 1e-5f);
        EXPECT_FALSE(scene.lookup(childId)->visible);
        // 另一实体不受影响。
        EXPECT_EQ(scene.lookup(otherId)->transform.position(), glm::vec3(5.0f, 6.0f, 7.0f));
        EXPECT_TRUE(scene.lookup(otherId)->visible);

        // 隐藏后继续 update 并恢复可见性。
        const auto updChild = runtime.updateInstance(childInst, 0.1, {});
        ASSERT_TRUE(updChild.ok) << updChild.error;
        EXPECT_TRUE(scene.lookup(childId)->visible);

        // 验证超过 512 字节的长实体名也能零拷贝原值返回且保持栈平衡。
        size_t longInst = 0;
        ASSERT_TRUE(runtime.loadInstance(
                        scene, longId,
                        "return { start = function(self, e) local n = e:getName(); assert(#n == 700 and n == string.rep('L', 700)) end }",
                        "scripts/long_name.lua", longInst)
                        .ok);
        const auto startLong = runtime.startInstance(longInst);
        ASSERT_TRUE(startLong.ok) << startLong.error;
        EXPECT_EQ(runtime.stackTop(), 0);
    }

    TEST(ScriptBindingTest, ExtendedEntityApiRejectsBadArgsAndDeletedEntityWithoutPartialWrites)
    {
        Scene::Scene scene;
        const Scene::Transform initial(glm::vec3(3.0f, 4.0f, 5.0f));
        const auto id = scene.createEntity(nullptr, initial, true, "Guarded");
        ScriptRuntime runtime;
        size_t inst = 0;

        for (const char* call : {
                 "self.entity:setPosition(1, 2)",
                 "self.entity:setPosition(1, 0/0, 3)",
                 "self.entity:setPosition(1e39, 0, 0)",
                 "self.entity:setScale('x', 1, 1)",
                 "self.entity:setScale(1, math.huge, 1)",
                 "self.entity:setVisible(1)",
                 "self.entity:setVisible(nil)",
                 "self.entity:setVisible('true')",
             })
        {
            const std::string src = std::string("return { start = function(self) ") + call + " end }";
            ASSERT_TRUE(runtime.loadInstance(scene, id, src, "scripts/bad_arg.lua", inst).ok);
            const auto res = runtime.startInstance(inst);
            EXPECT_FALSE(res.ok) << call;
            EXPECT_NE(res.error.find("scripts/bad_arg.lua"), std::string::npos) << res.error;
            EXPECT_NE(res.error.find("Guarded#"), std::string::npos) << res.error;
            EXPECT_NE(res.error.find("start"), std::string::npos) << res.error;
            EXPECT_EQ(runtime.stackTop(), 0);
            EXPECT_EQ(scene.lookup(id)->transform.position(), initial.position());
            EXPECT_EQ(scene.lookup(id)->transform.scale(), initial.scale());
            EXPECT_TRUE(scene.lookup(id)->visible);
        }

        // 使用先前绑定的已销毁实体句柄逐个调用 8 个新方法。
        const auto deadId = scene.createEntity(nullptr, Scene::Transform{}, true, "SoonDead");
        const std::string deadSrc = R"lua(
return { update = function(self, dt)
    if dt == 1 then self.entity:getPosition()
    elseif dt == 2 then self.entity:setPosition(0, 0, 0)
    elseif dt == 3 then self.entity:getScale()
    elseif dt == 4 then self.entity:setScale(1, 1, 1)
    elseif dt == 5 then self.entity:getWorldPosition()
    elseif dt == 6 then self.entity:isVisible()
    elseif dt == 7 then self.entity:setVisible(false)
    elseif dt == 8 then self.entity:getName()
    end
end }
)lua";
        ASSERT_TRUE(runtime.loadInstance(scene, deadId, deadSrc, "scripts/dead.lua", inst).ok);
        ASSERT_TRUE(scene.destroyEntity(deadId));
        for (double dt = 1.0; dt <= 8.0; dt += 1.0)
        {
            const auto res = runtime.updateInstance(inst, dt, {});
            EXPECT_FALSE(res.ok) << dt;
            EXPECT_NE(res.error.find("SoonDead#"), std::string::npos) << res.error;
            EXPECT_NE(res.error.find("update"), std::string::npos) << res.error;
            EXPECT_EQ(runtime.stackTop(), 0);
        }
    }
}  // namespace Incubator::Game
