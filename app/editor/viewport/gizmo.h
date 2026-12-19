#pragma once

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <optional>
#include <span>
#include <vector>

#include "runtime/render/frame_input.h"
#include "runtime/render/lighting.h"
#include "runtime/scene/entity.h"
#include "runtime/scene/transform.h"
#include "app/editor/viewport/selection_overlay.h"

namespace Incubator::App
{
    struct ViewportRegion;
}

namespace Incubator::Scene
{
    class Camera;
    class Scene;
}  // namespace Incubator::Scene

namespace Incubator::Editor
{
    /// @brief Transform Gizmo 的操作模式。
    enum class GizmoMode
    {
        Translate,
        Rotate,
        Scale
    };

    /// @brief Transform Gizmo 的参考坐标系，单选缩放沿实体局部轴，多选变换使用组轴。
    enum class GizmoSpace
    {
        World,
        Local
    };

    /// @brief 会话本地的 Gizmo 吸附开关及平移、角度和相对缩放步长。
    struct GizmoSnapSettings
    {
        bool enabled = false;
        float translateStep = 0.5f;
        float rotateStepDegrees = 15.0f;
        float scaleStep = 0.1f;
    };

    /// @brief 钳制过小步长，非有限步长恢复到对应默认值。
    GizmoSnapSettings sanitizeGizmoSnapSettings(GizmoSnapSettings settings) noexcept;

    /// @brief Transform Gizmo 的坐标轴与旋转交互区域标识。
    enum class GizmoAxis
    {
        None,
        X,
        Y,
        Z,
        View,      ///< 屏幕空间外环（绕相机视线轴旋转）
        Trackball  ///< 旋转球内部自由轨球拖拽
    };

    /// @brief 投影到视口逻辑空间中的单条 Gizmo 辅助线段。
    struct GizmoSegment
    {
        GizmoAxis axis = GizmoAxis::None;
        OverlaySegment segment{};
    };

    /// @brief 当前帧 Gizmo 的投影几何与状态摘要。
    struct ProjectedGizmo
    {
        std::vector<GizmoSegment> segments;
        glm::vec3 origin{0.0f};
        glm::vec2 screenOrigin{0.0f};
        float worldLength = 0.0f;
        float trackballScreenRadius = 0.0f;
        bool hasTrackball = false;
        bool visible = false;
    };

    /// @brief 计算维持 Gizmo 屏幕恒定逻辑像素尺度的世界空间轴长。
    /// @param center Gizmo 在世界空间中的原点位置。
    /// @param camera 当前场景相机。
    /// @param extent 本帧实际渲染尺寸。
    /// @param region 本帧场景图像在 ImGui 中的逻辑区域。
    /// @param screenLength 期望的屏幕逻辑参考长度（像素）。
    /// @return 世界空间轴长；中心位于近裁剪面后方或视口参数无效时返回空值。
    std::optional<float> computeGizmoWorldLength(const glm::vec3& center, const Scene::Camera& camera,
                                                 Render::FrameExtent extent, const App::ViewportRegion& region,
                                                 float screenLength = 90.0f) noexcept;

    /// @brief 构造选中实体的 3D Gizmo 几何并执行齐次裁剪投影到视口逻辑坐标。
    /// @param scene 当前场景只读引用，使用本帧最新相机与实体变换。
    /// @param selected 当前唯一选中实体标识。
    /// @param mode Gizmo 操作模式（Translate / Rotate / Scale）。
    /// @param extent 本帧实际渲染尺寸。
    /// @param region 本帧场景图像在 ImGui 中的逻辑区域。
    /// @param screenLength 期望的屏幕逻辑参考长度（像素）。
    /// @param space 参考坐标系（World / Local；Scale 始终沿实体局部轴）。
    /// @return 投影结果；无有效选中、实体不可见、中心位于近裁剪面后方或视口无效时 visible 为 false 且 segments 为空。
    ProjectedGizmo projectGizmo(const Scene::Scene& scene, Scene::EntityId selected, GizmoMode mode,
                                Render::FrameExtent extent, const App::ViewportRegion& region,
                                float screenLength = 90.0f, GizmoSpace space = GizmoSpace::World);

