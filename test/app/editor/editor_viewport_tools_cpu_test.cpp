// 编译期确认控制器、操作接口与 Gizmo 头文件独立于 ImGui 与 Vulkan。
#include "app/editor/assets/asset_thumbnail_cache.h"
#include "app/editor/editing/editor_controller.h"
#include "app/editor/ui/editor_log_buffer.h"
#include "app/editor/editing/editor_operations.h"
#include "app/editor/viewport/gizmo.h"
#include "app/editor/viewport/viewport_debug_lines.h"
#include "app/editor/viewport/viewport_screenshot.h"
#include "runtime/resource/asset_importer.h"

#ifdef IMGUI_VERSION
#error "editor_controller.h and viewport_input.h must not include imgui.h"
#endif

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <limits>
#include <string>
#include <type_traits>
#include <vector>

#include "app/common/viewport_input.h"
#include "app/editor/viewport/selection_overlay.h"
#include "app/editor/ui/workspace.h"
#include "runtime/core/error/error.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/resource/asset_source.h"
#include "runtime/resource/resource_manager.h"
#include "runtime/scene/scene.h"

namespace
{
    using namespace Incubator;
    namespace fs = std::filesystem;

    TEST(EditorWorkspaceTest, DefaultsExpandPanelsFromPreviousSizesAndPreserveRoomOnSmallWindows)
    {
        constexpr auto wide = Editor::defaultWorkspaceSplit(3840.0f, 2160.0f);
        const float wideLeft = 3840.0f * wide.left;
        EXPECT_NEAR(wideLeft, 320.0f * 1.4f, 0.01f);
        EXPECT_NEAR((3840.0f - wideLeft) * wide.right, 380.0f * 1.4f, 0.01f);
        EXPECT_NEAR(2160.0f * wide.bottom, 260.0f * 1.4f, 0.01f);
        constexpr auto standard = Editor::defaultWorkspaceSplit(1280.0f, 720.0f);
        const float standardLeft = 1280.0f * standard.left;
        EXPECT_NEAR(standardLeft, 256.0f * 1.4f, 0.01f);
        EXPECT_NEAR((1280.0f - standardLeft) * standard.right, 332.8f * 1.4f, 0.01f);
        EXPECT_NEAR(720.0f * standard.bottom, 180.0f * 1.4f, 0.01f);
        constexpr auto small = Editor::defaultWorkspaceSplit(640.0f, 480.0f);
        EXPECT_NEAR((1.0f - small.left) * (1.0f - small.right), 0.30f, 0.001f);
        EXPECT_GE(1.0f - small.bottom, 0.58f);
    }

    Editor::AssetThumbnailImage thumbnail(uint64_t id, std::vector<std::string> dependencies = {})
    {
        return {{}, {Editor::AssetThumbnailState::Ready, id, {128, 128}}, std::move(dependencies)};
    }

    TEST(AssetThumbnailCacheTest, NormalizesPathsAndLimitsGenerationToOneAttemptPerFrame)
    {
        using enum Editor::AssetThumbnailState;
        std::vector<uint64_t> released;
        Editor::AssetThumbnailCache cache(2, [&](uint64_t id) { released.push_back(id); });
        int attempts = 0;
        const auto generate = [&] {
            ++attempts;
            return thumbnail(1);
        };
        cache.beginFrame();
        EXPECT_EQ(cache.request("Models/../Textures/Color.PNG", generate).state, Ready);
        EXPECT_EQ(cache.request("/textures\\COLOR.png", generate).textureId, 1u);
        EXPECT_EQ(cache.request("models/other.obj", generate).state, Missing);
        EXPECT_EQ(attempts, 1);
        cache.beginFrame();
        EXPECT_EQ(cache.request("models/broken.obj", [] { return std::nullopt; }).state, Failed);
        EXPECT_EQ(cache.request("models/other.obj", generate).state, Missing);
        cache.beginFrame();
        EXPECT_EQ(cache.request("MODELS/BROKEN.OBJ", generate).state, Failed);
        EXPECT_EQ(attempts, 1);
        cache.invalidate("models/broken.obj");
        EXPECT_EQ(cache.request("models/broken.obj", [] { return thumbnail(2); }).state, Ready);
        cache.clear();
        EXPECT_EQ(released, (std::vector<uint64_t>{2, 1}));
    }

    TEST(AssetThumbnailCacheTest, EvictsLeastRecentlyUsedAndKeepsEntriesUsedInCurrentFrame)
    {
        using enum Editor::AssetThumbnailState;
        std::vector<uint64_t> released;
        Editor::AssetThumbnailCache cache(2, [&](uint64_t id) { released.push_back(id); });
        cache.beginFrame();
        EXPECT_EQ(cache.request("a.png", [] { return thumbnail(1); }).state, Ready);
        cache.beginFrame();
        EXPECT_EQ(cache.request("b.jpg", [] { return thumbnail(2); }).state, Ready);
        cache.beginFrame();
        EXPECT_EQ(cache.request("a.png", [] { return std::nullopt; }).textureId, 1u);
        EXPECT_EQ(cache.request("c.obj", [] { return thumbnail(3); }).state, Ready);
        EXPECT_EQ(cache.size(), 2u);
        EXPECT_EQ(cache.find("b.jpg").state, Missing);
        EXPECT_EQ(released, (std::vector<uint64_t>{2}));
        cache.beginFrame();
        EXPECT_EQ(cache.request("c.obj", [] { return std::nullopt; }).textureId, 3u);
        EXPECT_EQ(cache.request("a.png", [] { return std::nullopt; }).textureId, 1u);
        EXPECT_EQ(cache.request("d.glb", [] { return thumbnail(4); }).state, Missing);
        EXPECT_EQ(cache.size(), 2u);
    }

    TEST(AssetThumbnailCacheTest, InvalidatesSharedDependenciesAndPreservesUnrelatedPreviews)
    {
        using enum Editor::AssetThumbnailState;
        std::vector<uint64_t> released;
        Editor::AssetThumbnailCache cache(Editor::AssetThumbnailCache::CAPACITY,
                                          [&](uint64_t id) { released.push_back(id); });
        cache.beginFrame();
        cache.request("paint.png", [] { return thumbnail(1); });
        cache.beginFrame();
        cache.request("a.obj", [] { return thumbnail(2, {"paint.png"}); });
        cache.beginFrame();
        cache.request("b.glb", [] { return thumbnail(3, {"paint.png"}); });
        cache.beginFrame();
        cache.request("other.jpg", [] { return thumbnail(4); });
        cache.beginFrame();
        cache.request("new.png", [] { return std::nullopt; });
        const std::array textures{std::string("NEW.PNG")};
        cache.invalidate("/A.OBJ", textures);
        EXPECT_EQ(released, (std::vector<uint64_t>{3, 2, 1}));
        EXPECT_EQ(cache.find("paint.png").state, Missing);
        EXPECT_EQ(cache.find("a.obj").state, Missing);
        EXPECT_EQ(cache.find("b.glb").state, Missing);
        EXPECT_EQ(cache.find("new.png").state, Missing);
        EXPECT_EQ(cache.find("other.jpg").textureId, 4u);
    }


    TEST(EditorSelectionOverlayTest, ClipHomogeneousSegmentHandlesNearFarBehindCameraOffscreenAndNonFinite)
    {
        const auto inside = Editor::clipHomogeneousSegment({-0.5, 0.25, 0.5, 2.0}, {0.5, -0.25, 1.5, 2.0});
        ASSERT_TRUE(inside.has_value());
        EXPECT_TRUE(inside->first.x == -0.5 && inside->second.z == 1.5);
        EXPECT_FALSE(Editor::clipHomogeneousSegment({0.0, 0.0, -1.0, -2.0}, {0.1, 0.1, -0.5, -1.0}).has_value() ||
                     Editor::clipHomogeneousSegment({3.0, 0.0, 0.5, 2.0}, {4.0, 0.0, 0.5, 2.0}).has_value() ||
                     Editor::clipHomogeneousSegment({0.0, 0.0, 2.5, 2.0}, {0.0, 0.0, 3.0, 2.0}).has_value());

        const auto acrossNear = Editor::clipHomogeneousSegment({0.0, 0.0, -1.0, -1.0}, {0.0, 0.0, 1.0, 3.0});
        ASSERT_TRUE(acrossNear.has_value() && acrossNear->first.w > 0.0 && acrossNear->second.w > 0.0);
        EXPECT_NEAR(acrossNear->first.z, 0.0, 1e-12);
        const auto acrossFar = Editor::clipHomogeneousSegment({0.0, 0.0, 0.5, 2.0}, {0.0, 0.0, 4.0, 2.0});
        ASSERT_TRUE(acrossFar.has_value()); EXPECT_NEAR(acrossFar->second.z, acrossFar->second.w, 1e-12);
        const auto acrossRight = Editor::clipHomogeneousSegment({0.0, 0.0, 0.5, 2.0}, {4.0, 0.0, 0.5, 2.0});
        ASSERT_TRUE(acrossRight.has_value()); EXPECT_NEAR(acrossRight->second.x, acrossRight->second.w, 1e-12);

        const double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
        EXPECT_FALSE(Editor::clipHomogeneousSegment({nan, 0.0, 0.5, 1.0}, {0.0, 0.0, 0.5, 1.0}).has_value() ||
                     Editor::clipHomogeneousSegment({0.0, 0.0, 0.5, 1.0}, {inf, 0.0, 0.5, 1.0}).has_value());
    }

