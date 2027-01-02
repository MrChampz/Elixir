#include <gtest/gtest.h>

#include <Engine/Camera/PerspectiveCamera.h>
#include <Engine/Renderer/SceneView.h>

using namespace Elixir;
using namespace Elixir::Renderer;

TEST(SceneViewTest, CopiesTheCameraState)
{
    PerspectiveCamera camera(60.0f, 2.0f, 0.1f, 100.0f);
    camera.SetPosition({ 1.0f, 2.0f, 3.0f });

    const auto view = CreateSceneView(camera);

    EXPECT_EQ(view.ViewMatrix, camera.GetViewMatrix());
    EXPECT_EQ(view.ProjectionMatrix, camera.GetProjectionMatrix());
    EXPECT_EQ(view.ViewProjectionMatrix, camera.GetViewProjectionMatrix());
    EXPECT_EQ(view.Position, camera.GetPosition());
}

TEST(SceneViewTest, KeepsItsValuesWhenTheCameraChanges)
{
    PerspectiveCamera camera(60.0f, 2.0f, 0.1f, 100.0f);
    const auto viewMatrix = camera.GetViewMatrix();
    const auto viewProjectionMatrix = camera.GetViewProjectionMatrix();
    const auto position = camera.GetPosition();

    const auto view = CreateSceneView(camera);
    camera.SetPosition({ 4.0f, 5.0f, 6.0f });

    ASSERT_NE(camera.GetViewMatrix(), viewMatrix);
    EXPECT_EQ(view.ViewMatrix, viewMatrix);
    EXPECT_EQ(view.ViewProjectionMatrix, viewProjectionMatrix);
    EXPECT_EQ(view.Position, position);
}

TEST(SceneViewTest, HasAnOpaqueBlackBackgroundByDefault)
{
    const PerspectiveCamera camera(60.0f, 2.0f, 0.1f, 100.0f);
    const glm::vec4 black{ 0.0f, 0.0f, 0.0f, 1.0f };

    EXPECT_EQ(SSceneView{}.BackgroundColor, black);
    EXPECT_EQ(CreateSceneView(camera).BackgroundColor, black);
}

TEST(SceneViewTest, SeesWhatIsInFrontOfTheCamera)
{
    PerspectiveCamera camera(60.0f, 2.0f, 0.1f, 100.0f);
    camera.SetPosition({ 50.0f, 0.0f, 0.0f });

    const auto view = CreateSceneView(camera);

    const SWorldBounds front{ .Center = { 50.0, 0.0, -10.0 }, .Extent = glm::dvec3(1.0) };
    const SWorldBounds behind{ .Center = { 50.0, 0.0, 10.0 }, .Extent = glm::dvec3(1.0) };
    EXPECT_TRUE(view.ViewFrustum.Intersects(front));
    EXPECT_FALSE(view.ViewFrustum.Intersects(behind));
}
