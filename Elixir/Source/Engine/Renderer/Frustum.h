#pragma once

#include <Engine/Mesh/Mesh.h>

namespace Elixir::Renderer
{
    /** @brief Defines an axis-aligned box in world space. */
    struct SWorldBounds
    {
        /** Center of the box. */
        glm::dvec3 Center{ 0.0 };

        /** Distance from the center to each face. */
        glm::dvec3 Extent{ 0.0 };
    };

    /**
     * @brief Calculates a world-space box that contains a transformed mesh.
     * @param bounds Box of the mesh in mesh-local space.
     * @param transform Transforms mesh-local space to world space.
     */
    ELIXIR_API SWorldBounds TransformBounds(
        const SMeshBounds& bounds,
        const glm::dmat4& transform
    );

    /** @brief Describes the volume that a view can see. */
    class ELIXIR_API Frustum final
    {
    public:
        /**
         * @brief Creates the volume of a perspective or orthographic view.
         * @param viewProjection Transforms world space to clip space, where the visible depth
         * goes from 0 to w.
         */
        explicit Frustum(const glm::mat4& viewProjection);

        /**
         * @brief Checks whether a box can be visible.
         *
         * The check is fast and never rejects a visible box. It can accept a box that is
         * close to a corner of the volume but outside it.
         *
         * @param bounds Box to check.
         * @return False when the whole box is outside the volume.
         */
        bool Intersects(const SWorldBounds& bounds) const;

    private:
        struct SPlane
        {
            // Points to the visible side. Its length does not matter to the check.
            glm::dvec3 Normal;
            glm::dvec3 AbsoluteNormal;
            double Distance = 0.0;
        };

        std::array<SPlane, 6> m_Planes;
    };
}