    TEST(EditorSelectionOverlayTest, ProjectAabbOverlayMatchesViewportMappingAcrossDpiAndClipsBounds)
    {
        const Scene::Camera camera({0.0f, 0.0f, 6.0f});
        const App::ViewportRegion region{{100.0, 50.0}, {800.0, 600.0}, true, true};
        const Render::FrameExtent extent{800, 600};
        const Math::Aabb box{{-1.0f, -0.5f, -1.0f}, {1.0f, 1.5f, 1.0f}};

        EXPECT_TRUE(Editor::projectAabbOverlay(box, camera, {0, 600}, region).empty() &&
                    Editor::projectAabbOverlay(box, camera, extent, {{100.0, 50.0}, {0.0, 600.0}, true, true}).empty());

        const auto segments = Editor::projectAabbOverlay(box, camera, extent, region);
        ASSERT_EQ(segments.size(), 12u);
        float minY = float(region.origin.y + region.size.y), maxY = float(region.origin.y);
        for (const auto& s : segments)
            for (const auto& p : {s.start, s.end})
            {
                EXPECT_TRUE(std::isfinite(p.x) && std::isfinite(p.y));
                EXPECT_GE(p.x, region.origin.x - 1e-3f); EXPECT_LE(p.x, region.origin.x + region.size.x + 1e-3f);
                EXPECT_GE(p.y, region.origin.y - 1e-3f); EXPECT_LE(p.y, region.origin.y + region.size.y + 1e-3f);
                minY = std::min(minY, p.y); maxY = std::max(maxY, p.y);
            }
        const float centerY = float(region.origin.y + region.size.y * 0.5);
        EXPECT_GT(centerY - minY, maxY - centerY);

        for (float dpi : {1.5f, 2.0f})
        {
            const auto scaledSegs = Editor::projectAabbOverlay(box, camera, {uint32_t(extent.width * dpi), uint32_t(extent.height * dpi)}, region);
            ASSERT_EQ(scaledSegs.size(), segments.size());
            for (size_t i = 0; i < segments.size(); ++i)
            {
                EXPECT_NEAR(scaledSegs[i].start.x, segments[i].start.x, 1e-3f); EXPECT_NEAR(scaledSegs[i].start.y, segments[i].start.y, 1e-3f);
                EXPECT_NEAR(scaledSegs[i].end.x, segments[i].end.x, 1e-3f); EXPECT_NEAR(scaledSegs[i].end.y, segments[i].end.y, 1e-3f);
            }
        }
        const auto clipped = Editor::projectAabbOverlay({{-0.5f, -0.5f, 3.0f}, {0.5f, 0.5f, 9.0f}}, camera, extent, region);
        EXPECT_EQ(clipped.size(), 8u);
        for (const auto& s : clipped)
            for (const auto& p : {s.start, s.end})
                EXPECT_TRUE(p.x >= region.origin.x - 1e-3f && p.x <= region.origin.x + region.size.x + 1e-3f &&
                            p.y >= region.origin.y - 1e-3f && p.y <= region.origin.y + region.size.y + 1e-3f);

        EXPECT_TRUE(Editor::projectAabbOverlay({{-2.0f, -2.0f, 3.0f}, {2.0f, 2.0f, 9.0f}}, camera, extent, region).empty() &&
                    Editor::projectAabbOverlay({{-1.0f, -1.0f, 7.0f}, {1.0f, 1.0f, 10.0f}}, camera, extent, region).empty() &&
                    Editor::projectAabbOverlay({{50.0f, 0.0f, -2.0f}, {52.0f, 2.0f, 0.0f}}, camera, extent, region).empty());

        Scene::Scene emptyScene;
        const auto noModel = emptyScene.createEntity();
        EXPECT_TRUE(Editor::projectSelectionBox(emptyScene, {}, extent, region).empty() &&
                    Editor::projectSelectionBox(emptyScene, noModel, extent, region).empty());
    }

    TEST(EditorSelectionOverlayTest, MarqueeProjectsAabbsAcrossNearPlaneAndViewportEdges)
    {
        const Scene::Camera camera({}, {1, 0, 0, 0}, {glm::half_pi<float>(), 0.5f, 10});
        const auto matrices = camera.matrices({800, 800});
        const glm::dmat4 viewProjection = glm::dmat4(matrices.projection) * glm::dmat4(matrices.view);
        const App::ViewportRegion region{{100, 50}, {400, 400}, true, true};
        const Editor::OverlayRect center{{290, 240}, {310, 260}, {}, {}};
        EXPECT_TRUE(Editor::marqueeIntersectsAabb({{-10, -10, -3}, {10, 10, -2}}, viewProjection, region, center));
        EXPECT_TRUE(Editor::marqueeIntersectsAabb({{-0.2f, -0.2f, -1}, {0.2f, 0.2f, 1}}, viewProjection, region, center));
        EXPECT_FALSE(Editor::marqueeIntersectsAabb({{-0.1f, -0.1f, -0.3f}, {0.1f, 0.1f, -0.1f}},
                                                   viewProjection, region, center));
        EXPECT_FALSE(Editor::marqueeIntersectsAabb({{-1, -1, 1}, {1, 1, 2}}, viewProjection, region, center));
        EXPECT_FALSE(Editor::marqueeIntersectsAabb({{-1, -1, -12}, {1, 1, -11}}, viewProjection, region, center));
        const Math::Aabb right{{4, -0.5f, -5}, {6, 0.5f, -5}};
        const Editor::OverlayRect rightEdge{{495, 240}, {500, 260}, {}, {}};
        EXPECT_TRUE(Editor::marqueeIntersectsAabb(right, viewProjection, region, rightEdge));
        EXPECT_FALSE(Editor::marqueeIntersectsAabb(right, viewProjection, region, center));

        Scene::Scene scene;
        scene.setCamera(camera);
        const auto parent = scene.createEntity({}, Scene::Transform({3, 0, -5}), false);
        const auto child = scene.createEntity({}, Scene::Transform({-3, 0, 0}));
        ASSERT_TRUE(scene.setParent(child, parent));
        EXPECT_EQ(Editor::entitiesInMarquee(scene, {800, 800}, region, center), (std::vector{child}));
    }

    TEST(EditorGizmoTest, GroupFiltersSelectedAncestorsAndUsesPrimaryRotationForLocalAxes)
    {
        Scene::Scene scene;
        scene.setCamera(Scene::Camera({0, 0, 6}));
        const auto left = scene.createEntity({}, Scene::Transform({-2, 0, 0}));
        const auto right = scene.createEntity({}, Scene::Transform({2, 0, 0}));
        const auto rotation = glm::angleAxis(glm::half_pi<float>(), glm::vec3(0, 0, 1));
        const auto child = scene.createEntity({}, Scene::Transform({0, 1, 0}, rotation));
        ASSERT_TRUE(scene.setParent(child, left));
        const auto rootRotation = glm::angleAxis(0.65f, glm::normalize(glm::vec3(1, 2, 3)));
        const auto parentRotation = glm::angleAxis(0.42f, glm::normalize(glm::vec3(2, 1, 3)));
        const auto singular = scene.createEntity({}, Scene::Transform({}, rootRotation, {0, 1, 1}));
        const auto nestedParent = scene.createEntity({}, Scene::Transform({}, parentRotation));
        const auto blocked = scene.createEntity();
        ASSERT_TRUE(scene.setParent(nestedParent, singular));
        ASSERT_TRUE(scene.setParent(blocked, nestedParent));
        const auto hidden = scene.createEntity({}, Scene::Transform({123, 0, 0}), false);
        const auto tinyParent = scene.createEntity({}, Scene::Transform({}, {1, 0, 0, 0}, glm::vec3(0.001f)));
        const auto tinyChild = scene.createEntity();
        ASSERT_TRUE(scene.setParent(tinyChild, tinyParent));
        const std::array selection{child, right, blocked, hidden, left, tinyChild};
        EXPECT_EQ(Editor::filterTopLevelSelected(scene, selection), (std::vector{right, left, tinyChild}));

        const App::ViewportRegion region{{100, 50}, {800, 600}, true, true};
        const Render::FrameExtent extent{800, 600};
        for (const auto space : {Editor::GizmoSpace::World, Editor::GizmoSpace::Local})
        {
            const auto gizmo = Editor::projectGizmo(scene, selection, child, Editor::GizmoMode::Scale, extent,
                                                    region, 90.0f, space);
            ASSERT_TRUE(gizmo.visible);
            EXPECT_EQ(gizmo.origin, glm::vec3(0));
            const auto x = std::ranges::find_if(gizmo.segments, [](const auto& segment) {
                return segment.axis == Editor::GizmoAxis::X;
            });
            ASSERT_NE(x, gizmo.segments.end());
            const auto delta = x->segment.end - x->segment.start;
            if (space == Editor::GizmoSpace::World)
                EXPECT_GT(std::abs(delta.x), std::abs(delta.y));
            else
                EXPECT_GT(std::abs(delta.y), std::abs(delta.x));
        }
    }

