#pragma once

#include <Engine/Mesh/MeshLighting.h>
#include <Engine/Renderer/Frustum.h>

namespace Elixir { class Camera; }

namespace Elixir::Renderer
{
    /**
     * @brief Describes the point of view used to render a scene in one frame.
     *
     * The view is a copy, so it does not follow later changes of the camera.
     */
    struct SSceneView
    {
        /** Transforms world space to view space. */
        glm::mat4 ViewMatrix{ 1.0f };

        /** Transforms view space to clip space. */
        glm::mat4 ProjectionMatrix{ 1.0f };

        /** Transforms world space to clip space. */
        glm::mat4 ViewProjectionMatrix{ 1.0f };

        /** Position of the viewer in world space. */
        glm::vec3 Position{ 0.0f };

        /**
         * Volume that the view can see. Create it again when ViewProjectionMatrix changes,
         * because they must match.
         */
        Frustum ViewFrustum{ glm::mat4(1.0f) };

        /** Linear RGBA color shown where the scene draws nothing. */
        glm::vec4 BackgroundColor{ 0.0f, 0.0f, 0.0f, 1.0f };

        /** Surface lighting contribution to display for diagnostics. */
        ESurfaceDebugView DebugView = ESurfaceDebugView::Composite;
    };

    /**
     * @brief Creates a view with the current state of a camera.
     *
     * The view keeps the default background color, which the caller can replace.
     *
     * @param camera Camera that supplies the matrices and the position.
     * @return A view that does not depend on the camera after this call.
     */
    ELIXIR_API SSceneView CreateSceneView(const Camera& camera);
}
