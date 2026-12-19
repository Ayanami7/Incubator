#pragma once

#include <array>
#include <filesystem>
#include <string>
#include <string_view>

namespace Incubator::Editor
{
    /// @brief 内置单位尺寸基础几何体类型。
    enum class PrimitiveKind
    {
        Cube,
        Sphere,
        Plane,
        Cylinder,
        Torus
    };

    /// @brief 单个内置基础几何体的元数据描述。
    struct PrimitiveSpec
    {
        PrimitiveKind kind;
        std::string_view displayName;  ///< 界面展示与默认实体名。
        std::string_view fileName;     ///< 原型文件名（如 `cube.glb`）。
        std::string_view virtualPath;  ///< 项目内相对虚拟路径（如 `primitives/cube.glb`）。
    };

    /// @brief 返回全部 5 种内置基础几何体清单。
    const std::array<PrimitiveSpec, 5>& builtinPrimitives() noexcept;

    /// @brief 根据类型查找基础几何体描述。
    const PrimitiveSpec& primitiveSpec(PrimitiveKind kind) noexcept;

    /// @brief 按需幂等将引擎内置基础几何体复制到当前项目 `<projectAssetRoot>/primitives/`。
    /// @note 目标文件已存在时直接复用，不覆写用户可能替换过的同名资产。
    /// @return 返回标准项目内相对虚拟路径（如 `primitives/cube.glb`）。
    /// @throws Error::Exception 源原型缺失、目标路径被目录占用或复制失败时抛出 IO/CONFIG。
    std::string ensureProjectPrimitiveAsset(const std::filesystem::path& engineAssetRoot,
                                            const std::filesystem::path& projectAssetRoot,
                                            PrimitiveKind kind);
}  // namespace Incubator::Editor