    TEST(EditorGizmoTest, GroupTransformsReenterParentSpaceAndPreserveMirroredScale)
    {
        Scene::Scene scene;
        scene.setCamera(Scene::Camera({0, 0, 6}));
        const auto rotation = glm::angleAxis(glm::half_pi<float>(), glm::vec3(0, 0, 1));
        const auto parent = scene.createEntity({}, Scene::Transform({}, rotation, {2, 3, 1}));
        const auto child = scene.createEntity({}, Scene::Transform({0, -1, 0}, {1, 0, 0, 0}, {1, -1, 1}));
        ASSERT_TRUE(scene.setParent(child, parent));
        const auto other = scene.createEntity({}, Scene::Transform({1, 0, 0}));
        const std::array selection{child, other};
        const App::ViewportRegion region{{0, 0}, {800, 600}, true, true};
        const Render::FrameExtent extent{800, 600};

        const auto translate = Editor::beginSelectionGizmoDrag(scene, selection, child, Editor::GizmoMode::Translate,
            Editor::GizmoAxis::Y, extent, region, {550, 300}, Editor::GizmoSpace::World);
        ASSERT_TRUE(translate.active);
        auto pivot = translate.startTransform;
        pivot.setPosition(pivot.position() + glm::vec3(0, 2, 0));
        const auto translated = Editor::groupGizmoTransforms(translate, pivot);
        ASSERT_EQ(translated.size(), 2u);
        EXPECT_EQ(translated[0].first, child);
        EXPECT_NEAR(translated[0].second.position().x, 1.0f, 1e-5f);
        EXPECT_NEAR(translated[0].second.position().y, -1.0f, 1e-5f);
        EXPECT_NEAR(translated[1].second.position().y, 2.0f, 1e-5f);

        const auto scale = Editor::beginSelectionGizmoDrag(scene, selection, child, Editor::GizmoMode::Scale,
            Editor::GizmoAxis::X, extent, region, {650, 300}, Editor::GizmoSpace::World);
        ASSERT_TRUE(scale.active);
        pivot = scale.startTransform;
        pivot.setScale({2, 1, 1});
        const auto scaled = Editor::groupGizmoTransforms(scale, pivot);
        ASSERT_EQ(scaled.size(), 2u);
        EXPECT_NEAR(scaled[0].second.position().y, -4.0f / 3.0f, 1e-5f);
        EXPECT_NEAR(scaled[0].second.scale().y, -2.0f, 1e-5f);
        EXPECT_NEAR(scaled[1].second.position().x, 0.0f, 1e-5f);
        EXPECT_NEAR(scaled[1].second.scale().x, 2.0f, 1e-5f);
    }

    TEST(EditorGizmoTest, ViewDepthConstantScreenScaleAndViewportAlignment)
    {
        Scene::Scene scene;
        auto camera = scene.camera();
        camera.setPosition({0.0f, 0.0f, 5.0f}); camera.setRotation({1.0f, 0.0f, 0.0f, 0.0f});
        camera.setPerspective({glm::radians(60.0f), 0.1f, 100.0f});
        scene.setCamera(camera);

        const auto entityId = scene.createEntity(nullptr, Scene::Transform{}, true, "EmptyPivot");
        const Render::FrameExtent extent{800, 600};
        const App::ViewportRegion region{{100.0, 50.0}, {800.0, 600.0}, true, true};
        const auto yAxisLength = [](const Editor::ProjectedGizmo& gizmo) {
            for (const auto& item : gizmo.segments)
                if (item.axis == Editor::GizmoAxis::Y) return glm::length(item.segment.end - item.segment.start);
            return 0.0f;
        };

        const auto centerGizmo = Editor::projectGizmo(scene, entityId, Editor::GizmoMode::Translate, extent, region, 90.0f);
        ASSERT_TRUE(centerGizmo.visible && centerGizmo.segments.size() == 9u);
        EXPECT_NEAR(yAxisLength(centerGizmo), 90.0f, 1e-2f);

        const auto aabbSegs = Editor::projectAabbOverlay({{-1.0f, -1.0f, -1.0f}, {1.0f, 1.0f, 1.0f}}, camera, extent, region);
        ASSERT_EQ(aabbSegs.size(), 12u);
        glm::vec2 aabbCenter(0.0f);
        for (const auto& s : aabbSegs) aabbCenter += s.start + s.end;
        aabbCenter /= float(aabbSegs.size() * 2);
        EXPECT_NEAR(centerGizmo.segments.front().segment.start.x, aabbCenter.x, 1e-3f);
        EXPECT_NEAR(centerGizmo.segments.front().segment.start.y, aabbCenter.y, 1e-3f);

        ASSERT_TRUE(scene.setTransform(entityId, Scene::Transform({2.0f, 0.0f, 0.0f})));
        const auto edgeGizmo = Editor::projectGizmo(scene, entityId, Editor::GizmoMode::Translate, extent, region, 90.0f);
        ASSERT_TRUE(edgeGizmo.visible);
        EXPECT_NEAR(edgeGizmo.worldLength, centerGizmo.worldLength, 1e-4f);
        EXPECT_NEAR(yAxisLength(edgeGizmo), 90.0f, 1e-2f);

        ASSERT_TRUE(scene.setTransform(entityId, Scene::Transform{}));
        camera.setPosition({0.0f, 0.0f, 15.0f}); scene.setCamera(camera);
        const auto farGizmo = Editor::projectGizmo(scene, entityId, Editor::GizmoMode::Translate, extent, region, 90.0f);
        ASSERT_TRUE(farGizmo.visible);
        EXPECT_NEAR(farGizmo.worldLength, centerGizmo.worldLength * 3.0f, 1e-3f);
        EXPECT_NEAR(yAxisLength(farGizmo), 90.0f, 1e-2f);

        const auto wideGizmo = Editor::projectGizmo(scene, entityId, Editor::GizmoMode::Translate, {2400, 1200},
                                                    {{100.0, 50.0}, {1200.0, 600.0}, true, true}, 90.0f);
        ASSERT_TRUE(wideGizmo.visible);
        EXPECT_NEAR(yAxisLength(wideGizmo), 90.0f, 1e-2f);
        EXPECT_NEAR(wideGizmo.segments.front().segment.start.x, 700.0f, 1e-2f);
        EXPECT_NEAR(wideGizmo.segments.front().segment.start.y, 350.0f, 1e-2f);
    }

    TEST(EditorGizmoTest, ClippingBehindNearPlaneAndHiddenEntitySafety)
    {
        Scene::Scene scene;
        auto camera = scene.camera();
        camera.setPosition({0.0f, 0.0f, 5.0f}); camera.setRotation({1.0f, 0.0f, 0.0f, 0.0f});
        camera.setPerspective({glm::radians(60.0f), 0.5f, 50.0f});
        scene.setCamera(camera);

        const Render::FrameExtent extent{800, 600};
        const App::ViewportRegion region{{20.0, 10.0}, {800.0, 600.0}, true, true};
        const auto id = scene.createEntity(nullptr, Scene::Transform{}, true, "Target");
        EXPECT_FALSE(Editor::projectGizmo(scene, {}, Editor::GizmoMode::Translate, extent, region).visible ||
                     Editor::projectGizmo(scene, id, Editor::GizmoMode::Translate, {0, 600}, region).visible ||
                     Editor::projectGizmo(scene, id, Editor::GizmoMode::Translate, extent, {{0.0, 0.0}, {0.0, 100.0}}).visible);

        ASSERT_TRUE(scene.setVisible(id, false));
        EXPECT_FALSE(Editor::projectGizmo(scene, id, Editor::GizmoMode::Translate, extent, region).visible);
        ASSERT_TRUE(scene.setVisible(id, true));

        ASSERT_TRUE(scene.setTransform(id, Scene::Transform({0.0f, 0.0f, 4.7f})));
        const auto behindNear = Editor::projectGizmo(scene, id, Editor::GizmoMode::Rotate, extent, region);
        EXPECT_TRUE(!behindNear.visible && behindNear.segments.empty());

        ASSERT_TRUE(scene.setTransform(id, Scene::Transform({0.0f, 0.0f, 8.0f})));
        EXPECT_FALSE(Editor::projectGizmo(scene, id, Editor::GizmoMode::Translate, extent, region).visible);

        ASSERT_TRUE(scene.setTransform(id, Scene::Transform({0.0f, 0.0f, 4.45f})));
        const auto acrossNear = Editor::projectGizmo(scene, id, Editor::GizmoMode::Rotate, extent, region, 300.0f);
        ASSERT_TRUE(acrossNear.visible && !acrossNear.segments.empty());
        for (const auto& item : acrossNear.segments)
            for (const auto& p : {item.segment.start, item.segment.end})
                EXPECT_TRUE(std::isfinite(p.x) && std::isfinite(p.y) && p.x >= region.origin.x - 1e-2f &&
                            p.x <= region.origin.x + region.size.x + 1e-2f && p.y >= region.origin.y - 1e-2f &&
                            p.y <= region.origin.y + region.size.y + 1e-2f);
    }

