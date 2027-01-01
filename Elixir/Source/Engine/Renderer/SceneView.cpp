#include "epch.h"
#include "SceneView.h"

#include <Engine/Camera/Camera.h>

namespace Elixir::Renderer
{
    SSceneView CreateSceneView(const Camera& camera)
    {
        return {
            .ViewMatrix = camera.GetViewMatrix(),
            .ProjectionMatrix = camera.GetProjectionMatrix(),
            .ViewProjectionMatrix = camera.GetViewProjectionMatrix(),
            .Position = camera.GetPosition()
        };
    }
}
