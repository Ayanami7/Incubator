#include "app/editor/ui/editor_view.h"
#include "runtime/scene/scene_frame.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fmt/format.h>
#include <glm/matrix.hpp>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "app/common/lighting_controls.h"
#include "app/editor/assets/editor_asset_drag.h"
#include "app/editor/ui/editor_theme.h"
#include "app/editor/ui/editor_widgets.h"
#include "runtime/model/prepared_model.h"

namespace Incubator::Editor
{
    namespace
    {
        struct InspectorRows
        {
            const float availWidth = ImGui::GetContentRegionAvail().x;
            const float fontSize = ImGui::GetFontSize();
            const float labelWidth = std::clamp(availWidth * 0.34f, fontSize * 5.5f, fontSize * 8.0f);
            const float controlWidth = std::max(60.0f, availWidth - labelWidth);

            void label(const char* text) const
            {
                const float rowStartX = ImGui::GetCursorPosX();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(text);
                ImGui::SameLine(rowStartX + labelWidth);
            }
        };
    }  // namespace

    void EditorView::properties(Editor::EditorApp& app)
    {
        controller_.syncPanelTransactionState();
        auto visiblePage = InspectorPage::None;
        if (propertiesOpen_)
        {
            if (ImGui::Begin("Properties", &propertiesOpen_) && propertiesOpen_ && ImGui::BeginTabBar("##inspector-tabs"))
            {
                const auto enterPage = [&](InspectorPage page) {
                    visiblePage = page;
                    if (inspectorPage_ != page)
                    {
                        controller_.commitPanelTransactions(app);
                        ImGui::SetScrollY(0.0f);
                    }
                    inspectorPage_ = page;
                };

                if (ImGui::BeginTabItem("Object", nullptr, focusObjectName_ ? ImGuiTabItemFlags_SetSelected : 0))
                {
                    enterPage(InspectorPage::Object);
                    objectProperties(app);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Scene"))
                {
                    enterPage(InspectorPage::Scene);
                    sceneProperties(app);
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
            ImGui::End();
        }

        if (visiblePage == InspectorPage::None)
            controller_.commitPanelTransactions(app);
        if (visiblePage != InspectorPage::Object)
        {
            clearMaterialPreviews(app);
            lastObjectEntity_ = {};
            lastMaterialEntity_ = {};
            selectedMaterialSlot_ = 0;
        }
    }

    void EditorView::objectProperties(Editor::EditorApp& app)
    {
        const auto entity = controller_.selectedEntities().size() == 1
                                 ? app.scene().lookup(controller_.selected()) : std::nullopt;
        const auto entityId = entity ? entity->id : Scene::EntityId{};
        if (entityId != lastObjectEntity_)
        {
            const auto kind = controller_.activePanelTransaction();
            if (kind == PanelTransactionKind::Entity || kind == PanelTransactionKind::Material)
                controller_.commitPanelTransactions(app);
            lastObjectEntity_ = entityId;
            lastMaterialEntity_ = {};
            selectedMaterialSlot_ = 0;
        }

        const auto& raw = app.window().input();
        const bool windowFocused = raw.focused() && !raw.focusLost();
        bool entityWidgetActive = false;
        auto& operations = controller_.operations();
        const auto beginEntityTransaction = [&]() {
            controller_.beginPanelTransaction(app, PanelTransactionKind::Entity);
        };
        const auto finishEntityTransaction = [&]() {
            if (controller_.activePanelTransaction() == PanelTransactionKind::Entity)
                controller_.commitPanelTransactions(app);
        };
        const InspectorRows rows;
        const auto& style = ImGui::GetStyle();
        const float halfWidth = std::max(60.0f, (rows.availWidth - style.ItemSpacing.x) * 0.5f);
        std::string reloadPath;

        if (selectionSummary(app))
            rotationDraftEntity_ = {};
        else if (entity)
        {
            auto name = EditorController::pathBuffer(entity->name);
            auto transform = entity->transform;
            const auto modelBeforeEdit = entity->model;
            bool visible = entity->visible;
            const auto& eye = visible ? EditorIcons::EYE : EditorIcons::EYE_OFF;
            if (EditorWidgets::iconToggleButton("entity-visible", eye, visible ? "Hide" : "Show", visible,
                                                "Toggle object visibility"))
                controller_.setVisible(app, entityId, visible);
            ImGui::SameLine();
            EditorWidgets::badgePill(("#" + std::to_string(entityId.value())).c_str(), EditorTheme::mutedTextColor());
            const auto& entityIcon = modelBeforeEdit ? EditorIcons::BOX : EditorIcons::PANEL;
            if (const auto* glyph = EditorIcons::iconLabel(entityIcon, nullptr))
            {
                ImGui::SameLine();
                ImGui::TextUnformatted(glyph);
            }
            const auto nameId = std::to_string(entityId.value());
            ImGui::PushID(nameId.c_str());
            const auto resize = [](ImGuiInputTextCallbackData* data) {
                auto* buffer = static_cast<std::vector<char>*>(data->UserData);
                buffer->resize(static_cast<size_t>(data->BufSize));
                data->Buf = buffer->data();
                return 0;
            };
            ImGui::SetNextItemWidth(-1.0f);
            if (std::exchange(focusObjectName_, false))
                ImGui::SetKeyboardFocusHere();
            const bool nameChanged = ImGui::InputTextWithHint("##entity-name", "Object name", name.data(), name.size(),
                                                      ImGuiInputTextFlags_CallbackResize, resize, &name);
            if (ImGui::IsItemActivated() && windowFocused)
                beginEntityTransaction();
            if (nameChanged)
                operations.rename(app.scene(), app.clearColor(), name.data());
            entityWidgetActive |= ImGui::IsItemActive();
            if (ImGui::IsItemDeactivated())
                finishEntityTransaction();
            ImGui::PopID();
            auto position = transform.position();
            auto scale = transform.scale();
            if (entityId != rotationDraftEntity_ ||
                std::abs(glm::dot(transform.rotation(), rotationDraftQuat_)) < 1.0f - 1e-5f)
            {
                rotationDraftEntity_ = entityId;
                rotationDraftQuat_ = transform.rotation();
                rotationDraftDegrees_ = glm::degrees(glm::eulerAngles(transform.rotation()));
            }
            if (modelBeforeEdit)
            {
                int shadingIndex = 1;
                switch (modelBeforeEdit->source().options().shading)
                {
                    case Render::ShadingMode::Unlit:
                        shadingIndex = 0;
                        break;
                    case Render::ShadingMode::Lambert:
                        shadingIndex = 1;
                        break;
                    case Render::ShadingMode::Pbr:
                        shadingIndex = 2;
                        break;
                }
                rows.label("Shading");
                ImGui::SetNextItemWidth(rows.controlWidth);
                if (ImGui::Combo("##entity-shading", &shadingIndex, "Unlit\0Lambert\0PBR\0"))
                {
                    const Render::ShadingMode targetShading =
                        shadingIndex == 0 ? Render::ShadingMode::Unlit
                                          : (shadingIndex == 2 ? Render::ShadingMode::Pbr
                                                               : Render::ShadingMode::Lambert);
                    controller_.setEntityShading(app, targetShading);
                }
            }

            if (EditorWidgets::sectionHeader("Transform", &EditorIcons::MOVE))
            {
                const auto drawVector = [&](const char* id, const char* title, glm::vec3& values,
                                            const EditorWidgets::Vec3Options& options, const auto& apply) {
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(title);
                    ImGui::SameLine();
                    const std::string resetId = std::string(id) + "-reset";
                    const std::string vectorId = std::string("##") + id;
                    const std::string tooltip = std::string("Reset ") + title;
                    const bool reset = EditorWidgets::iconButton(resetId.c_str(), EditorIcons::RESET, "Reset",
                                                                 tooltip.c_str());
                    EditorWidgets::vec3Control(vectorId.c_str(), values, options, {
                        [&] { if (windowFocused) beginEntityTransaction(); },
                        [&](const glm::vec3& updated) {
                            if (windowFocused && controller_.activePanelTransaction() != PanelTransactionKind::Entity)
                                beginEntityTransaction();
                            apply(updated);
                            operations.setTransform(app.scene(), app.clearColor(), transform);
                        },
                        finishEntityTransaction});
                    entityWidgetActive |= ImGui::IsItemActive();
                    if (reset)
                    {
                        finishEntityTransaction();
                        values = options.resetValue;
                        apply(values);
                        operations.setTransform(app.scene(), app.clearColor(), transform);
                    }
                };
                drawVector("position", "Position", position, {}, [&](glm::vec3 value) { transform.setPosition(value); });
                drawVector("rotation", "Rotation", rotationDraftDegrees_, {.step = 0.5f, .format = "%.1f"},
                           [&](glm::vec3 value) {
                               transform.setRotation(glm::quat(glm::radians(value)));
                               rotationDraftQuat_ = transform.rotation();
                           });
                drawVector("scale", "Scale", scale, {.resetValue = glm::vec3(1.0f)},
                           [&](glm::vec3 value) { transform.setScale(value); });
            }

            const auto currentModel = app.scene().lookup(entityId)->model;
            if (currentModel && EditorWidgets::sectionHeader("Model", &EditorIcons::BOX))
            {
                const std::string modelPath = currentModel->source().path();
                ImGui::TextWrapped("%s", modelPath.c_str());
                EditorWidgets::badgePill(fmt::format("{} meshes", currentModel->meshes().size()).c_str(),
                                         EditorTheme::badgeModelColor());
                ImGui::SameLine();
                EditorWidgets::badgePill(fmt::format("{} materials", currentModel->materialSlots().size()).c_str(),
                                         EditorTheme::infoColor());
                const bool canLocate = controller_.canLocateAsset(app.assetSource(), modelPath);
                ImGui::BeginDisabled(!canLocate);
                if (EditorWidgets::iconButton("model-locate", EditorIcons::FOLDER, "Locate in Assets",
                                              "Locate in Assets") &&
                    controller_.locateAsset(app.assetSource(), modelPath))
                {
                    revealLocatedAsset();
                }
                ImGui::SameLine();
                if (EditorWidgets::iconButton("model-reload", EditorIcons::RESET, "Reload", "Reload model"))
                    reloadPath = modelPath;
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove Model##remove-model-component"))
                {
                    controller_.commitPanelTransactions(app);
                    operations.setEntityModel(app.scene(), app.clearColor(), entityId, nullptr);
                }
            }

            if (const auto lightOpt = app.scene().lookup(entityId)->light;
                lightOpt.has_value() && EditorWidgets::sectionHeader("Light", &EditorIcons::SUN))
            {
                auto light = *lightOpt;
                bool lightChanged = false;
                bool lightDiscrete = false;
                bool lightActive = false;
                bool removeLight = false;

                rows.label("Type");
                ImGui::SetNextItemWidth(rows.controlWidth);
                int typeIndex = light.type == Render::LocalLightType::Spot ? 1 : 0;
                if (ImGui::Combo("##obj-light-type", &typeIndex, "Point\0Spot\0"))
                {
                    light.type = typeIndex == 1 ? Render::LocalLightType::Spot : Render::LocalLightType::Point;
                    lightDiscrete = true;
                }
                rows.label("Enabled");
                if (ImGui::Checkbox("##obj-light-enabled", &light.enabled))
                    lightDiscrete = true;
                rows.label("Color");
                lightChanged |= ImGui::ColorEdit3("##obj-light-color", &light.color.x,
                                                  ImGuiColorEditFlags_Float | ImGuiColorEditFlags_NoInputs);
                ImGui::PushID("##obj-light-color");
                const bool localPickerOpen = ImGui::IsPopupOpen("picker");
                ImGui::PopID();
                lightActive |= (ImGui::IsItemActive() || localPickerOpen) && windowFocused;
                rows.label("Intensity");
                ImGui::SetNextItemWidth(rows.controlWidth);
                lightChanged |= ImGui::SliderFloat("##obj-light-intensity", &light.intensity, 0.0f, 50.0f, "%.2f",
                                                   ImGuiSliderFlags_AlwaysClamp);
                lightActive |= ImGui::IsItemActive() && windowFocused;
                rows.label("Range");
                ImGui::SetNextItemWidth(rows.controlWidth);
                lightChanged |= ImGui::SliderFloat("##obj-light-range", &light.range, 0.5f, 50.0f, "%.2f",
                                                   ImGuiSliderFlags_AlwaysClamp);
                lightActive |= ImGui::IsItemActive() && windowFocused;
                if (light.type == Render::LocalLightType::Spot)
                {
                    rows.label("Cast shadow");
                    if (ImGui::Checkbox("##obj-light-cast-shadow", &light.castShadow))
                        lightDiscrete = true;
                    rows.label("Inner angle");
                    ImGui::SetNextItemWidth(rows.controlWidth);
                    lightChanged |= ImGui::SliderFloat("##obj-light-inner", &light.innerConeAngle, 0.0f,
                                                       light.outerConeAngle, "%.2f rad", ImGuiSliderFlags_AlwaysClamp);
                    lightActive |= ImGui::IsItemActive() && windowFocused;
                    rows.label("Outer angle");
                    ImGui::SetNextItemWidth(rows.controlWidth);
                    lightChanged |= ImGui::SliderFloat("##obj-light-outer", &light.outerConeAngle, light.innerConeAngle,
                                                       1.50f, "%.2f rad", ImGuiSliderFlags_AlwaysClamp);
                    lightActive |= ImGui::IsItemActive() && windowFocused;
                }
                if (ImGui::SmallButton("Remove Light##remove-light-component"))
                    removeLight = true;

                if (lightActive && controller_.activePanelTransaction() != PanelTransactionKind::Lighting)
                    controller_.beginPanelTransaction(app, PanelTransactionKind::Lighting);
                if (lightChanged || lightDiscrete)
                    operations.setEntityLight(app.scene(), app.clearColor(), entityId, light);
                if (!lightActive && controller_.activePanelTransaction() == PanelTransactionKind::Lighting)
                    controller_.commitPanelTransactions(app);
                if (removeLight)
                    controller_.removeLightEntity(app, entityId);
            }

            if (auto camera = app.scene().lookup(entityId)->camera;
                camera && EditorWidgets::sectionHeader("Camera", &EditorIcons::CAMERA))
            {
                if (ImGui::Checkbox("Primary camera", &camera->primary))
                {
                    controller_.commitPanelTransactions(app);
                    operations.setEntityCamera(app.scene(), app.clearColor(), entityId, camera);
                }
                auto& lens = camera->perspective;
                const auto drag = [&](const char* label, float& value, float speed, float min, float max) {
                    rows.label(label);
                    ImGui::PushID(label);
                    ImGui::SetNextItemWidth(rows.controlWidth);
                    const bool changed = ImGui::DragFloat("##value", &value, speed, min, max, "%.3f",
                                                          ImGuiSliderFlags_AlwaysClamp);
                    if (ImGui::IsItemActivated())
                    {
                        finishEntityTransaction();
                        controller_.beginPanelTransaction(app, PanelTransactionKind::Entity, "Edit camera");
                    }
                    entityWidgetActive |= ImGui::IsItemActive();
                    ImGui::PopID();
                    return changed;
                };
                float degrees = glm::degrees(lens.verticalFov);
                bool changed = drag("FOV (deg)", degrees, 0.25f, 1, 179);
                if (changed)
                    lens.verticalFov = glm::radians(degrees);
                changed |= drag("Near", lens.nearPlane, 0.01f, 0.001f, lens.farPlane - 0.001f);
                changed |= drag("Far", lens.farPlane, 0.1f, lens.nearPlane + 0.001f, FLT_MAX);
                if (changed)
                    operations.setEntityCamera(app.scene(), app.clearColor(), entityId, camera);
                if (ImGui::SmallButton("Remove Camera##remove-camera-component"))
                {
                    controller_.commitPanelTransactions(app);
                    operations.setEntityCamera(app.scene(), app.clearColor(), entityId, std::nullopt);
                }
            }

            if (auto script = app.scene().lookup(entityId)->script;
                script && EditorWidgets::sectionHeader("Script", &EditorIcons::FILE))
            {
                ImGui::TextWrapped("%s", script->path.c_str());
                ImGui::BeginDisabled(!controller_.projectRoot().has_value());
                if (ImGui::SmallButton("Open##open-script-component"))
                    controller_.openScript(app, script->path);
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::SmallButton("Replace##replace-script-component"))
                    assetsOpen_ = true;
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove##remove-script-component"))
                {
                    controller_.commitPanelTransactions(app);
                    operations.setEntityScript(app.scene(), app.clearColor(), entityId, std::nullopt);
                }
            }

            const auto latestEntity = app.scene().lookup(entityId);
            const bool missingModel = latestEntity && !latestEntity->model;
            const bool missingLight = latestEntity && !latestEntity->light;
            const bool missingCamera = latestEntity && !latestEntity->camera;
            const bool missingScript = latestEntity && !latestEntity->script;
            if (missingModel || missingLight || missingCamera || missingScript)
            {
                if (ImGui::Button("Add Component##add-component-btn", {-1.0f, 0.0f}))
                    ImGui::OpenPopup("AddComponentPopup");
                if (ImGui::BeginPopup("AddComponentPopup"))
                {
                    if (missingModel && ImGui::MenuItem("Open Assets Panel..."))
                        assetsOpen_ = true;
                    if (missingScript && ImGui::MenuItem("Script"))
                        assetsOpen_ = true;
                    if (missingCamera && ImGui::MenuItem("Camera"))
                    {
                        controller_.commitPanelTransactions(app);
                        operations.setEntityCamera(app.scene(), app.clearColor(), entityId, Scene::CameraComponent{});
                    }
                    const bool canAddLight = app.scene().canAddLights(1);
                    if (missingLight && ImGui::MenuItem("Point Light", nullptr, false, canAddLight))
                    {
                        controller_.commitPanelTransactions(app);
                        Scene::LightComponent light;
                        light.type = Render::LocalLightType::Point;
                        operations.setEntityLight(app.scene(), app.clearColor(), entityId, light);
                    }
                    if (missingLight && ImGui::MenuItem("Spot Light", nullptr, false, canAddLight))
                    {
                        controller_.commitPanelTransactions(app);
                        Scene::LightComponent light;
                        light.type = Render::LocalLightType::Spot;
                        operations.setEntityLight(app.scene(), app.clearColor(), entityId, light);
                    }
                    ImGui::EndPopup();
                }
            }
            if (ImGui::Button("Duplicate", {halfWidth, 0.0f}))
                controller_.duplicateSelected(app);
            ImGui::SameLine();
            if (ImGui::Button("Delete selected", {halfWidth, 0.0f}))
                controller_.deleteSelected(app);
        }
        else
            EditorWidgets::emptyState(EditorIcons::BOX, "No object selected", "Select an object in the viewport or Objects.");

        if (controller_.activePanelTransaction() == PanelTransactionKind::Entity && !entityWidgetActive)
            finishEntityTransaction();

        if (const auto selectedEntity = app.scene().lookup(controller_.selected());
            controller_.selectedEntities().size() == 1 && selectedEntity && selectedEntity->visible &&
            selectedEntity->parent.valid() &&
            filterTopLevelSelected(app.scene(), controller_.selectedEntities()).empty())
        {
            ImGui::TextColored(EditorTheme::mutedTextColor(),
                               "Child Gizmo disabled: parent transform is singular.");
        }

        if (!reloadPath.empty())
            controller_.reloadAsset(app, reloadPath);

        // 上面的对象操作可能删除实体或改变选择，此处读取最新对象。
        const auto materialEntity = controller_.selectedEntities().size() == 1
                                         ? app.scene().lookup(controller_.selected()) : std::nullopt;
        if (materialEntity && materialEntity->model && EditorWidgets::sectionHeader("Material", &EditorIcons::IMAGE))
            materialSection(app, *materialEntity, rows.labelWidth, rows.controlWidth);
        else
        {
            if (controller_.activePanelTransaction() == PanelTransactionKind::Material)
                controller_.commitPanelTransactions(app);
            lastMaterialEntity_ = {};
            clearMaterialPreviews(app);
        }
    }

    void EditorView::sceneProperties(Editor::EditorApp& app)
    {
        const auto& raw = app.window().input();
        const bool windowFocused = raw.focused() && !raw.focusLost();
        auto& operations = controller_.operations();
        const InspectorRows rows;
        const float halfWidth = std::max(60.0f, (rows.availWidth - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
        rows.label("Background");
        auto clearColor = app.clearColor();
        const bool colorChanged = ImGui::ColorEdit3("##background", clearColor.data(), ImGuiColorEditFlags_NoInputs);
        ImGui::PushID("##background");
        const bool pickerOpen = ImGui::IsPopupOpen("picker");
        ImGui::PopID();
        const bool backgroundActive = (ImGui::IsItemActive() || pickerOpen) && windowFocused;
        if (backgroundActive && controller_.activePanelTransaction() != PanelTransactionKind::Background)
            controller_.beginPanelTransaction(app, PanelTransactionKind::Background);
        if (colorChanged)
            operations.setClearColor(app.scene(), app.clearColor(), clearColor);
        if (!backgroundActive && controller_.activePanelTransaction() == PanelTransactionKind::Background)
            controller_.commitPanelTransactions(app);

        const bool shadowsOpen = EditorWidgets::sectionHeader("Shadows", &EditorIcons::SUN);
        if (shadowsOpen)
        {
            auto shadows = app.scene().shadows();
            bool shadowSliderChanged = false;
            bool shadowSliderActive = false;
            bool discreteShadowEdit = false;

            rows.label("Shadows");
            if (ImGui::Checkbox("##shadows", &shadows.enabled))
                discreteShadowEdit = true;
            rows.label("Depth bias");
            ImGui::SetNextItemWidth(rows.controlWidth);
            shadowSliderChanged |= ImGui::SliderFloat("##shadowBias", &shadows.depthBias, 0, 0.01f, "%.4f",
                                                      ImGuiSliderFlags_AlwaysClamp);
            shadowSliderActive |= ImGui::IsItemActive() && windowFocused;
            rows.label("3-cascade CSM");
            bool csmEnabled = shadows.cascadeCount > 1u;
            if (ImGui::Checkbox("##shadow-csm", &csmEnabled))
            {
                shadows.cascadeCount = csmEnabled ? 3u : 1u;
                discreteShadowEdit = true;
            }
            if (csmEnabled)
            {
                rows.label("Cascade Blend");
                ImGui::SetNextItemWidth(rows.controlWidth);
                shadowSliderChanged |= ImGui::SliderFloat("##shadow-cascade-blend", &shadows.cascadeBlendRatio,
                                                          0.0f, 0.5f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                shadowSliderActive |= ImGui::IsItemActive() && windowFocused;
            }
            rows.label("Shadow size");
            ImGui::SetNextItemWidth(rows.controlWidth);
            int resIdx = 2;
            if (shadows.resolution <= 512u)
                resIdx = 0;
            else if (shadows.resolution <= 1024u)
                resIdx = 1;
            else if (shadows.resolution <= 2048u)
                resIdx = 2;
            else
                resIdx = 3;
            if (ImGui::Combo("##shadow-res", &resIdx, "512\0" "1024\0" "2048\0" "4096\0"))
            {
                constexpr uint32_t RESOLUTIONS[] = {512u, 1024u, 2048u, 4096u};
                shadows.resolution = RESOLUTIONS[resIdx];
                discreteShadowEdit = true;
            }
            rows.label("Fit scene bounds");
            ImGui::BeginDisabled(csmEnabled);
            if (ImGui::Checkbox("##shadow-fit", &shadows.fitToBounds))
                discreteShadowEdit = true;
            ImGui::EndDisabled();
            rows.label("Normal bias");
            ImGui::SetNextItemWidth(rows.controlWidth);
            shadowSliderChanged |= ImGui::SliderFloat("##shadow-normal-bias", &shadows.normalBias, 0.0f, 0.1f, "%.4f",
                                                      ImGuiSliderFlags_AlwaysClamp);
            shadowSliderActive |= ImGui::IsItemActive() && windowFocused;

            if (shadowSliderActive && controller_.activePanelTransaction() != PanelTransactionKind::Shadows)
                controller_.beginPanelTransaction(app, PanelTransactionKind::Shadows);
            if (shadowSliderChanged)
                operations.setShadows(app.scene(), app.clearColor(), shadows);
            if (!shadowSliderActive && controller_.activePanelTransaction() == PanelTransactionKind::Shadows)
                controller_.commitPanelTransactions(app);
            if (discreteShadowEdit)
                controller_.setShadows(app, shadows);
        }

        const bool lightingOpen = EditorWidgets::sectionHeader("Lighting", &EditorIcons::SUN);
        if (lightingOpen)
        {
            auto lighting = app.scene().lighting();
            const auto lightingState = App::lightingWidget(lighting);
            rows.label("Direction pad");
            const auto dirPadState = EditorWidgets::directionPad("##dir-light-pad", lighting.direction, 36.0f);
            const auto extractedLighting = Scene::extractSceneLighting(app.scene());
            const bool hasSpotLight = std::ranges::any_of(extractedLighting.localLights, [](const auto& light) {
                return light.type == Render::LocalLightType::Spot;
            });
            if (std::ranges::count_if(extractedLighting.localLights, Render::isSpotShadowCaster) >
                Render::MAX_SPOT_SHADOWS)
                ImGui::TextWrapped("Only the first %u eligible spot lights cast shadows.", Render::MAX_SPOT_SHADOWS);

            const bool anyLightingActive = (lightingState.active && windowFocused) || (dirPadState.active && windowFocused);
            if (anyLightingActive && controller_.activePanelTransaction() != PanelTransactionKind::Lighting)
                controller_.beginPanelTransaction(app, PanelTransactionKind::Lighting);
            if (lightingState.changed || dirPadState.changed)
                operations.setLighting(app.scene(), app.clearColor(), lighting);
            if (!anyLightingActive && controller_.activePanelTransaction() == PanelTransactionKind::Lighting)
                controller_.commitPanelTransactions(app);

            if (hasSpotLight)
            {
                auto spotShadows = app.scene().shadows();
                rows.label("Spot shadow size");
                ImGui::SetNextItemWidth(rows.controlWidth);
                const auto spotSize = std::to_string(spotShadows.spotShadowResolution);
                if (ImGui::BeginCombo("##spot-shadow-resolution", spotSize.c_str()))
                {
                    for (uint32_t size : {256u, 512u, 1024u, 2048u})
                    {
                        const auto label = std::to_string(size);
                        if (ImGui::Selectable(label.c_str(), size == spotShadows.spotShadowResolution))
                        {
                            spotShadows.spotShadowResolution = size;
                            controller_.setShadows(app, spotShadows);
                        }
                    }
                    ImGui::EndCombo();
                }
            }
        }

        const bool displayOpen = EditorWidgets::sectionHeader("Camera & display", &EditorIcons::PANEL);
        if (displayOpen)
        {
            rows.label("Vertical FOV");
            ImGui::Text("%.0f deg", glm::degrees(app.scene().camera().perspective().verticalFov));
            if (EditorWidgets::iconButton("inspector-reset-camera", EditorIcons::RESET, "Reset view", "Reset camera view"))
                controller_.resetCamera(app);
            auto display = app.scene().display();
            rows.label("Tone mapping");
            ImGui::SetNextItemWidth(rows.controlWidth);
            int toneIndex = display.toneMapping == Render::ToneMappingMode::Off        ? 0
                            : display.toneMapping == Render::ToneMappingMode::AcesFilmic ? 2
                                                                                         : 1;
            if (ImGui::Combo("##display-tone-mapping", &toneIndex, "Off\0Reinhard\0ACES Filmic\0"))
            {
                display.toneMapping = toneIndex == 0 ? Render::ToneMappingMode::Off
                                      : toneIndex == 2 ? Render::ToneMappingMode::AcesFilmic
                                                       : Render::ToneMappingMode::Reinhard;
                controller_.setDisplay(app, display);
            }
            rows.label("Exposure (EV)");
            ImGui::SetNextItemWidth(rows.controlWidth);
            bool displaySliderChanged = ImGui::SliderFloat(
                "##display-exposure-ev", &display.exposureEv, Render::DisplaySettings::MIN_EXPOSURE_EV,
                Render::DisplaySettings::MAX_EXPOSURE_EV, "%+.2f EV", ImGuiSliderFlags_AlwaysClamp);
            bool displaySliderActive = ImGui::IsItemActive() && windowFocused;

            rows.label("Skybox");
            if (ImGui::Checkbox("##display-skybox", &display.skyboxEnabled))
                controller_.setDisplay(app, display);
            rows.label("Bloom");
            if (ImGui::Checkbox("##display-bloom", &display.bloomEnabled))
                controller_.setDisplay(app, display);
            const bool bloomDisabled = !display.bloomEnabled;
            if (bloomDisabled)
                ImGui::BeginDisabled(true);
            rows.label("Bloom threshold");
            ImGui::SetNextItemWidth(rows.controlWidth);
            displaySliderChanged |= ImGui::SliderFloat("##display-bloom-threshold", &display.bloomThreshold, 0.0f, 5.0f,
                                                       "%.2f", ImGuiSliderFlags_AlwaysClamp);
            displaySliderActive |= !bloomDisabled && ImGui::IsItemActive() && windowFocused;
            rows.label("Bloom intensity");
            ImGui::SetNextItemWidth(rows.controlWidth);
            displaySliderChanged |=
                ImGui::SliderFloat("##display-bloom-intensity", &display.bloomIntensity, 0.0f,
                                   Render::DisplaySettings::MAX_BLOOM_INTENSITY, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            displaySliderActive |= !bloomDisabled && ImGui::IsItemActive() && windowFocused;
            if (bloomDisabled)
                ImGui::EndDisabled();

            rows.label("FXAA");
            bool fxaa = app.scene().fxaaEnabled();
            if (ImGui::Checkbox("##fxaa", &fxaa))
                controller_.setFxaaEnabled(app, fxaa);
            rows.label("SSAO");
            if (ImGui::Checkbox("##display-ssao-enabled", &display.ssaoEnabled))
                controller_.setDisplay(app, display);
            ImGui::BeginDisabled(!display.ssaoEnabled);
            rows.label("SSAO radius");
            ImGui::SetNextItemWidth(rows.controlWidth);
            displaySliderChanged |= ImGui::SliderFloat("##display-ssao-radius", &display.ssaoRadius, 0.05f, 5.0f,
                                                       "%.2f", ImGuiSliderFlags_AlwaysClamp);
            displaySliderActive |= display.ssaoEnabled && ImGui::IsItemActive() && windowFocused;
            rows.label("SSAO bias");
            ImGui::SetNextItemWidth(rows.controlWidth);
            displaySliderChanged |= ImGui::SliderFloat("##display-ssao-bias", &display.ssaoBias, 0.0f, 0.5f,
                                                       "%.3f", ImGuiSliderFlags_AlwaysClamp);
            displaySliderActive |= display.ssaoEnabled && ImGui::IsItemActive() && windowFocused;
            rows.label("SSAO intensity");
            ImGui::SetNextItemWidth(rows.controlWidth);
            displaySliderChanged |= ImGui::SliderFloat("##display-ssao-intensity", &display.ssaoIntensity, 0.0f,
                                                       4.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            displaySliderActive |= display.ssaoEnabled && ImGui::IsItemActive() && windowFocused;
            ImGui::EndDisabled();

            if (displaySliderActive && controller_.activePanelTransaction() != PanelTransactionKind::Display)
                controller_.beginPanelTransaction(app, PanelTransactionKind::Display);
            if (displaySliderChanged)
                operations.setDisplay(app.scene(), app.clearColor(), display);
            if (!displaySliderActive && controller_.activePanelTransaction() == PanelTransactionKind::Display)
                controller_.commitPanelTransactions(app);
        }

        if (EditorWidgets::sectionHeader("Environment", &EditorIcons::IMAGE))
        {
            ImGui::BeginGroup();
            rows.label("IBL");
            bool ibl = app.scene().iblEnabled();
            if (ImGui::Checkbox("##ibl", &ibl))
                controller_.setIblEnabled(app, ibl);
            const auto& environment = app.scene().environmentPath();
            EditorWidgets::badgePill(environment.empty() ? "Studio environment" : "Custom HDRI",
                                     EditorTheme::infoColor());
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##display-environment", environment.empty() ? "Studio" : environment.c_str()))
            {
                if (ImGui::SmallButton("Refresh HDRI"))
                    controller_.refreshHdriAssets(app.assetSource());
                const auto& paths = controller_.hdriAssets(app.assetSource());
                for (const auto& path : paths)
                    if (ImGui::Selectable(path.c_str(), path == environment))
                        controller_.setEnvironmentPath(app, path);
                if (paths.empty())
                    ImGui::TextDisabled("No .hdr files in the asset source.");
                ImGui::EndCombo();
            }
            ImGui::BeginDisabled(environment.empty());
            if (ImGui::Button("Restore studio"))
                controller_.setEnvironmentPath(app, "");
            ImGui::EndDisabled();
            ImGui::TextDisabled("Drop an HDRI here");
            ImGui::EndGroup();
            if (ImGui::BeginDragDropTarget())
            {
                if (const auto* payload = ImGui::AcceptDragDropPayload(HDRI_ASSET_PAYLOAD))
                {
                    const auto path = assetPayloadPath(*payload);
                    if (!path.empty())
                        controller_.setEnvironmentPath(app, path);
                }
                ImGui::EndDragDropTarget();
            }
        }

        if (controller_.activePanelTransaction() == PanelTransactionKind::Shadows && !shadowsOpen)
            controller_.commitPanelTransactions(app);
        if (controller_.activePanelTransaction() == PanelTransactionKind::Lighting && !lightingOpen)
            controller_.commitPanelTransactions(app);
        if (controller_.activePanelTransaction() == PanelTransactionKind::Display && !displayOpen)
            controller_.commitPanelTransactions(app);
    }

}  // namespace Incubator::Editor