    TEST(EditorGizmoTest, ModeAxesOrientationAndPickGizmoAxisPriority)
    {
        Scene::Scene scene;
        auto camera = scene.camera();
        camera.setPosition({0.0f, 0.0f, 5.0f}); camera.setRotation({1.0f, 0.0f, 0.0f, 0.0f});
        scene.setCamera(camera);

        const Render::FrameExtent extent{800, 600};
        const App::ViewportRegion region{{0.0, 0.0}, {800.0, 600.0}, true, true};
        const auto id = scene.createEntity(nullptr, Scene::Transform{}, true, "OrientationTarget");
        const auto translateBefore = Editor::projectGizmo(scene, id, Editor::GizmoMode::Translate, extent, region);
        const auto rotateBefore = Editor::projectGizmo(scene, id, Editor::GizmoMode::Rotate, extent, region);
        const auto scaleBefore = Editor::projectGizmo(scene, id, Editor::GizmoMode::Scale, extent, region);

        ASSERT_TRUE(scene.setTransform(id, Scene::Transform({0, 0, 0}, glm::angleAxis(glm::radians(90.0f), glm::vec3(0, 0, 1)))));
        const auto translateAfter = Editor::projectGizmo(scene, id, Editor::GizmoMode::Translate, extent, region);
        const auto rotateAfter = Editor::projectGizmo(scene, id, Editor::GizmoMode::Rotate, extent, region);
        const auto scaleAfter = Editor::projectGizmo(scene, id, Editor::GizmoMode::Scale, extent, region);

        ASSERT_EQ(translateBefore.segments.size(), translateAfter.segments.size());
        for (size_t i = 0; i < translateBefore.segments.size(); ++i)
        {
            EXPECT_NEAR(translateBefore.segments[i].segment.end.x, translateAfter.segments[i].segment.end.x, 1e-4f);
            EXPECT_NEAR(translateBefore.segments[i].segment.end.y, translateAfter.segments[i].segment.end.y, 1e-4f);
        }
        ASSERT_EQ(rotateBefore.segments.size(), rotateAfter.segments.size());
        EXPECT_NEAR(rotateBefore.segments.front().segment.start.x, rotateAfter.segments.front().segment.start.x, 1e-4f);

        const auto axisStemEnd = [](const Editor::ProjectedGizmo& gizmo, Editor::GizmoAxis axis) {
            for (const auto& item : gizmo.segments)
                if (item.axis == axis) return item.segment.end;
            return glm::vec2{};
        };
        const glm::vec2 beforeYEnd = axisStemEnd(scaleBefore, Editor::GizmoAxis::Y), afterXEnd = axisStemEnd(scaleAfter, Editor::GizmoAxis::X);
        EXPECT_NEAR(afterXEnd.x, beforeYEnd.x, 1e-2f);
        EXPECT_NEAR(afterXEnd.y, beforeYEnd.y, 1e-2f);

        const glm::vec2 xTip = axisStemEnd(translateBefore, Editor::GizmoAxis::X);
        const glm::vec2 yMid = (translateBefore.segments[3].segment.start + axisStemEnd(translateBefore, Editor::GizmoAxis::Y)) * 0.5f;
        EXPECT_EQ(Editor::pickGizmoAxis(xTip, translateBefore, 8.0f), Editor::GizmoAxis::X);
        EXPECT_EQ(Editor::pickGizmoAxis(yMid + glm::vec2(7.5f, 0.0f), translateBefore, 8.0f), Editor::GizmoAxis::Y);
        EXPECT_EQ(Editor::pickGizmoAxis(yMid + glm::vec2(8.5f, 0.0f), translateBefore, 8.0f), Editor::GizmoAxis::None);
        EXPECT_EQ(Editor::pickGizmoAxis(translateBefore.segments.front().segment.start, translateBefore, 8.0f), Editor::GizmoAxis::X);

        Editor::ProjectedGizmo synthetic; synthetic.visible = true;
        synthetic.segments = {{Editor::GizmoAxis::Z, {{100, 100}, {150, 100}}}, {Editor::GizmoAxis::Y, {{100, 100}, {100, 150}}}};
        EXPECT_EQ(Editor::pickGizmoAxis({100.0f, 100.0f}, synthetic, 8.0f), Editor::GizmoAxis::Y);
        EXPECT_EQ(Editor::pickGizmoAxis({130.0f, 103.0f}, synthetic, 8.0f), Editor::GizmoAxis::Z);

        glm::vec2 zRingPoint{};
        int zCount = 0;
        for (const auto& item : rotateBefore.segments)
            if (item.axis == Editor::GizmoAxis::Z && zCount++ == 6) { zRingPoint = (item.segment.start + item.segment.end) * 0.5f; break; }
        EXPECT_EQ(Editor::pickGizmoAxis(zRingPoint, rotateBefore, 8.0f), Editor::GizmoAxis::Z);
        EXPECT_EQ(Editor::pickGizmoAxis({std::numeric_limits<float>::quiet_NaN(), 0.0f}, rotateBefore, 8.0f), Editor::GizmoAxis::None);
    }

    TEST(EditorGizmoTest, TranslateRotateAndScaleSolversWithDegenerateGuards)
    {
        const Render::FrameExtent extent{800, 600};
        const App::ViewportRegion region{{100.0, 50.0}, {800.0, 600.0}};
        const auto isFiniteTransform = [](const Scene::Transform& t) {
            return std::isfinite(t.position().x) && std::isfinite(t.position().y) && std::isfinite(t.position().z) &&
                   std::isfinite(t.rotation().w) && std::isfinite(t.rotation().x) && std::isfinite(t.rotation().y) &&
                   std::isfinite(t.rotation().z) && std::isfinite(t.scale().x) && std::isfinite(t.scale().y) &&
                   std::isfinite(t.scale().z);
        };
        const auto axisTip = [](const Editor::ProjectedGizmo& gizmo, Editor::GizmoAxis axis) -> glm::vec2 {
            for (const auto& seg : gizmo.segments)
                if (seg.axis == axis)
                    return seg.segment.end;
            return {};
        };

        // 1. Translate：三轴独立平移、跨出视口外推及视线平行退化保护。
        {
            Scene::Scene scene;
            scene.setCamera(Scene::Camera({2.5f, 2.0f, 6.0f}));
            const auto id = scene.createEntity(
                nullptr, Scene::Transform({0.0f, 0.0f, 0.0f}, glm::quat(1.0f, 0.0f, 0.0f, 0.0f), {1.0f, 2.0f, 3.0f}),
                true, "GizmoTarget");
            const auto* entity = scene.find(id);
            ASSERT_NE(entity, nullptr);
            const auto gizmo = Editor::projectGizmo(scene, id, Editor::GizmoMode::Translate, extent, region);
            ASSERT_TRUE(gizmo.visible);

            for (const auto [axis, comp] : std::array<std::pair<Editor::GizmoAxis, int>, 3>{
                     {{Editor::GizmoAxis::X, 0}, {Editor::GizmoAxis::Y, 1}, {Editor::GizmoAxis::Z, 2}}})
            {
                const glm::vec2 startPos = axisTip(gizmo, axis);
                const glm::vec2 endPos = startPos + (startPos - gizmo.segments.front().segment.start);
                auto drag = Editor::beginGizmoDrag(id, Editor::GizmoMode::Translate, axis, entity->transform,
                                                   scene.camera(), extent, region, startPos);
                ASSERT_TRUE(drag.active);
                const auto updated = Editor::updateGizmoDrag(drag, scene.camera(), extent, region, endPos);
                EXPECT_TRUE(isFiniteTransform(updated));
                EXPECT_GT(updated.position()[comp], 0.1f);
                EXPECT_NEAR(updated.position()[(comp + 1) % 3], 0.0f, 1e-4f);
                EXPECT_NEAR(updated.position()[(comp + 2) % 3], 0.0f, 1e-4f);
                EXPECT_EQ(updated.rotation(), entity->transform.rotation());
                EXPECT_EQ(updated.scale(), entity->transform.scale());
            }

            const glm::vec2 xStart = axisTip(gizmo, Editor::GizmoAxis::X);
            auto outDrag = Editor::beginGizmoDrag(id, Editor::GizmoMode::Translate, Editor::GizmoAxis::X,
                                                  entity->transform, scene.camera(), extent, region, xStart);
            ASSERT_TRUE(outDrag.active);
            const auto outUpdated =
                Editor::updateGizmoDrag(outDrag, scene.camera(), extent, region, glm::vec2(1200.0f, xStart.y));
            EXPECT_TRUE(isFiniteTransform(outUpdated));
            EXPECT_GT(outUpdated.position().x, 1.0f);

            Scene::Camera parallelCam({0.0f, 0.0f, 6.0f});
            const glm::vec2 centerCursor(region.origin.x + region.size.x * 0.5,
                                         region.origin.y + region.size.y * 0.5);
            auto parallelDrag =
                Editor::beginGizmoDrag(id, Editor::GizmoMode::Translate, Editor::GizmoAxis::Z, entity->transform,
                                       parallelCam, extent, region, centerCursor);
            ASSERT_TRUE(parallelDrag.active);
            const auto parallelResult =
                Editor::updateGizmoDrag(parallelDrag, parallelCam, extent, region, centerCursor + glm::vec2(5.0f, 0.0f));
            EXPECT_TRUE(isFiniteTransform(parallelResult));
            EXPECT_EQ(parallelResult.position(), entity->transform.position());
        }

        // 2. Rotate：平面环转角与掠射切线锁定不跳变。
        {
            Scene::Scene scene;
            scene.setCamera(Scene::Camera({0.0f, 0.0f, 6.0f}));
            const auto id = scene.createEntity(nullptr, Scene::Transform{}, true, "RotateTarget");
            const auto* entity = scene.find(id);
            ASSERT_NE(entity, nullptr);
            const auto gizmo = Editor::projectGizmo(scene, id, Editor::GizmoMode::Rotate, extent, region);
            ASSERT_TRUE(gizmo.visible);

            const glm::dmat4 vp =
                glm::dmat4(scene.camera().matrices(extent).projection) * glm::dmat4(scene.camera().matrices(extent).view);
            auto projectWorldPoint = [&](const glm::dvec3& p) -> glm::vec2 {
                const glm::dvec4 c = vp * glm::dvec4(p, 1.0);
                return {region.origin.x + (c.x / c.w + 1.0) * 0.5 * region.size.x,
                        region.origin.y + (c.y / c.w + 1.0) * 0.5 * region.size.y};
            };
            auto planarDrag = Editor::beginGizmoDrag(id, Editor::GizmoMode::Rotate, Editor::GizmoAxis::Z,
                                                     entity->transform, scene.camera(), extent, region,
                                                     projectWorldPoint({gizmo.worldLength, 0.0, 0.0}));
            ASSERT_TRUE(planarDrag.active && planarDrag.planarMode);
            const auto rotated90 = Editor::updateGizmoDrag(planarDrag, scene.camera(), extent, region,
                                                           projectWorldPoint({0.0, gizmo.worldLength, 0.0}));
            EXPECT_TRUE(isFiniteTransform(rotated90));
            const glm::vec3 xAfter = rotated90.rotation() * glm::vec3(1.0f, 0.0f, 0.0f);
            EXPECT_NEAR(xAfter.x, 0.0f, 1e-2f);
            EXPECT_NEAR(xAfter.y, 1.0f, 1e-2f);
            EXPECT_NEAR(xAfter.z, 0.0f, 1e-2f);

            const glm::vec2 ringCenter = projectWorldPoint({0.0, 0.0, 0.0});
            auto grazingDrag = Editor::beginGizmoDrag(id, Editor::GizmoMode::Rotate, Editor::GizmoAxis::Y,
                                                      entity->transform, scene.camera(), extent, region, ringCenter);
            ASSERT_TRUE(grazingDrag.active && !grazingDrag.planarMode);
            const glm::vec2 tangentPx(grazingDrag.startScreenTangent);
            const auto step1 = Editor::updateGizmoDrag(grazingDrag, scene.camera(), extent, region,
                                                       ringCenter + tangentPx * 45.0f + glm::vec2(0.0f, 200.0f));
            const auto step2 = Editor::updateGizmoDrag(grazingDrag, scene.camera(), extent, region,
                                                       ringCenter + tangentPx * 46.0f + glm::vec2(0.0f, 200.0f));
            EXPECT_TRUE(isFiniteTransform(step1) && isFiniteTransform(step2) && !grazingDrag.planarMode);
            const glm::vec3 z1 = step1.rotation() * glm::vec3(0.0f, 0.0f, 1.0f);
            const glm::vec3 z2 = step2.rotation() * glm::vec3(0.0f, 0.0f, 1.0f);
            EXPECT_GT(z1.x, 0.2f);
            EXPECT_NEAR(glm::length(z2 - z1), 1.0f / 90.0f, 0.02f);
        }

        // 3. Scale：旋转局部轴缩放与零初始分量加性恢复。
        {
            Scene::Scene scene;
            scene.setCamera(Scene::Camera({2.0f, 2.0f, 6.0f}));
            const auto id = scene.createEntity(
                nullptr,
                Scene::Transform({0.0f, 0.0f, 0.0f}, glm::angleAxis(glm::half_pi<float>(), glm::vec3(0.0f, 1.0f, 0.0f)),
                                 {0.0f, 2.0f, 1.0f}),
                true, "ScaleTarget");
            const auto* entity = scene.find(id);
            ASSERT_NE(entity, nullptr);
            const auto gizmo = Editor::projectGizmo(scene, id, Editor::GizmoMode::Scale, extent, region);
            ASSERT_TRUE(gizmo.visible);

            auto zeroScaleDrag = Editor::beginGizmoDrag(id, Editor::GizmoMode::Scale, Editor::GizmoAxis::X,
                                                        entity->transform, scene.camera(), extent, region,
                                                        gizmo.segments[0].segment.start);
            ASSERT_TRUE(zeroScaleDrag.active);
            const auto zeroRecovered = Editor::updateGizmoDrag(zeroScaleDrag, scene.camera(), extent, region,
                                                               gizmo.segments[0].segment.end);
            EXPECT_TRUE(isFiniteTransform(zeroRecovered));
            EXPECT_GT(zeroRecovered.scale().x, 0.5f);
            EXPECT_FLOAT_EQ(zeroRecovered.scale().y, 2.0f);
            EXPECT_FLOAT_EQ(zeroRecovered.scale().z, 1.0f);
            EXPECT_EQ(zeroRecovered.position(), entity->transform.position());
            EXPECT_EQ(zeroRecovered.rotation(), entity->transform.rotation());
        }
    }

