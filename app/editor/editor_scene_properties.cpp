#include "editor_scene.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <glm/matrix.hpp>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "app/common/lighting_controls.h"
#include "editor_theme.h"
#include "runtime/core/path/path.h"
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

    void EditorScene::properties(Editor::EditorApp& app)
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

                if (ImGui::BeginTabItem("Object"))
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
            lastObjectEntity_ = {};
            lastMaterialEntity_ = {};
            selectedMaterialSlot_ = 0;
        }
    }

    void EditorScene::objectProperties(Editor::EditorApp& app)
    {
        const auto* entity = controller_.selectedEntities().size() == 1
                                 ? app.scene().find(controller_.selected()) : nullptr;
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
        const float resetBtnWidth = ImGui::CalcTextSize("R").x + style.FramePadding.x * 2.0f;
        const float transformWidth = std::max(60.0f, rows.controlWidth - resetBtnWidth - style.ItemSpacing.x);
        const float halfWidth = std::max(60.0f, (rows.availWidth - style.ItemSpacing.x) * 0.5f);
        const auto rowAxisLabel = [&](const char* label) {
            const float rowStartX = ImGui::GetCursorPosX();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            const ImVec2 itemMin = ImGui::GetItemRectMin();
            const ImVec2 itemMax = ImGui::GetItemRectMax();
            const float barX = itemMax.x + 5.0f;
            const float barH = std::max(2.0f, (itemMax.y - itemMin.y - 4.0f) / 3.0f);
            auto* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled({barX, itemMin.y + 1.0f}, {barX + 3.0f, itemMin.y + 1.0f + barH},
                                    ImGui::GetColorU32(EditorTheme::axisXColor()));
            drawList->AddRectFilled({barX, itemMin.y + 2.0f + barH}, {barX + 3.0f, itemMin.y + 2.0f + barH * 2.0f},
                                    ImGui::GetColorU32(EditorTheme::axisYColor()));
            drawList->AddRectFilled({barX, itemMin.y + 3.0f + barH * 2.0f},
                                    {barX + 3.0f, itemMin.y + 3.0f + barH * 3.0f},
                                    ImGui::GetColorU32(EditorTheme::axisZColor()));
            ImGui::SameLine(rowStartX + rows.labelWidth);
        };

        if (selectionSummary(app))
            rotationDraftEntity_ = {};
        else if (entity)
        {
            rows.label("ID");
            ImGui::Text("#%llu", static_cast<unsigned long long>(entity->id.value()));
            rows.label("Name");
            const auto nameId = std::to_string(entity->id.value());
            ImGui::PushID(nameId.c_str());
            auto name = EditorController::pathBuffer(entity->name);
            const auto resize = [](ImGuiInputTextCallbackData* data) {
                auto* buffer = static_cast<std::vector<char>*>(data->UserData);
                buffer->resize(static_cast<size_t>(data->BufSize));
                data->Buf = buffer->data();
                return 0;
            };
            ImGui::SetNextItemWidth(rows.controlWidth);
            const bool nameChanged = ImGui::InputText("##entity-name", name.data(), name.size(),
                                                      ImGuiInputTextFlags_CallbackResize, resize, &name);
            if (ImGui::IsItemActivated() && windowFocused)
                beginEntityTransaction();
            if (nameChanged)
                operations.rename(app.scene(), app.clearColor(), name.data());
            entityWidgetActive |= ImGui::IsItemActive();
            if (ImGui::IsItemDeactivated())
                finishEntityTransaction();
            ImGui::PopID();
            auto transform = entity->transform;
            auto position = transform.position();
            auto scale = transform.scale();
            if (entity->id != rotationDraftEntity_ ||
                std::abs(glm::dot(transform.rotation(), rotationDraftQuat_)) < 1.0f - 1e-5f)
            {
                rotationDraftEntity_ = entity->id;
                rotationDraftQuat_ = transform.rotation();
                rotationDraftDegrees_ = glm::degrees(glm::eulerAngles(transform.rotation()));
            }
            bool visible = entity->visible;
            rows.label("Visible");
            if (ImGui::Checkbox("##visible", &visible))
                operations.setVisible(app.scene(), app.clearColor(), visible);
            if (entity->model)
            {
                int shadingIndex = 1;
                switch (entity->model->source().options().shading)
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
                rows.label("Model source");
                ImGui::PushTextWrapPos();
                ImGui::TextUnformatted(entity->model->source().path().c_str());
                ImGui::PopTextWrapPos();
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
            const auto applyTransformWidget = [&](bool edited) {
                const bool activateStart = ImGui::IsItemActivated();
                const bool entityActive = controller_.activePanelTransaction() == PanelTransactionKind::Entity;
                if ((activateStart || (edited && ImGui::IsItemActive() && !entityActive)) && windowFocused)
                    beginEntityTransaction();
                if (edited)
                    operations.setTransform(app.scene(), app.clearColor(), transform);
                entityWidgetActive |= ImGui::IsItemActive();
                if (ImGui::IsItemDeactivated())
                    finishEntityTransaction();
            };
            rowAxisLabel("Position");
            ImGui::SetNextItemWidth(transformWidth);
            bool edited = ImGui::DragFloat3("##position", &position.x, 0.05f);
            if (edited)
                transform.setPosition(position);
            applyTransformWidget(edited);
            ImGui::SameLine();
            if (ImGui::Button("R##reset-pos"))
            {
                auto resetTransform = entity->transform;
                resetTransform.setPosition(glm::vec3(0.0f));
                operations.setTransform(app.scene(), app.clearColor(), resetTransform);
            }
            rowAxisLabel("Rotation");
            ImGui::SetNextItemWidth(transformWidth);
            edited = ImGui::DragFloat3("##rotation", &rotationDraftDegrees_.x, 0.5f, 0.0f, 0.0f, "%.1f");
            if (edited)
            {
                transform.setRotation(glm::quat(glm::radians(rotationDraftDegrees_)));
                rotationDraftQuat_ = transform.rotation();
            }
            applyTransformWidget(edited);
            ImGui::SameLine();
            if (ImGui::Button("R##reset-rot"))
            {
                auto resetTransform = entity->transform;
                resetTransform.setRotation(glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
                rotationDraftDegrees_ = glm::vec3(0.0f);
                rotationDraftQuat_ = resetTransform.rotation();
                operations.setTransform(app.scene(), app.clearColor(), resetTransform);
            }
            rowAxisLabel("Scale");
            ImGui::SetNextItemWidth(transformWidth);
            edited = ImGui::DragFloat3("##scale", &scale.x, 0.05f);
            if (edited)
                transform.setScale(scale);
            applyTransformWidget(edited);
            ImGui::SameLine();
            if (ImGui::Button("R##reset-scale"))
            {
                auto resetTransform = entity->transform;
                resetTransform.setScale(glm::vec3(1.0f));
                operations.setTransform(app.scene(), app.clearColor(), resetTransform);
            }
            if (ImGui::Button("Duplicate", {halfWidth, 0.0f}))
                controller_.duplicateSelected(app);
            ImGui::SameLine();
            if (ImGui::Button("Delete selected", {halfWidth, 0.0f}))
                controller_.deleteSelected(app);
        }
        else
            ImGui::TextWrapped("Select an object to edit.");

        if (controller_.activePanelTransaction() == PanelTransactionKind::Entity && !entityWidgetActive)
            finishEntityTransaction();

        if (const auto* selectedEntity = app.scene().find(controller_.selected());
            controller_.selectedEntities().size() == 1 && selectedEntity && selectedEntity->visible &&
            selectedEntity->parent.valid() &&
            filterTopLevelSelected(app.scene(), controller_.selectedEntities()).empty())
        {
            ImGui::TextColored(EditorTheme::mutedTextColor(),
                               "Child Gizmo disabled: parent transform is singular.");
        }

        // 上面的对象操作可能删除实体或改变选择，此处读取最新对象。
        const auto* materialEntity = controller_.selectedEntities().size() == 1
                                         ? app.scene().find(controller_.selected()) : nullptr;
        if (materialEntity)
        {
            ImGui::SeparatorText("Material");
            materialSection(app, *materialEntity, rows.labelWidth, rows.controlWidth);
        }
        else
        {
            if (controller_.activePanelTransaction() == PanelTransactionKind::Material)
                controller_.commitPanelTransactions(app);
            lastMaterialEntity_ = {};
        }
    }

    void EditorScene::sceneProperties(Editor::EditorApp& app)
    {
        const auto& raw = app.window().input();
        const bool windowFocused = raw.focused() && !raw.focusLost();
        auto& operations = controller_.operations();
        const InspectorRows rows;
        const float halfWidth = std::max(60.0f, (rows.availWidth - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
        if (ImGui::CollapsingHeader("View", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::BeginDisabled(!controller_.selectionFocusBounds(app.scene()));
            if (ImGui::Button("Focus selected", {halfWidth, 0.0f}))
            {
                const auto focusExtent = (controller_.lastExtent().width > 0 && controller_.lastExtent().height > 0)
                                             ? controller_.lastExtent()
                                             : app.sceneExtent();
                controller_.focusSelected(app, focusExtent);
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Reset view", {halfWidth, 0.0f}))
                controller_.resetCamera(app);
            rows.label("Grid");
            ImGui::Checkbox("##debug-grid", &debugOptions_.showGrid);
            rows.label("Selection bounds");
            ImGui::Checkbox("##debug-selection-bounds", &debugOptions_.showSelectionBounds);
            rows.label("Light gizmos");
            ImGui::Checkbox("##debug-light-gizmos", &debugOptions_.showLightGizmos);
            ImGui::Separator();
            const double cpuFrameMs = app.lastFrameTime().deltaSeconds() * 1000.0;
            const auto stats = app.viewportStats();
            rows.label("CPU frame");
            ImGui::Text("%.2f ms", cpuFrameMs);
            rows.label("GPU viewport");
            if (!stats.gpuTimestampAvailable)
                ImGui::TextUnformatted("Unavailable");
            else if (!stats.hasCompletedSample || !stats.gpuTimeMs.has_value())
                ImGui::TextUnformatted("--");
            else
                ImGui::Text("%.2f ms", *stats.gpuTimeMs);
            rows.label("Scene draws");
            if (!stats.hasCompletedSample)
                ImGui::TextUnformatted("--");
            else
                ImGui::Text("%u", stats.sceneDrawCount);
            rows.label("Shadow draws");
            if (!stats.hasCompletedSample)
                ImGui::TextUnformatted("--");
            else
                ImGui::Text("%u", stats.shadowDrawCount);
        }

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
        auto& shadows = app.shadowSettings();
        rows.label("Shadows");
        ImGui::Checkbox("##shadows", &shadows.enabled);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Preview shadow settings (not saved in scene files).");
        rows.label("Depth bias");
        ImGui::SetNextItemWidth(rows.controlWidth);
        ImGui::SliderFloat("##shadowBias", &shadows.depthBias, 0, 0.01f, "%.4f", ImGuiSliderFlags_AlwaysClamp);
        rows.label("3-cascade CSM");
        bool csmEnabled = shadows.cascadeCount > 1u;
        if (ImGui::Checkbox("##shadow-csm", &csmEnabled))
            shadows.cascadeCount = csmEnabled ? 3u : 1u;
        if (csmEnabled)
        {
            rows.label("Cascade Blend");
            ImGui::SetNextItemWidth(rows.controlWidth);
            ImGui::SliderFloat("##shadow-cascade-blend", &shadows.cascadeBlendRatio, 0.0f, 0.5f, "%.2f",
                               ImGuiSliderFlags_AlwaysClamp);
        }
        rows.label("Shadow size");
        ImGui::SetNextItemWidth(rows.controlWidth);
        int resIdx = shadows.resolution >= 2048u ? 1 : 0;
        if (ImGui::Combo("##shadow-res", &resIdx, "1024\0" "2048\0"))
            shadows.resolution = resIdx == 1 ? 2048u : 1024u;
        rows.label("Fit scene bounds");
        ImGui::Checkbox("##shadow-fit", &shadows.fitToBounds);
        rows.label("Normal bias");
        ImGui::SetNextItemWidth(rows.controlWidth);
        ImGui::SliderFloat("##shadow-normal-bias", &shadows.normalBias, 0.0f, 0.1f, "%.4f",
                           ImGuiSliderFlags_AlwaysClamp);
        ImGui::TextDisabled("Shadow preview settings are not saved in scene files.");
        ImGui::Separator();
        auto lighting = app.scene().lighting();
        const auto lightingState = App::lightingWidget(lighting);
        bool localChanged = false;
        bool localActive = false;
        bool discreteLightEdit = false;
        std::optional<size_t> removeLightIdx;

        ImGui::Spacing();
        ImGui::Text("Local Lights (%zu / %zu)", lighting.localLights.size(), Render::MAX_LOCAL_LIGHTS);
        const bool canAddLight = lighting.localLights.size() < Render::MAX_LOCAL_LIGHTS;
        ImGui::BeginDisabled(!canAddLight);
        if (ImGui::Button("Add Point##local-light-add-point", {halfWidth, 0.0f}))
        {
            if (controller_.addLocalLight(app, Render::LocalLightType::Point))
                lighting = app.scene().lighting();
        }
        ImGui::SameLine();
        if (ImGui::Button("Add Spot##local-light-add-spot", {halfWidth, 0.0f}))
        {
            if (controller_.addLocalLight(app, Render::LocalLightType::Spot))
                lighting = app.scene().lighting();
        }
        ImGui::EndDisabled();

        for (size_t i = 0; i < lighting.localLights.size(); ++i)
        {
            auto& light = lighting.localLights[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::Separator();
            const char* headerLabel = light.type == Render::LocalLightType::Spot ? "Spot" : "Point";
            if (ImGui::Checkbox("##local-enabled", &light.enabled))
                discreteLightEdit = true;
            ImGui::SameLine();
            ImGui::Text("%s #%zu", headerLabel, i + 1u);
            ImGui::SameLine();
            if (ImGui::SmallButton("Remove##local-remove"))
                removeLightIdx = i;

            rows.label("Position");
            ImGui::SetNextItemWidth(rows.controlWidth);
            localChanged |= ImGui::SliderFloat3("##local-pos", &light.position.x, -25.0f, 25.0f, "%.2f");
            localActive |= ImGui::IsItemActive() && windowFocused;

            rows.label("Color");
            localChanged |= ImGui::ColorEdit3("##local-color", &light.color.x,
                                              ImGuiColorEditFlags_Float | ImGuiColorEditFlags_NoInputs);
            ImGui::PushID("##local-color");
            const bool localPickerOpen = ImGui::IsPopupOpen("picker");
            ImGui::PopID();
            localActive |= (ImGui::IsItemActive() || localPickerOpen) && windowFocused;

            rows.label("Intensity");
            ImGui::SetNextItemWidth(rows.controlWidth);
            localChanged |=
                ImGui::SliderFloat("##local-intensity", &light.intensity, 0.0f, 50.0f, "%.2f",
                                   ImGuiSliderFlags_AlwaysClamp);
            localActive |= ImGui::IsItemActive() && windowFocused;

            rows.label("Range");
            ImGui::SetNextItemWidth(rows.controlWidth);
            localChanged |= ImGui::SliderFloat("##local-range", &light.range, 0.5f, 50.0f, "%.2f",
                                               ImGuiSliderFlags_AlwaysClamp);
            localActive |= ImGui::IsItemActive() && windowFocused;

            if (light.type == Render::LocalLightType::Spot)
            {
                rows.label("Cast shadow");
                if (ImGui::Checkbox("##local-cast-shadow", &light.castShadow))
                    discreteLightEdit = true;
                rows.label("Direction");
                ImGui::SetNextItemWidth(rows.controlWidth);
                if (ImGui::SliderFloat3("##local-dir", &light.direction.x, -1.0f, 1.0f, "%.2f"))
                {
                    if (light.direction.x == 0.0f && light.direction.y == 0.0f && light.direction.z == 0.0f)
                        light.direction = {0.0f, -1.0f, 0.0f};
                    localChanged = true;
                }
                localActive |= ImGui::IsItemActive() && windowFocused;

                rows.label("Inner angle");
                ImGui::SetNextItemWidth(rows.controlWidth);
                localChanged |= ImGui::SliderFloat("##local-inner", &light.innerConeAngle, 0.0f,
                                                   light.outerConeAngle, "%.2f rad", ImGuiSliderFlags_AlwaysClamp);
                localActive |= ImGui::IsItemActive() && windowFocused;

                rows.label("Outer angle");
                ImGui::SetNextItemWidth(rows.controlWidth);
                localChanged |= ImGui::SliderFloat("##local-outer", &light.outerConeAngle, light.innerConeAngle,
                                                   1.50f, "%.2f rad", ImGuiSliderFlags_AlwaysClamp);
                localActive |= ImGui::IsItemActive() && windowFocused;
            }
            ImGui::PopID();
        }
        if (std::ranges::count_if(lighting.localLights, Render::isSpotShadowCaster) > Render::MAX_SPOT_SHADOWS)
            ImGui::TextWrapped("Only the first %u eligible spot lights cast shadows.", Render::MAX_SPOT_SHADOWS);

        const bool anyLightingActive = (lightingState.active && windowFocused) || localActive;
        if (anyLightingActive && controller_.activePanelTransaction() != PanelTransactionKind::Lighting)
            controller_.beginPanelTransaction(app, PanelTransactionKind::Lighting);
        if (lightingState.changed || localChanged)
            operations.setLighting(app.scene(), app.clearColor(), lighting);
        if (!anyLightingActive && controller_.activePanelTransaction() == PanelTransactionKind::Lighting)
            controller_.commitPanelTransactions(app);
        if (discreteLightEdit)
            controller_.setLighting(app, lighting);
        if (removeLightIdx.has_value())
            controller_.removeLocalLight(app, *removeLightIdx);

        if (std::ranges::any_of(lighting.localLights, [](const auto& light) {
                return light.type == Render::LocalLightType::Spot;
            }))
        {
            rows.label("Spot shadow size");
            ImGui::SetNextItemWidth(rows.controlWidth);
            const auto spotSize = std::to_string(shadows.spotShadowResolution);
            if (ImGui::BeginCombo("##spot-shadow-resolution", spotSize.c_str()))
            {
                for (uint32_t size : {256u, 512u, 1024u, 2048u})
                {
                    const auto label = std::to_string(size);
                    if (ImGui::Selectable(label.c_str(), size == shadows.spotShadowResolution))
                        shadows.spotShadowResolution = size;
                }
                ImGui::EndCombo();
            }
        }

        ImGui::Separator();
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
        ImGui::Checkbox("##fxaa", &app.fxaaEnabled());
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

        rows.label("IBL");
        ImGui::Checkbox("##ibl", &app.iblEnabled());
        const auto& environment = app.scene().environmentPath();
        rows.label("Environment (HDRI)");
        ImGui::SetNextItemWidth(rows.controlWidth);
        if (ImGui::BeginCombo("##display-environment", environment.empty() ? "Studio" : environment.c_str()))
        {
            bool foundHdr = false;
            for (const auto& entry : controller_.assetEntries())
            {
                if (entry.kind == Resource::AssetKind::Directory || !Path::hasExtension(entry.path, "hdr"))
                    continue;
                foundHdr = true;
                ImGui::PushID(entry.path.c_str());
                if (ImGui::Selectable(entry.name.c_str(), entry.path == environment))
                    controller_.setEnvironmentPath(app, entry.path);
                ImGui::PopID();
            }
            if (!foundHdr)
                ImGui::TextDisabled("No HDRI in the current asset directory.");
            ImGui::EndCombo();
        }
        ImGui::BeginDisabled(environment.empty());
        if (ImGui::Button("Restore studio"))
            controller_.setEnvironmentPath(app, "");
        ImGui::EndDisabled();
    }

}  // namespace Incubator::Editor
