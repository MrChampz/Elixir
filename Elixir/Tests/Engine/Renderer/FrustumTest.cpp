#include <gtest/gtest.h>
#include <glm/gtc/matrix_transform.hpp>

#include <Engine/Camera/PerspectiveCamera.h>
#include <Engine/Renderer/Frustum.h>

using namespace Elixir;
using namespace Elixir::Renderer;

namespace
{
    /**
     * @brief Creates a box with sides of two units.
     * @param center Center of the box in world space.
     */
    SWorldBounds CreateBox(const glm::dvec3& center)
    {
        return { .Center = center, .Extent = glm::dvec3(1.0) };
    }

    /** @brief Creates the volume of a camera at the origin that looks along negative Z. */
    Frustum CreateFrustum()
    {
        auto projection = glm::perspective(glm::radians(90.0f), 1.0f, 0.1f, 100.0f);
        projection[1][1] *= -1.0f;
        return Frustum(projection);
    }
}

TEST(FrustumTest, AcceptsBoxesThatTouchTheView)
{
    const auto frustum = CreateFrustum();

    EXPECT_TRUE(frustum.Intersects(CreateBox({ 0.0, 0.0, -10.0 })));
    EXPECT_TRUE(frustum.Intersects(CreateBox({ 0.0, 0.0, 0.0 })));
    EXPECT_TRUE(frustum.Intersects(CreateBox({ 0.0, 0.0, -100.5 })));

    // At a depth of 10 units, this view is 10 units wide on each side.
    EXPECT_TRUE(frustum.Intersects(CreateBox({ 10.5, 0.0, -10.0 })));
    EXPECT_TRUE(frustum.Intersects(CreateBox({ -10.5, 0.0, -10.0 })));
    EXPECT_TRUE(frustum.Intersects(CreateBox({ 0.0, 10.5, -10.0 })));
    EXPECT_TRUE(frustum.Intersects(CreateBox({ 0.0, -10.5, -10.0 })));

    EXPECT_TRUE(frustum.Intersects({ .Extent = glm::dvec3(1'000.0) }));
}

TEST(FrustumTest, RejectsBoxesOutsideEachPlane)
{
    const auto frustum = CreateFrustum();

    EXPECT_FALSE(frustum.Intersects(CreateBox({ 13.0, 0.0, -10.0 })));
    EXPECT_FALSE(frustum.Intersects(CreateBox({ -13.0, 0.0, -10.0 })));
    EXPECT_FALSE(frustum.Intersects(CreateBox({ 0.0, 13.0, -10.0 })));
    EXPECT_FALSE(frustum.Intersects(CreateBox({ 0.0, -13.0, -10.0 })));
    EXPECT_FALSE(frustum.Intersects(CreateBox({ 0.0, 0.0, 2.0 })));
    EXPECT_FALSE(frustum.Intersects(CreateBox({ 0.0, 0.0, -102.0 })));
}

TEST(FrustumTest, FollowsTheCamera)
{
    PerspectiveCamera camera(90.0f, 1.0f, 0.1f, 100.0f);
    camera.SetPosition({ 50.0f, 0.0f, 0.0f });

    const Frustum frustum(camera.GetViewProjectionMatrix());
    const auto forward = glm::dvec3(camera.GetForwardDirection());
    const auto position = glm::dvec3(camera.GetPosition());

    EXPECT_TRUE(frustum.Intersects(CreateBox(position + forward * 10.0)));
    EXPECT_FALSE(frustum.Intersects(CreateBox(position - forward * 10.0)));
}

TEST(FrustumTest, AcceptsBoxesWithoutALimit)
{
    constexpr auto limit = std::numeric_limits<float>::max();
    const auto rotation = glm::rotate(glm::dmat4(1.0), 0.5, glm::dvec3(0.0, 1.0, 0.0));
    const auto bounds = TransformBounds({ glm::vec3(-limit), glm::vec3(limit) }, rotation);

    EXPECT_TRUE(CreateFrustum().Intersects(bounds));
}

TEST(FrustumTest, TransformsBoundsToAContainingBox)
{
    const SMeshBounds bounds{ { -1.0f, -2.0f, 0.0f }, { 3.0f, 2.0f, 2.0f } };

    auto transform = glm::translate(glm::dmat4(1.0), glm::dvec3(10.0, 0.0, 0.0));
    transform = glm::rotate(transform, glm::radians(30.0), glm::dvec3(0.3, 1.0, 0.2));
    transform = glm::scale(transform, glm::dvec3(-2.0, 1.0, 0.5));
    const auto world = TransformBounds(bounds, transform);

    auto min = glm::dvec3(std::numeric_limits<double>::max());
    auto max = -min;
    for (const auto x : { bounds.Min.x, bounds.Max.x })
    {
        for (const auto y : { bounds.Min.y, bounds.Max.y })
        {
            for (const auto z : { bounds.Min.z, bounds.Max.z })
            {
                const auto corner = glm::dvec3(transform * glm::dvec4(x, y, z, 1.0));
                min = glm::min(min, corner);
                max = glm::max(max, corner);
            }
        }
    }

    for (int axis = 0; axis < 3; ++axis)
    {
        EXPECT_NEAR(world.Center[axis] - world.Extent[axis], min[axis], 1e-9);
        EXPECT_NEAR(world.Center[axis] + world.Extent[axis], max[axis], 1e-9);
    }
}