    TEST(EditorGizmoTest, SnapQuantizesRelativeTranslationAndScaleAcrossSpaces)
    {
        const Render::FrameExtent extent{800, 600};
        const App::ViewportRegion region{{100, 50}, {800, 600}, true, true};
        const Scene::Camera camera({0, 0, 6});
        const auto matrices = camera.matrices(extent);
        const auto project = [&](glm::vec3 point) {
            const auto clip = matrices.projection * matrices.view * glm::vec4(point, 1);
            return glm::vec2(region.origin.x + (clip.x / clip.w + 1) * 0.5 * region.size.x,
                             region.origin.y + (clip.y / clip.w + 1) * 0.5 * region.size.y);
        };
        Scene::Scene scene;
        const auto id = scene.createEntity();
        const Scene::Transform start({0.13f, -0.19f, 0}, glm::angleAxis(glm::half_pi<float>(), glm::vec3(0, 0, 1)),
                                     {-2, 2, 1});
        const Editor::GizmoSnapSettings enabled{true, 0.5f, 15, 0.25f};
        auto disabled = enabled;
        disabled.enabled = false;
        for (const auto space : {Editor::GizmoSpace::World, Editor::GizmoSpace::Local})
        {
            const glm::vec3 axis = space == Editor::GizmoSpace::World ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
            const auto pointerOrigin = start.position() + axis * 0.2f;
            auto drag = Editor::beginGizmoDrag(id, Editor::GizmoMode::Translate, Editor::GizmoAxis::X, start, camera,
                                               extent, region, project(pointerOrigin), 90, {}, glm::dmat4(1), space);
            ASSERT_TRUE(drag.active && drag.hasAxisReference);
            const auto delta = [&](float distance, const Editor::GizmoSnapSettings& settings, bool ctrl) {
                const auto value = Editor::updateGizmoDrag(drag, camera, extent, region,
                    project(pointerOrigin + axis * distance), settings, ctrl);
                return glm::dot(value.position() - start.position(), axis);
            };
            EXPECT_NEAR(delta(0.66f, enabled, false), 0.5f, 1e-5f);
            EXPECT_NEAR(delta(0.66f, enabled, true), 0.66f, 1e-5f);
            EXPECT_NEAR(delta(-0.66f, disabled, true), -0.5f, 1e-5f);
            EXPECT_FLOAT_EQ(delta(0.12f, enabled, false), 0.0f);

            const auto scalePointer = start.position() + glm::vec3(0, 0.2f, 0);
            auto scaleDrag = Editor::beginGizmoDrag(id, Editor::GizmoMode::Scale, Editor::GizmoAxis::X, start, camera,
                extent, region, project(scalePointer), 90, {}, glm::dmat4(1), space);
            ASSERT_TRUE(scaleDrag.active && scaleDrag.hasAxisReference);
            const auto scaleEnd = project(scalePointer + glm::vec3(0, scaleDrag.startWorldLength * 0.36f, 0));
            EXPECT_NEAR(Editor::updateGizmoDrag(scaleDrag, camera, extent, region, scaleEnd, enabled).scale().x,
                        -2.5f, 1e-5f);
            EXPECT_NEAR(Editor::updateGizmoDrag(scaleDrag, camera, extent, region, scaleEnd, enabled, true).scale().x,
                        -2.72f, 1e-5f);
            const auto pastZero = project(scalePointer - glm::vec3(0, scaleDrag.startWorldLength * 2, 0));
            auto invalid = enabled;
            invalid.scaleStep = std::numeric_limits<float>::quiet_NaN();
            const auto clamped = Editor::updateGizmoDrag(scaleDrag, camera, extent, region, pastZero, invalid);
            EXPECT_FLOAT_EQ(clamped.scale().x, -0.001f);

            auto zero = start;
            zero.setScale({0, 2, 1});
            auto zeroDrag = Editor::beginGizmoDrag(id, Editor::GizmoMode::Scale, Editor::GizmoAxis::X, zero, camera,
                extent, region, project(scalePointer), 90, {}, glm::dmat4(1), space);
            ASSERT_TRUE(zeroDrag.active);
            const auto belowHalfStep = project(scalePointer + glm::vec3(0, zeroDrag.startWorldLength * 0.1f, 0));
            EXPECT_EQ(Editor::updateGizmoDrag(zeroDrag, camera, extent, region, belowHalfStep, enabled).scale(),
                      zero.scale());
            EXPECT_FLOAT_EQ(Editor::updateGizmoDrag(zeroDrag, camera, extent, region, scaleEnd, enabled).scale().x,
                            0.25f);
        }
    }

    TEST(EditorGizmoTest, SnapQuantizesAxisAndViewRotationWhileTrackballStaysContinuous)
    {
        const Render::FrameExtent extent{800, 600};
        const App::ViewportRegion region{{100, 50}, {800, 600}, true, true};
        const Scene::Camera camera({0, 0, 6});
        const glm::vec2 center(500, 350), startCursor = center + glm::vec2(64, 0);
        const float angle = glm::radians(23.0f);
        const auto end = center + glm::vec2(std::cos(angle), -std::sin(angle)) * 64.0f;
        const Editor::GizmoSnapSettings snap{true};
        Scene::Scene scene;
        const auto id = scene.createEntity();
        using Axis = Editor::GizmoAxis;
        using Space = Editor::GizmoSpace;
        for (const auto [axis, space] : {std::pair{Axis::Z, Space::World}, std::pair{Axis::View, Space::World},
                                        std::pair{Axis::X, Space::Local}})
        {
            const auto initial = space == Space::Local ? glm::angleAxis(-glm::half_pi<float>(), glm::vec3(0, 1, 0))
                                                       : glm::quat(1, 0, 0, 0);
            auto drag = Editor::beginGizmoDrag(id, Editor::GizmoMode::Rotate, axis, Scene::Transform({}, initial),
                camera, extent, region, startCursor, 90, {}, glm::dmat4(1), space);
            ASSERT_TRUE(drag.active && drag.planarMode);
            const auto snapped = Editor::updateGizmoDrag(drag, camera, extent, region, end, snap);
            const auto continuous = Editor::updateGizmoDrag(drag, camera, extent, region, end, snap, true);
            const auto expected = [&](float radians) { return glm::angleAxis(radians, glm::vec3(0, 0, 1)) * initial; };
            EXPECT_NEAR(std::abs(glm::dot(snapped.rotation(), expected(glm::radians(30.0f)))), 1.0f, 1e-6f);
            EXPECT_NEAR(std::abs(glm::dot(continuous.rotation(), expected(angle))), 1.0f, 1e-6f);
            EXPECT_EQ(Editor::updateGizmoDrag(drag, camera, extent, region, startCursor, snap).rotation(),
                      drag.startTransform.rotation());
        }
        auto trackball = Editor::beginGizmoDrag(id, Editor::GizmoMode::Rotate, Axis::Trackball, Scene::Transform{},
                                               camera, extent, region, center);
        ASSERT_TRUE(trackball.active);
        const auto trackballCursor = center + glm::vec2(19, 7);
        const auto continuous = Editor::updateGizmoDrag(trackball, camera, extent, region, trackballCursor);
        EXPECT_NE(continuous.rotation(), trackball.startTransform.rotation());
        EXPECT_EQ(Editor::updateGizmoDrag(trackball, camera, extent, region, trackballCursor, snap).rotation(),
                  continuous.rotation());
    }

