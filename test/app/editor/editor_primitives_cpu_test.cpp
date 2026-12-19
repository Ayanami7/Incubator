#include "app/editor/assets/editor_primitives.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

#include "runtime/core/error/error.h"

namespace
{
    namespace fs = std::filesystem;
    using namespace Incubator::Editor;

    struct PrimitivesTempGuard
    {
        fs::path root;

        PrimitivesTempGuard()
        {
            root = fs::temp_directory_path() /
                   ("incubator_primitives_cpu_" +
                    std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            std::error_code ec;
            fs::remove_all(root, ec);
            fs::create_directories(root);
        }

        ~PrimitivesTempGuard()
        {
            std::error_code ec;
            fs::remove_all(root, ec);
        }
    };

    void writeBinary(const fs::path& filePath, std::string_view content)
    {
        fs::create_directories(filePath.parent_path());
        std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(out.is_open()) << filePath;
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
    }

    std::string readBinary(const fs::path& filePath)
    {
        std::ifstream in(filePath, std::ios::binary);
        EXPECT_TRUE(in.is_open()) << filePath;
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    TEST(EditorPrimitivesCpuTest, CopiesOnceAndReusesExistingProjectAssetWithoutOverwriting)
    {
        PrimitivesTempGuard guard;
        const fs::path engineAssets = guard.root / "engine_assets";
        const fs::path projectAssets = guard.root / "project_assets";
        fs::create_directories(projectAssets);
        writeBinary(engineAssets / "primitives/cube.glb", "ENGINE_CUBE_V1");

        // 首次调用按需创建 primitives/ 目录并复制原型。
        const std::string virtualPath =
            ensureProjectPrimitiveAsset(engineAssets, projectAssets, PrimitiveKind::Cube);
        EXPECT_EQ(virtualPath, "primitives/cube.glb");
        EXPECT_EQ(readBinary(projectAssets / "primitives/cube.glb"), "ENGINE_CUBE_V1");

        // 模拟用户替换项目内同名几何体；二次调用应幂等复用而不覆写。
        writeBinary(projectAssets / "primitives/cube.glb", "USER_CUSTOM_CUBE");
        writeBinary(engineAssets / "primitives/cube.glb", "ENGINE_CUBE_V2");
        const std::string reusedPath =
            ensureProjectPrimitiveAsset(engineAssets, projectAssets, PrimitiveKind::Cube);
        EXPECT_EQ(reusedPath, "primitives/cube.glb");
        EXPECT_EQ(readBinary(projectAssets / "primitives/cube.glb"), "USER_CUSTOM_CUBE");
    }

    TEST(EditorPrimitivesCpuTest, RejectsMissingSourceOrDirectoryCollision)
    {
        PrimitivesTempGuard guard;
        const fs::path engineAssets = guard.root / "engine_assets";
        const fs::path projectAssets = guard.root / "project_assets";
        fs::create_directories(engineAssets / "primitives");
        fs::create_directories(projectAssets);

        // 源原型缺失时抛出 IO 异常。
        EXPECT_THROW(
            (void)ensureProjectPrimitiveAsset(engineAssets, projectAssets, PrimitiveKind::Sphere),
            Incubator::Error::Exception);

        // 目标路径被同名目录占用时抛出 IO 异常。
        writeBinary(engineAssets / "primitives/torus.glb", "ENGINE_TORUS");
        fs::create_directories(projectAssets / "primitives/torus.glb");
        EXPECT_THROW(
            (void)ensureProjectPrimitiveAsset(engineAssets, projectAssets, PrimitiveKind::Torus),
            Incubator::Error::Exception);
    }

    TEST(EditorPrimitivesCpuTest, ListsAllFiveStandardPrimitives)
    {
        const auto& list = builtinPrimitives();
        ASSERT_EQ(list.size(), 5u);
        EXPECT_EQ(primitiveSpec(PrimitiveKind::Cube).virtualPath, "primitives/cube.glb");
        EXPECT_EQ(primitiveSpec(PrimitiveKind::Sphere).virtualPath, "primitives/sphere.glb");
        EXPECT_EQ(primitiveSpec(PrimitiveKind::Plane).virtualPath, "primitives/plane.glb");
        EXPECT_EQ(primitiveSpec(PrimitiveKind::Cylinder).virtualPath, "primitives/cylinder.glb");
        EXPECT_EQ(primitiveSpec(PrimitiveKind::Torus).virtualPath, "primitives/torus.glb");
    }
}  // namespace
