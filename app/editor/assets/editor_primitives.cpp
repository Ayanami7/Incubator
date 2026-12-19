#include "app/editor/assets/editor_primitives.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <array>
#include <string>

#include "runtime/core/error/error.h"
#include "runtime/core/utils/utf8.h"

namespace Incubator::Editor
{
    namespace
    {
        namespace fs = std::filesystem;

        constexpr std::array<PrimitiveSpec, 5> kPrimitives{{
            {PrimitiveKind::Cube, "Cube", "cube.glb", "primitives/cube.glb"},
            {PrimitiveKind::Sphere, "Sphere", "sphere.glb", "primitives/sphere.glb"},
            {PrimitiveKind::Plane, "Plane", "plane.glb", "primitives/plane.glb"},
            {PrimitiveKind::Cylinder, "Cylinder", "cylinder.glb", "primitives/cylinder.glb"},
            {PrimitiveKind::Torus, "Torus", "torus.glb", "primitives/torus.glb"},
        }};

        std::string toNormalizedUtf8(const fs::path& path)
        {
            std::string text = Utils::Utf8::toUtf8String(path.lexically_normal());
            std::replace(text.begin(), text.end(), '\\', '/');
            return text;
        }
    }  // namespace

    const std::array<PrimitiveSpec, 5>& builtinPrimitives() noexcept
    {
        return kPrimitives;
    }

    const PrimitiveSpec& primitiveSpec(PrimitiveKind kind) noexcept
    {
        for (const auto& spec : kPrimitives)
        {
            if (spec.kind == kind)
                return spec;
        }
        return kPrimitives.front();
    }

    std::string ensureProjectPrimitiveAsset(const std::filesystem::path& engineAssetRoot,
                                            const std::filesystem::path& projectAssetRoot,
                                            PrimitiveKind kind)
    {
        if (engineAssetRoot.empty())
            throw Error::Exception(Error::Code::CONFIG, "Engine asset root cannot be empty");
        if (projectAssetRoot.empty())
            throw Error::Exception(Error::Code::CONFIG, "Project asset root cannot be empty");

        const auto& spec = primitiveSpec(kind);
        std::error_code ec;
        const fs::path destDir = (projectAssetRoot / "primitives").lexically_normal();
        const fs::path destFile = destDir / Utils::Utf8::toFsPath(spec.fileName);

        // 幂等复用：项目内已存在同名文件时直接返回，保留用户自定义替换。
        if (fs::exists(destFile, ec))
        {
            if (!fs::is_regular_file(destFile, ec))
            {
                throw Error::Exception(Error::Code::IO,
                                       fmt::format("Primitive target '{}' exists and is not a regular file",
                                                   toNormalizedUtf8(destFile)));
            }
            return std::string(spec.virtualPath);
        }
        if (ec)
        {
            throw Error::Exception(Error::Code::IO,
                                   fmt::format("Cannot inspect primitive target '{}': {}",
                                               toNormalizedUtf8(destFile), ec.message()));
        }

        const fs::path sourceFile = (engineAssetRoot / "primitives" / Utils::Utf8::toFsPath(spec.fileName))
                                        .lexically_normal();
        if (!fs::exists(sourceFile, ec) || !fs::is_regular_file(sourceFile, ec))
        {
            throw Error::Exception(Error::Code::IO,
                                   fmt::format("Built-in primitive source '{}' is missing",
                                               toNormalizedUtf8(sourceFile)));
        }

        if (!fs::is_directory(destDir, ec) && !fs::create_directories(destDir, ec))
        {
            throw Error::Exception(Error::Code::IO,
                                   fmt::format("Cannot create project primitives directory '{}': {}",
                                               toNormalizedUtf8(destDir), ec.message()));
        }

        if (!fs::copy_file(sourceFile, destFile, fs::copy_options::none, ec) || ec)
        {
            throw Error::Exception(Error::Code::IO,
                                   fmt::format("Cannot copy primitive '{}' to '{}': {}",
                                               toNormalizedUtf8(sourceFile), toNormalizedUtf8(destFile), ec.message()));
        }

        return std::string(spec.virtualPath);
    }
}  // namespace Incubator::Editor