    TEST(EditorGizmoTest, SnapAppliesOneQuantizedRotationAndScaleToGroupPivot)
    {
        Scene::Scene scene;
        scene.setCamera(Scene::Camera({0, 0, 6}));
        const auto left = scene.createEntity({}, Scene::Transform({-2, 0, 0}));
        const auto right = scene.createEntity({}, Scene::Transform({2, 0, 0}));
        const std::array selection{left, right};
        const Render::FrameExtent extent{800, 600};
        const App::ViewportRegion region{{100, 50}, {800, 600}, true, true};
        const glm::vec2 center(500, 350), start = center + glm::vec2(64, 0);
        const Editor::GizmoSnapSettings snap{true, 0.5f, 15, 0.25f};

        auto rotate = Editor::beginSelectionGizmoDrag(scene, selection, right, Editor::GizmoMode::Rotate,
            Editor::GizmoAxis::Z, extent, region, start, Editor::GizmoSpace::World);
        ASSERT_TRUE(rotate.active && rotate.planarMode);
        const auto angle = glm::radians(23.0f);
        const auto end = center + glm::vec2(std::cos(angle), -std::sin(angle)) * 64.0f;
        const auto pivotRotation = Editor::updateGizmoDrag(rotate, scene.camera(), extent, region, end, snap);
        const auto rotated = Editor::groupGizmoTransforms(rotate, pivotRotation);
        ASSERT_EQ(rotated.size(), 2u);
        EXPECT_NEAR(rotated[0].second.position().y, -1.0f, 1e-5f);
        EXPECT_NEAR(rotated[1].second.position().y, 1.0f, 1e-5f);
        EXPECT_EQ(rotated[0].second.rotation(), rotated[1].second.rotation());

        auto scale = Editor::beginSelectionGizmoDrag(scene, selection, right, Editor::GizmoMode::Scale,
            Editor::GizmoAxis::X, extent, region, start, Editor::GizmoSpace::Local);
        ASSERT_TRUE(scale.active && scale.hasAxisReference);
        const auto pivotScale = Editor::updateGizmoDrag(scale, scene.camera(), extent, region,
                                                        start + glm::vec2(32.4f, 0), snap);
        const auto scaled = Editor::groupGizmoTransforms(scale, pivotScale);
        ASSERT_EQ(scaled.size(), 2u);
        EXPECT_FLOAT_EQ(scaled[0].second.position().x, -2.5f);
        EXPECT_FLOAT_EQ(scaled[1].second.position().x, 2.5f);
        EXPECT_EQ(scaled[0].second.scale(), glm::vec3(1.25f, 1, 1));
        EXPECT_EQ(scaled[1].second.scale(), glm::vec3(1.25f, 1, 1));
    }

    TEST(ViewportDebugLinesCpuTest, GeneratesGridAndLightGizmoSegmentsWithoutImGui)
    {
        Scene::Scene scene;
        Editor::ViewportDebugOptions opts{false, false, false, false, false};
        EXPECT_TRUE(Editor::buildViewportDebugLines(scene, {}, opts).empty());

        opts.showGrid = true;
        const auto gridLines = Editor::buildViewportDebugLines(scene, {}, opts);
        ASSERT_EQ(gridLines.size(), 42u);
        EXPECT_NEAR(gridLines[20].start.z, 0.0f, 1e-5f);
        EXPECT_GT(gridLines[20].color.r, gridLines[20].color.b);  // X 主轴为红色
        EXPECT_GT(gridLines[21].color.b, gridLines[21].color.r);  // Z 主轴为蓝色

        opts.showLightGizmos = true;
        const auto withDirOnly = Editor::buildViewportDebugLines(scene, {}, opts);
        EXPECT_EQ(withDirOnly.size(), 42u + 3u);

        Render::Lighting custom;
        Render::LocalLight point;
        point.type = Render::LocalLightType::Point;
        point.position = {2.0f, 3.0f, -1.0f};
        point.color = {0.8f, 0.2f, 0.1f};
        Render::LocalLight spot;
        spot.type = Render::LocalLightType::Spot;
        spot.position = {-2.0f, 4.0f, 1.0f};
        spot.direction = {0.0f, -1.0f, 0.0f};
        spot.range = 2.0f;
        spot.outerConeAngle = 0.5f;
        Render::LocalLight disabledPoint = point;
        disabledPoint.enabled = false;
        custom.localLights = {point, spot, disabledPoint};
        scene.setLighting(custom);

        const auto allLines = Editor::buildViewportDebugLines(scene, {}, opts);
        // 42 网格 + 3 方向光 + 36 点光 + 21 聚光 + 36 禁用点光 = 138
        EXPECT_EQ(allLines.size(), 138u);
        // 第一个点光环顶点距离点光源中心应恰好等于 0.35f。
        EXPECT_NEAR(glm::distance(allLines[45].start, point.position), 0.35f, 1e-4f);
        // 禁用点光使用低亮度灰标记。
        EXPECT_FLOAT_EQ(allLines.back().alpha, 0.45f);
    }

    TEST(ViewportDebugLinesCpuTest, ShadowBoundsUseActualClipVolumesAndRespectIndependentToggles)
    {
        Scene::Scene scene;
        Render::Lighting lighting;
        Render::LocalLight point;
        point.castShadow = true;
        Render::LocalLight spot = point;
        spot.type = Render::LocalLightType::Spot;
        spot.position = {0, 4, 0};
        spot.range = 6.0f;
        auto disabled = spot;
        disabled.enabled = false;
        auto unshadowed = spot;
        unshadowed.castShadow = false;
        lighting.localLights = {point, disabled, unshadowed};
        for (uint32_t index = 0; index <= Render::MAX_SPOT_SHADOWS; ++index)
        {
            spot.position.x = static_cast<float>(index);
            lighting.localLights.push_back(spot);
        }
        scene.setLighting(lighting);

        Render::ShadowSettings settings;
        settings.enabled = true;
        const auto fixed = Render::makeShadowFrame(settings, lighting.direction);
        ASSERT_TRUE(fixed);
        EXPECT_FALSE(Editor::ViewportDebugOptions{}.showShadowBounds);
        Editor::ViewportDebugOptions options{false, false, false, false, false};
        EXPECT_TRUE(Editor::buildViewportDebugLines(scene, {}, options, fixed).empty());
        options.showShadowBounds = true;

        const auto spotsOnly = Editor::buildViewportDebugLines(scene, {}, options);
        constexpr size_t edges = 12;
        ASSERT_EQ(spotsOnly.size(), edges * Render::MAX_SPOT_SHADOWS);
        const auto checkCorners = [](std::span<const Render::DebugLine> lines, const glm::mat4& vp) {
            for (const auto& line : lines)
            {
                EXPECT_GT(glm::distance(line.start, line.end), 0.0f);
                for (const auto& endpoint : {line.start, line.end})
                {
                    EXPECT_TRUE(std::isfinite(endpoint.x) && std::isfinite(endpoint.y) && std::isfinite(endpoint.z));
                    const glm::vec4 clip = vp * glm::vec4(endpoint, 1.0f);
                    EXPECT_NEAR(std::abs(clip.x / clip.w), 1.0f, 1e-4f);
                    EXPECT_NEAR(std::abs(clip.y / clip.w), 1.0f, 1e-4f);
                    const auto depth = clip.z / clip.w;
                    EXPECT_NEAR(depth, std::round(depth), 1e-4f);
                    EXPECT_GE(depth, -1e-4f);
                    EXPECT_LE(depth, 1.0001f);
                }
            }
        };
        for (uint32_t index = 0; index < Render::MAX_SPOT_SHADOWS; ++index)
            checkCorners(std::span(spotsOnly).subspan(index * edges, edges),
                         Render::makeSpotShadowViewProjection(lighting.localLights[index + 3]));

        const auto all = Editor::buildViewportDebugLines(scene, {}, options, fixed);
        ASSERT_EQ(all.size(), spotsOnly.size() + edges);
        checkCorners(std::span(all).first(edges), fixed->viewProjection);

        settings.cascadeCount = 3;
        const Render::CameraMatrices camera{glm::mat4(1), glm::perspectiveRH_ZO(0.8f, 1.0f, 0.1f, 30.0f)};
        const auto cascaded = Render::makeCascadedShadowFrame(settings, lighting.direction, camera, 0.1f, 30.0f);
        ASSERT_TRUE(cascaded);
        const auto cascadeLines = Editor::buildViewportDebugLines(scene, {}, options, cascaded);
        ASSERT_EQ(cascadeLines.size(), spotsOnly.size() + edges * 3u);
        for (uint32_t index = 0; index < cascaded->cascadeCount; ++index)
            checkCorners(std::span(cascadeLines).subspan(index * edges, edges), cascaded->cascadeViewProjections[index]);
        EXPECT_NE(cascadeLines[0].color, cascadeLines[edges].color);

        options.showLightGizmos = true;
        const auto combined = Editor::buildViewportDebugLines(scene, {}, options, cascaded);
        options.showShadowBounds = false;
        const auto gizmos = Editor::buildViewportDebugLines(scene, {}, options, cascaded);
        EXPECT_EQ(combined.size(), gizmos.size() + cascadeLines.size());
    }

