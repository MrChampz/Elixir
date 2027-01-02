#include "epch.h"
#include "SceneView.h"

#include <Engine/Camera/Camera.h>

namespace Elixir::Renderer
{
    SSceneView CreateSceneView(const Camera& camera)
    {
        const auto viewProjectionMatrix = camera.GetViewProjectionMatrix();
        return {
            .ViewMatrix = camera.GetViewMatrix(),
            .ProjectionMatrix = camera.GetProjectionMatrix(),
            .ViewProjectionMatrix = viewProjectionMatrix,
            .Position = camera.GetPosition(),
            .ViewFrustum = Frustum(viewProjectionMatrix)
        };
    }
}
