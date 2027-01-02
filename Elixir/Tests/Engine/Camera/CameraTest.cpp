#include <gtest/gtest.h>

#include <Engine/Camera/OrthographicCamera.h>
#include <Engine/Camera/PerspectiveCamera.h>

using namespace Elixir;

namespace
{
    /**
     * @brief Calculates the depth that a camera gives to a point.
     * @param camera Camera that projects the point.
     * @param point Point in world space.
     */
    float GetDepth(const Camera& camera, const glm::vec3& point)
    {
        const auto clip = camera.GetViewProjectionMatrix() * glm::vec4(point, 1.0f);
        return clip.z / clip.w;
    }
}

TEST(CameraTest, MapsPerspectiveDepthFromOneToZero)
{
    PerspectiveCamera camera(45.0f, 1.0f, 0.5f, 100.0f);
    EXPECT_NEAR(GetDepth(camera, { 0.0f, 0.0f, -0.5f }), 1.0f, 1e-5f);
    EXPECT_NEAR(GetDepth(camera, { 0.0f, 0.0f, -100.0f }), 0.0f, 1e-5f);

    camera.SetProjection(45.0f, 1.0f, 2.0f, 50.0f);
    camera.SetPosition({ 0.0f, 0.0f, 10.0f });
    EXPECT_NEAR(GetDepth(camera, { 0.0f, 0.0f, 8.0f }), 1.0f, 1e-5f);
    EXPECT_NEAR(GetDepth(camera, { 0.0f, 0.0f, -40.0f }), 0.0f, 1e-5f);
}

TEST(CameraTest, MapsOrthographicDepthFromOneToZero)
{
    const OrthographicCamera camera(-1.0f, 1.0f, -1.0f, 1.0f);
    EXPECT_NEAR(GetDepth(camera, { 0.0f, 0.0f, 1.0f }), 1.0f, 1e-5f);
    EXPECT_NEAR(GetDepth(camera, { 0.0f, 0.0f, 0.0f }), 0.5f, 1e-5f);
    EXPECT_NEAR(GetDepth(camera, { 0.0f, 0.0f, -1.0f }), 0.0f, 1e-5f);
}

TEST(CameraTest, SeparatesDistantPoints)
{
    const PerspectiveCamera camera(45.0f, 1.0f, 0.05f, 10'000.0f);

    const auto nearest = GetDepth(camera, { 0.0f, 0.0f, -4'000.0f });
    const auto farthest = GetDepth(camera, { 0.0f, 0.0f, -4'001.0f });
    EXPECT_GT(nearest, farthest);
}

TEST(CameraTest, MapsTheCornersOfAnOffCenterOrthographicView)
{
    const OrthographicCamera camera(100.0f, 116.0f, 0.0f, 16.0f);
    const auto& matrix = camera.GetViewProjectionMatrix();

    // Y points down in Vulkan clip space.
    const auto bottomLeft = matrix * glm::vec4(100.0f, 0.0f, 0.0f, 1.0f);
    EXPECT_NEAR(bottomLeft.x, -1.0f, 1e-5f);
    EXPECT_NEAR(bottomLeft.y, 1.0f, 1e-5f);

    const auto topRight = matrix * glm::vec4(116.0f, 16.0f, 0.0f, 1.0f);
    EXPECT_NEAR(topRight.x, 1.0f, 1e-5f);
    EXPECT_NEAR(topRight.y, -1.0f, 1e-5f);
}
