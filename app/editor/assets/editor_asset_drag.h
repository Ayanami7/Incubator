#pragma once

#include <string_view>

#include <imgui.h>

namespace Incubator::Editor
{
    inline constexpr char MODEL_ASSET_PAYLOAD[] = "INCUBATOR_ASSET_MODEL";
    inline constexpr char HDRI_ASSET_PAYLOAD[] = "INCUBATOR_ASSET_HDRI";

    /// @brief 借用 ImGui 载荷中的虚拟路径，调用方在结束目标处理前消费。
    inline std::string_view assetPayloadPath(const ImGuiPayload& payload)
    {
        if (!payload.Data || payload.DataSize <= 0)
            return {};
        return {static_cast<const char*>(payload.Data), static_cast<size_t>(payload.DataSize)};
    }
}  // namespace Incubator::Editor