    TEST(EditorGizmoTest, ChildGizmoDragUsesWorldOriginUnderParentTranslationAndRotation)
    {
        Scene::Scene scene;
        scene.setCamera(Scene::Camera({3.0f, 0.0f, 10.0f}));
        const auto parentId = scene.createEntity(
            nullptr,
            Scene::Transform({2.0f, -1.0f, 3.0f}, glm::angleAxis(glm::half_pi<float>(), glm::vec3(0.0f, 1.0f, 0.0f)),
                             {1.0f, 1.0f, 1.0f}),
            true, "Parent");
        const auto childId = scene.createEntity(
            nullptr, Scene::Transform({1.0f, 0.5f, 2.0f}), true, "Child");
        ASSERT_TRUE(scene.setParent(childId, parentId));

        const auto parentWorld = scene.worldMatrix(parentId);
        const auto childWorld = scene.worldMatrix(childId);
        ASSERT_TRUE(parentWorld && childWorld);
        const auto* child = scene.find(childId);
        ASSERT_NE(child, nullptr);

        const Render::FrameExtent extent{1280, 800};
        const App::ViewportRegion region{{100.0, 50.0}, {800.0, 600.0}};
        const auto gizmo = Editor::projectGizmo(scene, childId, Editor::GizmoMode::Translate, extent, region);
        ASSERT_TRUE(gizmo.visible);

        bool foundX = false;
        glm::vec2 xStart{};
        glm::vec2 xTip{};
        for (const auto& seg : gizmo.segments)
        {
            if (seg.axis == Editor::GizmoAxis::X)
            {
                xStart = seg.segment.start;
                xTip = seg.segment.end;
                foundX = true;
                break;
            }
        }
        ASSERT_TRUE(foundX);
        ASSERT_GT(glm::length(xTip - xStart), 1.0f);
        const glm::vec2 cursor = (xStart + xTip) * 0.5f;
        const glm::vec3 worldOrigin((*childWorld)[3]);
        const glm::dmat4 inverseParentWorld = glm::inverse(glm::dmat4(*parentWorld));

        auto drag = Editor::beginGizmoDrag(childId, Editor::GizmoMode::Translate, Editor::GizmoAxis::X, child->transform,
                                           scene.camera(), extent, region, cursor, 90.0f, worldOrigin,
                                           inverseParentWorld);
        ASSERT_TRUE(drag.active);

        // 首帧光标未移动时，不得因局部坐标与世界原点混用产生跳变。
        const auto noMove = Editor::updateGizmoDrag(drag, scene.camera(), extent, region, cursor);
        EXPECT_NEAR(glm::distance(noMove.position(), child->transform.position()), 0.0f, 1e-5f);

        // 沿世界 X 轴方向拖动，世界坐标仅在 X 分量变化，且能准确反算回旋转父空间局部坐标。
        const glm::vec2 dirPx = glm::normalize(xTip - xStart);
        const auto dragged = Editor::updateGizmoDrag(drag, scene.camera(), extent, region, cursor + dirPx * 60.0f);
        const glm::vec3 newWorld = glm::vec3((*parentWorld) * glm::vec4(dragged.position(), 1.0f));
        EXPECT_GT(newWorld.x, worldOrigin.x + 0.1f);
        EXPECT_NEAR(newWorld.y, worldOrigin.y, 1e-3f);
        EXPECT_NEAR(newWorld.z, worldOrigin.z, 1e-3f);
    }

    TEST(EditorGizmoTest, RotateGizmoSupportsTrackballViewRingWorldLocalAndChildHierarchy)
    {
        Scene::Scene scene;
        auto camera = scene.camera();
        camera.setPosition({0.0f, 0.0f, 6.0f});
        camera.setRotation({1.0f, 0.0f, 0.0f, 0.0f});
        scene.setCamera(camera);

        const auto parentId = scene.createEntity(
            nullptr,
            Scene::Transform({1.0f, 0.0f, 0.0f}, glm::angleAxis(glm::half_pi<float>(), glm::vec3(0.0f, 1.0f, 0.0f)),
                             {1.0f, 1.0f, 1.0f}),
            true, "Parent");
        const auto childId = scene.createEntity(
            nullptr, Scene::Transform({0.0f, 0.0f, 1.0f}), true, "Child");
        ASSERT_TRUE(scene.setParent(childId, parentId));

        const Render::FrameExtent extent{800, 600};
        const App::ViewportRegion region{{0.0, 0.0}, {800.0, 600.0}, true, true};

        // 子实体在 Rotate 模式下可见，包含 View 外环与 Trackball 内部命中区域。
        const auto worldRotate = Editor::projectGizmo(scene, childId, Editor::GizmoMode::Rotate, extent, region,
                                                      90.0f, Editor::GizmoSpace::World);
        ASSERT_TRUE(worldRotate.visible && worldRotate.hasTrackball);
        const bool hasViewRing = std::any_of(worldRotate.segments.begin(), worldRotate.segments.end(),
                                             [](const Editor::GizmoSegment& seg) {
                                                 return seg.axis == Editor::GizmoAxis::View;
                                             });
        EXPECT_TRUE(hasViewRing);

        // X/Y/Z 旋转环仅保留朝向相机的前半球弧线，斜视角下段数应少于完整 48 段。
        const auto axisSegmentCount = [&](Editor::GizmoAxis axis) {
            return std::count_if(worldRotate.segments.begin(), worldRotate.segments.end(),
                                 [axis](const Editor::GizmoSegment& seg) { return seg.axis == axis; });
        };
        EXPECT_GT(axisSegmentCount(Editor::GizmoAxis::X), 0);
        EXPECT_LT(axisSegmentCount(Editor::GizmoAxis::X), 48);
        EXPECT_GT(axisSegmentCount(Editor::GizmoAxis::Y), 0);
        EXPECT_LT(axisSegmentCount(Editor::GizmoAxis::Y), 48);
        EXPECT_GT(axisSegmentCount(Editor::GizmoAxis::Z), 0);
        EXPECT_LT(axisSegmentCount(Editor::GizmoAxis::Z), 48);

        // 球内非环区域命中 Trackball，球外命中 None。
        const glm::vec2 insideSphere = worldRotate.screenOrigin + glm::vec2(35.0f, -35.0f);
        EXPECT_EQ(Editor::pickGizmoAxis(insideSphere, worldRotate, 8.0f), Editor::GizmoAxis::Trackball);
        const glm::vec2 outsideSphere = worldRotate.screenOrigin + glm::vec2(worldRotate.trackballScreenRadius * 2.0f, 0.0f);
        EXPECT_EQ(Editor::pickGizmoAxis(outsideSphere, worldRotate, 8.0f), Editor::GizmoAxis::None);

        // Trackball 拖拽产生有效旋转，拖回起点则无漂移还原。
        const auto childWorld = scene.worldMatrix(childId);
        ASSERT_TRUE(childWorld.has_value());
        const glm::dquat parentRot = glm::normalize(glm::dquat(scene.find(parentId)->transform.rotation()));
        auto trackballDrag = Editor::beginGizmoDrag(childId, Editor::GizmoMode::Rotate, Editor::GizmoAxis::Trackball,
                                                    scene.find(childId)->transform, scene.camera(), extent, region,
                                                    insideSphere, 90.0f, glm::vec3((*childWorld)[3]), glm::dmat4(1.0),
                                                    Editor::GizmoSpace::World, parentRot);
        ASSERT_TRUE(trackballDrag.active);
        const auto rotated =
            Editor::updateGizmoDrag(trackballDrag, scene.camera(), extent, region, insideSphere + glm::vec2(45.0f, 20.0f));
        EXPECT_LT(std::abs(glm::dot(rotated.rotation(), scene.find(childId)->transform.rotation())), 0.99f);
        const auto returned = Editor::updateGizmoDrag(trackballDrag, scene.camera(), extent, region, insideSphere);
        EXPECT_NEAR(std::abs(glm::dot(returned.rotation(), scene.find(childId)->transform.rotation())), 1.0f, 1e-5f);

        // World 与 Local 空间下对旋转子实体的 Translate 轴向不同。
        const auto worldTranslate = Editor::projectGizmo(scene, childId, Editor::GizmoMode::Translate, extent, region,
                                                         90.0f, Editor::GizmoSpace::World);
        const auto localTranslate = Editor::projectGizmo(scene, childId, Editor::GizmoMode::Translate, extent, region,
                                                         90.0f, Editor::GizmoSpace::Local);
        ASSERT_TRUE(worldTranslate.visible && localTranslate.visible);
        EXPECT_GT(glm::length(worldTranslate.segments[0].segment.end - localTranslate.segments[0].segment.end), 5.0f);
    }

    TEST(EditorLogBufferTest, CapturesRegistryLogsWithRingCapacityAndFilter)
    {
        Editor::EditorLogBuffer buffer(3);
        buffer.attach();
        auto logger = Log::Registry::get("editor.test");
        logger.setLevel(Log::Level::TRACE);
        logger.info("first entry");
        logger.warn("second alpha");
        logger.error("third beta");
        logger.info("fourth gamma");
        buffer.detach();
        logger.error("after detach ignored");

        const auto entries = buffer.snapshot();
        ASSERT_EQ(entries.size(), 3u);
        EXPECT_EQ(entries[0].message, "second alpha");
        EXPECT_EQ(entries[1].message, "third beta");
        EXPECT_EQ(entries[2].message, "fourth gamma");

        EXPECT_TRUE(Editor::EditorLogBuffer::matchesFilter(entries[1], Log::Level::WARN, "BETA"));
        EXPECT_FALSE(Editor::EditorLogBuffer::matchesFilter(entries[0], Log::Level::ERROR, ""));
        EXPECT_FALSE(Editor::EditorLogBuffer::matchesFilter(entries[2], Log::Level::INFO, "missing"));

        buffer.clear();
        EXPECT_EQ(buffer.size(), 0u);
    }

