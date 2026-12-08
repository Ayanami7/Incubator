#include "runtime/scene/frustum.h"

namespace Incubator::Scene
{
    Frustum::Frustum(const Render::CameraMatrices& camera) noexcept : inner_(camera.projection * camera.view) {}

    bool Frustum::intersects(const Math::Aabb& bounds) const noexcept
    {
        return inner_.intersects(bounds);
    }
}  // namespace Incubator::Scene
