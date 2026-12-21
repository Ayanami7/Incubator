#include "app/editor/ui/editor_view.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <algorithm>
#include <string>
#include <fmt/format.h>

#include "app/editor/ui/editor_theme.h"
#include "app/editor/ui/editor_widgets.h"
#include "runtime/model/prepared_model.h"

namespace Incubator::Editor
{
    void EditorView::clearMaterialPreviews(EditorApp& app)
    {
        for (auto& id : materialPreviews_)
        {
            if (id)
                app.renderer().unregisterUiTexture(id);
            id = 0;
        }
        previewModel_.reset();
    }

    void EditorView::drawMaterialPreviews(EditorApp& app, const Scene::EntityView& entity, size_t slot)
    {
        const auto& desc = entity.model->materialSlots()[slot].sourceDesc;
        if (desc.shading != Render::ShadingMode::Pbr)
        {
            clearMaterialPreviews(app);
            return;
        }
        constexpr std::array labels{"Base color", "Metallic & roughness", "Normal", "Emissive"};
        if (previewModel_.lock() != entity.model || previewMaterialSlot_ != slot)
        {
            clearMaterialPreviews(app);
            const std::array textures{desc.texture, desc.metallicRoughnessTexture, desc.normalTexture,
                                      desc.emissiveTexture};
            for (size_t i = 0; i < textures.size(); ++i)
                if (textures[i].valid())
                    materialPreviews_[i] = app.renderer().registerUiTexture(textures[i]);
            previewModel_ = entity.model;
            previewMaterialSlot_ = slot;
        }

        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float size = std::clamp((ImGui::GetContentRegionAvail().x - 3.0f * spacing) * 0.25f,
                                      1.0f, ImGui::GetFontSize() * 2.5f);
        bool first = true;
        for (size_t i = 0; i < materialPreviews_.size(); ++i)
        {
            if (!materialPreviews_[i])
                continue;
            if (!first)
                ImGui::SameLine();
            first = false;
            ImGui::Image(static_cast<ImTextureID>(materialPreviews_[i]), {size, size});
            ImGui::SetItemTooltip("%s", labels[i]);
        }
    }