    TEST(EditorGizmoTest, LocalLightPickingGizmoManipulationAndSelectionMutex)
    {
        Scene::Scene scene;
        auto camera = scene.camera();
        camera.setPosition({0.0f, 0.0f, 8.0f});
        camera.setRotation({1.0f, 0.0f, 0.0f, 0.0f});
        scene.setCamera(camera);

        const Render::FrameExtent extent{800, 600};
        const App::ViewportRegion region{{100.0, 50.0}, {800.0, 600.0}, true, true};
        const auto vp =
            glm::dmat4(camera.matrices(extent).projection) * glm::dmat4(camera.matrices(extent).view);
        const auto project = [&](const glm::vec3& world) -> glm::vec2 {
            const glm::dvec4 clip = vp * glm::dvec4(world, 1.0);
            return {static_cast<float>(region.origin.x + (clip.x / clip.w + 1.0) * 0.5 * region.size.x),
                    static_cast<float>(region.origin.y + (clip.y / clip.w + 1.0) * 0.5 * region.size.y)};
        };

        // 1. 屏幕拾取容差与深度优先（两盏光源在屏幕重合，选更靠近相机的一盏）。
        Render::Lighting lighting;
        Render::LocalLight farPoint;
        farPoint.type = Render::LocalLightType::Point;
        farPoint.position = {0.0f, 0.0f, -2.0f};
        Render::LocalLight nearSpot;
        nearSpot.type = Render::LocalLightType::Spot;
        nearSpot.position = {0.0f, 0.0f, 2.0f};
        nearSpot.direction = {0.0f, -1.0f, 0.0f};
        Render::LocalLight sidePoint;
        sidePoint.type = Render::LocalLightType::Point;
        sidePoint.position = {2.0f, 0.0f, 0.0f};
        lighting.localLights = {farPoint, nearSpot, sidePoint};
        scene.setLighting(lighting);

        const glm::vec2 overlapScreen = project({0.0f, 0.0f, 0.0f});
        EXPECT_EQ(Editor::pickLocalLightMarker(scene, extent, region, overlapScreen, 12.0f), 1u);
        const glm::vec2 sideScreen = project(sidePoint.position);
        EXPECT_EQ(Editor::pickLocalLightMarker(scene, extent, region, sideScreen + glm::vec2(10.0f, 0.0f), 12.0f), 2u);
        EXPECT_FALSE(Editor::pickLocalLightMarker(scene, extent, region, sideScreen + glm::vec2(14.0f, 0.0f), 12.0f)
                         .has_value());

        // 2. Point 光源在 Rotate 模式下回退到 Translate；Spot 光源支持 Rotate 且保留方向归一化。
        const auto pointFallback =
            Editor::projectLocalLightGizmo(scene, 0u, Editor::GizmoMode::Rotate, extent, region, 90.0f);
        ASSERT_TRUE(pointFallback.visible);
        EXPECT_FALSE(pointFallback.hasTrackball);

        const auto spotRotate =
            Editor::projectLocalLightGizmo(scene, 1u, Editor::GizmoMode::Rotate, extent, region, 90.0f);
        ASSERT_TRUE(spotRotate.visible);
        EXPECT_TRUE(spotRotate.hasTrackball);

        // 3. Translate 拖拽支持 Snap 步长吸附与 Ctrl 反转吸附。
        const auto sideGizmo =
            Editor::projectLocalLightGizmo(scene, 2u, Editor::GizmoMode::Translate, extent, region, 90.0f);
        ASSERT_TRUE(sideGizmo.visible);
        const glm::vec2 xStart = sideScreen;
        const glm::vec2 xEnd = project(sidePoint.position + glm::vec3(0.66f, 0.0f, 0.0f));
        auto transDrag = Editor::beginLocalLightGizmoDrag(scene, 2u, Editor::GizmoMode::Translate, Editor::GizmoAxis::X,
                                                          extent, region, xStart, 90.0f);
        ASSERT_TRUE(transDrag.active);
        const Editor::GizmoSnapSettings snap{true, 0.5f, 15.0f, 0.1f};
        const auto snapped = Editor::updateGizmoDrag(transDrag, camera, extent, region, xEnd, snap, false);
        EXPECT_NEAR(snapped.position().x - sidePoint.position.x, 0.5f, 1e-4f);
        const auto inverted = Editor::updateGizmoDrag(transDrag, camera, extent, region, xEnd, snap, true);
        EXPECT_NEAR(inverted.position().x - sidePoint.position.x, 0.66f, 1e-3f);

        // 4. Spot Rotate 拖拽输出方向保持单位归一化（选取与视线平行的局部旋转轴验证平面旋转）。
        const glm::quat spotRot = Editor::localLightOrientation(nearSpot);
        const glm::vec3 spotLocalX = spotRot * glm::vec3(1.0f, 0.0f, 0.0f);
        const glm::vec3 spotLocalY = spotRot * glm::vec3(0.0f, 1.0f, 0.0f);
        const Editor::GizmoAxis planeAxis =
            std::abs(spotLocalY.z) >= std::abs(spotLocalX.z) ? Editor::GizmoAxis::Y : Editor::GizmoAxis::X;
        const glm::vec3 rotAxisWorld =
            glm::normalize(planeAxis == Editor::GizmoAxis::Y ? spotLocalY : spotLocalX);
        const glm::vec3 tangentA =
            glm::normalize(glm::cross(rotAxisWorld, std::abs(rotAxisWorld.x) < 0.9f ? glm::vec3(1.0f, 0.0f, 0.0f)
                                                                                   : glm::vec3(0.0f, 1.0f, 0.0f)));
        const glm::vec3 tangentB = glm::normalize(glm::cross(rotAxisWorld, tangentA));
        auto rotDrag = Editor::beginLocalLightGizmoDrag(
            scene, 1u, Editor::GizmoMode::Rotate, planeAxis, extent, region,
            project(nearSpot.position + tangentA * spotRotate.worldLength), 90.0f);
        ASSERT_TRUE(rotDrag.active && rotDrag.planarMode);
        const auto rotUpdated = Editor::updateGizmoDrag(
            rotDrag, camera, extent, region,
            project(nearSpot.position + tangentB * spotRotate.worldLength));
        const glm::vec3 rotatedDir = glm::normalize(rotUpdated.rotation() * glm::vec3(0.0f, 0.0f, -1.0f));
        EXPECT_NEAR(glm::length(rotatedDir), 1.0f, 1e-5f);
        EXPECT_GT(glm::distance(rotatedDir, glm::normalize(nearSpot.direction)), 0.9f);

        // 5. 选中互斥、越界清理与调试线高亮。
        const auto entityId = scene.createEntity(nullptr, Scene::Transform{}, true, "Box");
        Editor::EditorController controller;
        std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
        controller.select(scene, clearColor, entityId);
        EXPECT_EQ(controller.selected(), entityId);
        EXPECT_FALSE(controller.selectedLocalLight().has_value());

        controller.selectLocalLight(scene, 1u);
        EXPECT_FALSE(controller.selected().valid());
        EXPECT_EQ(controller.selectedLocalLight(), 1u);

        Editor::ViewportDebugOptions debugOpts{false, false, true, false, false};
        const auto lines = Editor::buildViewportDebugLinesForSelection(scene, {}, debugOpts, std::nullopt,
                                                                       controller.selectedLocalLight());
        const bool hasHighlight = std::any_of(lines.begin(), lines.end(), [](const Render::DebugLine& line) {
            return line.color.r > 0.95f && line.color.g > 0.9f && line.color.b < 0.45f;
        });
        EXPECT_TRUE(hasHighlight);

        controller.select(scene, clearColor, entityId);
        EXPECT_EQ(controller.selected(), entityId);
        EXPECT_FALSE(controller.selectedLocalLight().has_value());

        controller.selectLocalLight(scene, 99u);
        EXPECT_FALSE(controller.selectedLocalLight().has_value());

        ASSERT_TRUE(controller.operations().setTransform(scene, clearColor, Scene::Transform({1, 0, 0})));
        controller.selectLocalLight(scene, 0u);
        ASSERT_TRUE(controller.jumpToHistory(scene, clearColor, 0u));
        EXPECT_EQ(controller.selected(), entityId);
        EXPECT_FALSE(controller.selectedLocalLight());

        controller.selectLocalLight(scene, 2u);
        ASSERT_TRUE(controller.removeLocalLight(scene, clearColor, 0u));
        EXPECT_EQ(controller.selectedLocalLight(), 1u);
        ASSERT_TRUE(controller.undo(scene, clearColor));
        EXPECT_FALSE(controller.selectedLocalLight());
        controller.selectLocalLight(scene, 1u);
        ASSERT_TRUE(controller.redo(scene, clearColor));
        EXPECT_FALSE(controller.selectedLocalLight());
        controller.selectLocalLight(scene, 1u);
        ASSERT_TRUE(controller.removeLocalLight(scene, clearColor, 1u));
        EXPECT_FALSE(controller.selectedLocalLight().has_value());

        controller.selectLocalLight(scene, 0u);
        lighting.localLights.clear();
        scene.setLighting(lighting);
        controller.pruneSelectedLocalLight(scene);
        EXPECT_FALSE(controller.selectedLocalLight().has_value());
    }
}  // namespace