    /// @brief 按选择顺序返回可见、父级可逆、且无已选祖先的实体。
    std::vector<Scene::EntityId> filterTopLevelSelected(const Scene::Scene& scene,
                                                        std::span<const Scene::EntityId> selection);

    /// @brief 多选 Gizmo 锚定有效实体质心，Local 轴由主选中的世界旋转确定。
    ProjectedGizmo projectGizmo(const Scene::Scene& scene, std::span<const Scene::EntityId> selection,
                                Scene::EntityId primary, GizmoMode mode, Render::FrameExtent extent,
                                const App::ViewportRegion& region, float screenLength = 90.0f,
                                GizmoSpace space = GizmoSpace::World);

    /// @brief 一次多选拖拽中固定的实体起始状态。
    struct GizmoDragTarget
    {
        Scene::EntityId id;
        Scene::Transform local;
        glm::dvec3 worldPosition;
        glm::dmat4 inverseParent;
        glm::dquat parentRotation;
    };

    /// @brief 单次 Gizmo 三轴/轨球拖拽交互的几何求解状态与锁定的起始基准。
    struct GizmoDragState
    {
        bool active = false;
        GizmoMode mode = GizmoMode::Translate;
        GizmoSpace space = GizmoSpace::World;
        GizmoAxis axis = GizmoAxis::None;
        Scene::EntityId entity{};
        Scene::Transform startTransform{};
        Scene::Transform lastTransform{};
        float startWorldLength = 0.0f;
        float screenLength = 90.0f;
        glm::dvec3 dragAxis{0.0};
        double startAxisParam = 0.0;
        bool hasAxisReference = false;
        bool planarMode = false;
        glm::dvec3 startPlaneVector{0.0};
        bool hasPlaneReference = false;
        glm::dvec2 startCursor{0.0};
        glm::dvec2 startScreenTangent{1.0, 0.0};
        glm::dvec3 startWorldOrigin{0.0};
        glm::dmat4 inverseParentWorld{1.0};
        glm::dquat parentWorldRotation{1.0, 0.0, 0.0, 0.0};
        glm::dvec3 startCameraRight{1.0, 0.0, 0.0};
        glm::dvec3 startCameraUp{0.0, 1.0, 0.0};
        std::vector<Scene::EntityId> groupSelection;
        std::vector<GizmoDragTarget> groupTargets;
    };

    /// @brief 在屏幕逻辑坐标空间中执行 Gizmo 轴环与轨球 2D 命中测试。
    /// @param cursorPosition 与投影图元处于同一坐标系（含 ViewportRegion::origin 偏移）的鼠标逻辑坐标。
    /// @param gizmo 当前帧投影得到的 Gizmo 图元。
    /// @param tolerance 命中判定容差（逻辑像素）。
    /// @return 优先命中容差内距离最短的轴（X -> Y -> Z -> View）；未命中环时若落在旋转球内则返回 Trackball，否则返回 None。
    GizmoAxis pickGizmoAxis(glm::vec2 cursorPosition, const ProjectedGizmo& gizmo, float tolerance = 8.0f) noexcept;

    /// @brief 初始化 Gizmo 拖拽状态并锁定起始几何与旋转求解分支。
    /// @param entity 被拖拽的选中实体标识。
    /// @param mode 本次拖拽锁定的 Gizmo 操作模式。
    /// @param axis 本次拖拽锁定的操作轴（Translate/Scale 需为 X/Y/Z；Rotate 支持 X/Y/Z/View/Trackball）。
    /// @param startTransform 拖拽开始时刻实体的局部变换。
    /// @param camera 当前帧场景相机。
    /// @param extent 本帧实际渲染尺寸。
    /// @param region 本帧场景图像在 ImGui 中的逻辑区域。
    /// @param cursorPosition 与投影图元同坐标系（含 ViewportRegion::origin 偏移）的起始鼠标逻辑坐标。
    /// @param screenLength Gizmo 的屏幕逻辑参考长度（像素）。
    /// @param worldOrigin 实体原点在世界空间中的位置（根实体可省略）。
    /// @param inverseParentWorld 父级世界矩阵的逆矩阵（根实体为单位阵）。
    /// @param space 参考坐标系（World / Local）。
    /// @param parentWorldRotation 父链累乘得到的纯单位世界旋转四元数（根实体为单位四元数）。
    /// @return 初始化后的拖拽状态；参数无效或中心位于近裁剪面后方时 active 为 false。
    GizmoDragState beginGizmoDrag(Scene::EntityId entity, GizmoMode mode, GizmoAxis axis,
                                  const Scene::Transform& startTransform, const Scene::Camera& camera,
                                  Render::FrameExtent extent, const App::ViewportRegion& region,
                                  glm::vec2 cursorPosition, float screenLength = 90.0f,
                                  std::optional<glm::vec3> worldOrigin = std::nullopt,
                                  const glm::dmat4& inverseParentWorld = glm::dmat4(1.0),
                                  GizmoSpace space = GizmoSpace::World,
                                  const glm::dquat& parentWorldRotation = glm::dquat(1.0, 0.0, 0.0, 0.0)) noexcept;

