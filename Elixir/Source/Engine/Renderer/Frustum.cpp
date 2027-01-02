#include "epch.h"
#include "Frustum.h"

namespace Elixir::Renderer
{
    SWorldBounds TransformBounds(const SMeshBounds& bounds, const glm::dmat4& transform)
    {
        const auto min = glm::dvec3(bounds.Min);
        const auto max = glm::dvec3(bounds.Max);
        const auto extent = (max - min) * 0.5;

        return {
            .Center = glm::dvec3(transform * glm::dvec4((min + max) * 0.5, 1.0)),
            .Extent = glm::abs(glm::dvec3(transform[0])) * extent.x +
                glm::abs(glm::dvec3(transform[1])) * extent.y +
                glm::abs(glm::dvec3(transform[2])) * extent.z
        };
    }

    Frustum::Frustum(const glm::mat4& viewProjection)
    {
        const auto rows = glm::transpose(glm::dmat4(viewProjection));

        // A visible point has -w <= x <= w, -w <= y <= w and 0 <= z <= w in clip space.
        const std::array planes{
            rows[3] + rows[0],
            rows[3] - rows[0],
            rows[3] + rows[1],
            rows[3] - rows[1],
            rows[2],
            rows[3] - rows[2]
        };

        for (size_t i = 0; i < planes.size(); ++i)
        {
            const auto normal = glm::dvec3(planes[i]);
            m_Planes[i] = {
                .Normal = normal,
                .AbsoluteNormal = glm::abs(normal),
                .Distance = planes[i].w
            };
        }
    }

    bool Frustum::Intersects(const SWorldBounds& bounds) const
    {
        for (const auto& plane : m_Planes)
        {
            // Measure the corner of the box that is farthest along the normal.
            const auto distance = glm::dot(plane.Normal, bounds.Center) +
                glm::dot(plane.AbsoluteNormal, bounds.Extent) + plane.Distance;

            if (distance < 0.0)
                return false;
        }

        return true;
    }
}
