#include <gtest/gtest.h>

#include "runtime/core/error/error.h"
#include "runtime/model/model_reference.h"

namespace
{
    using namespace Incubator;

    TEST(ModelReferenceCpuTest, CanonicalizesPathPreservesOptionsAndComparesValues)
    {
        Model::PrepareOptions options;
        options.mipMode = Render::TextureMipMode::FullChain;
        options.sampler = {Render::TextureFilter::Nearest, Render::TextureFilter::Linear, Render::MipFilter::Nearest};
        options.shading = Render::ShadingMode::Pbr;

        const Model::ModelReference canonical("./models\\nested/../Avocado.gltf", options);
        const Model::ModelReference rootRelative("/MODELS/AVOCADO.GLTF", options);
        EXPECT_EQ(canonical.path(), "models/avocado.gltf");
        EXPECT_EQ(canonical.options(), options);
        EXPECT_EQ(canonical, rootRelative);

        Model::PrepareOptions otherOptions = options;
        otherOptions.shading = Render::ShadingMode::Lambert;
        const Model::ModelReference differentOptions("models/avocado.gltf", otherOptions);
        EXPECT_NE(canonical, differentOptions);
    }

    TEST(ModelReferenceCpuTest, RejectsInvalidOptionsAndVirtualPaths)
    {
        const auto expectRenderError = [](std::string_view path, Model::PrepareOptions options) {
            try
            {
                (void)Model::ModelReference(path, options);
                FAIL() << "Expected RENDER Error::Exception";
            }
            catch (const Error::Exception& error)
            {
                EXPECT_EQ(error.code(), Error::Code::RENDER);
            }
        };

        for (const std::string_view badPath :
             {std::string_view(""), std::string_view("../escape.gltf"), std::string_view("models/../../escape.gltf"),
              std::string_view("C:/abs/model.gltf"), std::string_view("\\\\server\\share\\model.gltf"),
              std::string_view("models\0hidden.gltf", 18), std::string_view("\xFF\xFE/bad.gltf")})
        {
            expectRenderError(badPath, {});
        }

        {
            Model::PrepareOptions invalidMip;
            invalidMip.mipMode = static_cast<Render::TextureMipMode>(99);
            expectRenderError("models/car.gltf", invalidMip);
        }
        {
            Model::PrepareOptions invalidMin;
            invalidMin.sampler.minFilter = static_cast<Render::TextureFilter>(99);
            expectRenderError("models/car.gltf", invalidMin);
        }
        {
            Model::PrepareOptions invalidMag;
            invalidMag.sampler.magFilter = static_cast<Render::TextureFilter>(99);
            expectRenderError("models/car.gltf", invalidMag);
        }
        {
            Model::PrepareOptions invalidMipFilter;
            invalidMipFilter.sampler.mipFilter = static_cast<Render::MipFilter>(99);
            expectRenderError("models/car.gltf", invalidMipFilter);
        }
        {
            Model::PrepareOptions invalidShading;
            invalidShading.shading = static_cast<Render::ShadingMode>(99);
            expectRenderError("models/car.gltf", invalidShading);
        }
    }
}  // namespace