    void EditorView::materialSection(Editor::EditorApp& app, const Scene::EntityView& entity,
                                      float labelWidth, float controlWidth)
    {
        const auto finishMaterialEdit = [&]() {
            if (controller_.activePanelTransaction() == PanelTransactionKind::Material)
                controller_.commitPanelTransactions(app);
        };
        if (entity.id != lastMaterialEntity_)
            finishMaterialEdit();

        if (!entity.model || entity.model->materialSlots().empty())
        {
            clearMaterialPreviews(app);
            lastMaterialEntity_ = {};
            ImGui::TextColored(EditorTheme::mutedTextColor(), "Selected entity has no model materials.");
        }
        else
        {
            const auto rowLabel = [labelWidth](const char* label) {
                const float rowStartX = ImGui::GetCursorPosX();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(label);
                ImGui::SameLine(rowStartX + labelWidth);
            };

            const auto& slots = entity.model->materialSlots();
            if (selectedMaterialSlot_ >= slots.size())
                selectedMaterialSlot_ = 0;

            auto shadingLabel = [](Render::ShadingMode mode) -> const char* {
                switch (mode)
                {
                    case Render::ShadingMode::Unlit:
                        return "Unlit";
                    case Render::ShadingMode::Lambert:
                        return "Lambert";
                    case Render::ShadingMode::Pbr:
                    default:
                        return "PBR";
                }
            };

            const auto& activeSlot = slots[selectedMaterialSlot_];
            const std::string activeSlotLabel =
                fmt::format("Slot {} ({})", activeSlot.sourceMaterialIndex, shadingLabel(activeSlot.sourceDesc.shading));
            rowLabel("Material slot");
            ImGui::SetNextItemWidth(controlWidth);
            if (ImGui::BeginCombo("##mat-slot", activeSlotLabel.c_str()))
            {
                for (size_t i = 0; i < slots.size(); ++i)
                {
                    const bool isSelected = (i == selectedMaterialSlot_);
                    const std::string itemLabel =
                        fmt::format("Slot {} ({})", slots[i].sourceMaterialIndex, shadingLabel(slots[i].sourceDesc.shading));
                    if (ImGui::Selectable(itemLabel.c_str(), isSelected))
                    {
                        if (controller_.activePanelTransaction() == PanelTransactionKind::Material)
                            controller_.commitPanelTransactions(app);
                        selectedMaterialSlot_ = i;
                    }
                    if (isSelected)
                        ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }

            const auto& slot = slots[selectedMaterialSlot_];
            drawMaterialPreviews(app, entity, selectedMaterialSlot_);
            auto alphaSummary = [&]() -> std::string {
                switch (slot.sourceDesc.alphaMode)
                {
                    case Render::AlphaMode::Mask:
                        return fmt::format("Mask ({:.2f})", slot.sourceDesc.alphaCutoff);
                    case Render::AlphaMode::Blend:
                        return fmt::format("Blend ({:.2f})", slot.sourceDesc.baseAlpha);
                    case Render::AlphaMode::Opaque:
                    default:
                        return "Opaque";
                }
            };
            const bool hasEmissive = slot.sourceDesc.emissiveTexture.valid() ||
                                     slot.sourceDesc.emissiveFactor[0] > 0.0f ||
                                     slot.sourceDesc.emissiveFactor[1] > 0.0f ||
                                     slot.sourceDesc.emissiveFactor[2] > 0.0f;
            ImGui::SeparatorText("Alpha");
            rowLabel("Mode");
            ImGui::TextUnformatted(alphaSummary().c_str());
            if (slot.sourceDesc.shading != Render::ShadingMode::Pbr)
            {
                rowLabel("Double-sided");
                ImGui::TextUnformatted(slot.sourceDesc.doubleSided ? "Yes" : "No");
            }
            rowLabel("Emissive");
            ImGui::TextUnformatted(hasEmissive ? "Yes" : "No");
            rowLabel("Normal");
            ImGui::TextUnformatted(slot.sourceDesc.normalTexture.valid() ? "Mapped" : "Vertex normals");

            if (slot.sourceDesc.shading != Render::ShadingMode::Pbr)
            {
                finishMaterialEdit();
                lastMaterialEntity_ = {};
                ImGui::Spacing();
                ImGui::PushTextWrapPos();
                ImGui::TextColored(
                    EditorTheme::mutedTextColor(),
                    slot.sourceDesc.shading == Render::ShadingMode::Unlit
                        ? "Source Unlit material preserves imported appearance and cannot be overridden."
                        : "Switch entity shading to PBR to edit PBR material parameters.");
                ImGui::PopTextWrapPos();
            }
            else
            {
                lastMaterialEntity_ = entity.id;
                const auto& raw = app.window().input();
                const bool windowFocused = raw.focused() && !raw.focusLost();
                auto& operations = controller_.operations();
                const Scene::MaterialOverride* currentOverride = nullptr;
                for (const auto& entry : entity.materialOverrides)
                {
                    if (entry.value.materialSlot == slot.sourceMaterialIndex)
                    {
                        currentOverride = &entry.value;
                        break;
                    }
                }

                Scene::MaterialOverride edited{
                    slot.sourceMaterialIndex,
                    currentOverride ? currentOverride->color : slot.sourceDesc.color,
                    currentOverride ? currentOverride->roughnessMode : slot.sourceDesc.roughnessMode,
                    currentOverride ? currentOverride->roughness : slot.sourceDesc.roughness,
                    currentOverride ? currentOverride->metallicMode : slot.sourceDesc.metallicMode,
                    currentOverride ? currentOverride->metallic : slot.sourceDesc.metallic,
                    currentOverride ? currentOverride->doubleSided : std::nullopt,
                };

                ImGui::SeparatorText("Base color");
                rowLabel("Tint");
                const bool colorChanged = ImGui::ColorEdit3("##mat-color", edited.color.data(), ImGuiColorEditFlags_NoInputs);
                ImGui::PushID("##mat-color");
                const bool colorPickerOpen = ImGui::IsPopupOpen("picker");
                ImGui::PopID();
                const bool colorActive = (ImGui::IsItemActive() || colorPickerOpen) && windowFocused;

                ImGui::SeparatorText("Metallic & roughness");
                rowLabel("Roughness mode");
                ImGui::SetNextItemWidth(controlWidth);
                int roughnessModeIdx = edited.roughnessMode == Render::MaterialParameterMode::FixedValue ? 1 : 0;
                const bool roughnessModeChanged =
                    ImGui::Combo("##mat-roughness-mode", &roughnessModeIdx, "Texture x Factor\0Fixed value\0");

                rowLabel("Roughness");
                ImGui::SetNextItemWidth(controlWidth);
                const bool roughnessChanged =
                    ImGui::SliderFloat("##mat-roughness", &edited.roughness, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                const bool roughnessActive = ImGui::IsItemActive() && windowFocused;

                rowLabel("Metallic mode");
                ImGui::SetNextItemWidth(controlWidth);
                int metallicModeIdx = edited.metallicMode == Render::MaterialParameterMode::FixedValue ? 1 : 0;
                const bool metallicModeChanged =
                    ImGui::Combo("##mat-metallic-mode", &metallicModeIdx, "Texture x Factor\0Fixed value\0");

                rowLabel("Metallic");
                ImGui::SetNextItemWidth(controlWidth);
                const bool metallicChanged =
                    ImGui::SliderFloat("##mat-metallic", &edited.metallic, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                const bool metallicActive = ImGui::IsItemActive() && windowFocused;

                ImGui::SeparatorText("Surface");
                rowLabel("Double-sided");
                bool doubleSided = edited.doubleSided.value_or(slot.sourceDesc.doubleSided);
                const bool doubleSidedChanged = ImGui::Checkbox("##mat-double-sided", &doubleSided);

                const bool hasSlotOverride = currentOverride != nullptr;
                const bool hasAnyOverrides = !entity.materialOverrides.empty();
                const bool matWidgetActive = colorActive || roughnessActive || metallicActive;
                if (matWidgetActive && controller_.activePanelTransaction() != PanelTransactionKind::Material)
                    controller_.beginPanelTransaction(app, PanelTransactionKind::Material);

                if (colorChanged || roughnessChanged || metallicChanged)
                    operations.setMaterialOverride(app.scene(), app.clearColor(), edited);

                if (!matWidgetActive && controller_.activePanelTransaction() == PanelTransactionKind::Material)
                    controller_.commitPanelTransactions(app);

                if (roughnessModeChanged || metallicModeChanged || doubleSidedChanged)
                {
                    edited.roughnessMode = roughnessModeIdx == 1 ? Render::MaterialParameterMode::FixedValue
                                                                 : Render::MaterialParameterMode::TextureFactor;
                    edited.metallicMode = metallicModeIdx == 1 ? Render::MaterialParameterMode::FixedValue
                                                               : Render::MaterialParameterMode::TextureFactor;
                    if (doubleSidedChanged)
                        edited.doubleSided = doubleSided;
                    controller_.setMaterialOverride(app, edited);
                }

                ImGui::Spacing();
                const float halfWidth = std::max(60.0f, (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
                ImGui::BeginDisabled(!hasSlotOverride);
                if (ImGui::Button("Reset slot##mat-reset-slot", {halfWidth, 0.0f}))
                    controller_.resetMaterialOverride(app, slot.sourceMaterialIndex);
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(!hasAnyOverrides);
                if (ImGui::Button("Reset all##mat-reset-all", {halfWidth, 0.0f}))
                    controller_.resetAllMaterialOverrides(app);
                ImGui::EndDisabled();
            }
        }
    }
}  // namespace Incubator::Editor