    /// @brief 从当前选择建立单实体或质心拖拽，记录有效实体的局部变换与父级状态。
    GizmoDragState beginSelectionGizmoDrag(const Scene::Scene& scene, std::span<const Scene::EntityId> selection,
                                            Scene::EntityId primary, GizmoMode mode, GizmoAxis axis,
                                            Render::FrameExtent extent, const App::ViewportRegion& region,
                                            glm::vec2 cursorPosition, GizmoSpace space,
                                            float screenLength = 90.0f);

    /// @brief 根据当前鼠标位置与相机求解 Gizmo 拖拽产生的新变换，支持鼠标跨出视口边界的非裁剪射线。
    /// @param state 可变拖拽状态，维护上一有效帧变换并在首帧缺失参考时补齐。
    /// @param camera 当前帧场景相机。
    /// @param extent 本帧实际渲染尺寸。
    /// @param region 本帧场景图像在 ImGui 中的逻辑区域。
    /// @param cursorPosition 与投影图元同坐标系（含 ViewportRegion::origin 偏移）的当前鼠标逻辑坐标。
    /// @param snap 相对拖拽起点的吸附步长设置，Trackball 连续旋转。
    /// @param invertSnap 当前帧是否临时反转吸附开关。
    /// @return 更新后的实体变换；当视线退化、平行或数值非有限时保持上一有效帧变换不变。
    Scene::Transform updateGizmoDrag(GizmoDragState& state, const Scene::Camera& camera, Render::FrameExtent extent,
                                     const App::ViewportRegion& region, glm::vec2 cursorPosition,
                                     const GizmoSnapSettings& snap = {}, bool invertSnap = false) noexcept;

    /// @brief 把多选 Gizmo 的质心求解结果换算为各有效实体的局部变换。
    std::vector<std::pair<Scene::EntityId, Scene::Transform>> groupGizmoTransforms(
        const GizmoDragState& state, const Scene::Transform& pivotTransform);

    /// @brief 根据局部光源方向构造使局部 `-Z` 指向 `light.direction` 的单位四元数。
    glm::quat localLightOrientation(const Render::LocalLight& light) noexcept;

    /// @brief 在屏幕逻辑坐标空间按容差与深度优先拾取局部光源标记。
    std::optional<size_t> pickLocalLightMarker(const Scene::Scene& scene, Render::FrameExtent extent,
                                               const App::ViewportRegion& region, glm::vec2 cursorPosition,
                                               float tolerance = 12.0f) noexcept;

    /// @brief 投影指定局部光源的 Gizmo（Point 仅支持 Translate；Spot 支持 Translate 与 Rotate）。
    ProjectedGizmo projectLocalLightGizmo(const Scene::Scene& scene, size_t lightIndex, GizmoMode mode,
                                          Render::FrameExtent extent, const App::ViewportRegion& region,
                                          float screenLength = 90.0f);

    /// @brief 初始化指定局部光源的 Gizmo 拖拽状态（Point 回退 Translate/World；Spot 支持 Rotate/Local）。
    GizmoDragState beginLocalLightGizmoDrag(const Scene::Scene& scene, size_t lightIndex, GizmoMode mode,
                                            GizmoAxis axis, Render::FrameExtent extent,
                                            const App::ViewportRegion& region, glm::vec2 cursorPosition,
                                            float screenLength = 90.0f) noexcept;
}  // namespace Incubator::Editor
