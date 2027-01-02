#include <gtest/gtest.h>
#include <glm/gtc/matrix_transform.hpp>

#include <Engine/Mesh/StaticMesh.h>
#include <Engine/Renderer/Scene.h>

#include "../Graphics/TestGraphicsContext.h"

using namespace Elixir;
using namespace Elixir::Renderer;

namespace
{
    /** @brief Keeps render tasks until the test runs them, as a busy rendering thread does. */
    class QueuedGraphicsContext final : public TestGraphicsContext
    {
    public:
        bool EnqueueRenderTask(std::function<void()> task) const override
        {
            m_Tasks.push_back(std::move(task));
            return true;
        }

        /** @brief Runs the queued tasks in order. */
        void RunTasks()
        {
            for (const auto& task : std::exchange(m_Tasks, {})) task();
        }

        /** @brief Returns the number of tasks that have not run. */
        size_t GetTaskCount() const { return m_Tasks.size(); }

    private:
        mutable std::vector<std::function<void()>> m_Tasks;
    };

    /**
     * @brief Creates a mesh reference that has an identity but no contents.
     *
     * A scene only stores its meshes, so these tests need no geometry or GPU.
     */
    Ref<const StaticMesh> CreateFakeMesh()
    {
        const auto owner = CreateRef<int>(0);
        return { owner, reinterpret_cast<const StaticMesh*>(owner.get()) };
    }

    /**
     * @brief Creates an object with a box of two units, so the scene does not read its mesh.
     * @param transform Transforms mesh-local space to world space.
     * @param mesh Mesh of the object.
     */
    SSceneObject CreateObject(
        const glm::dmat4& transform = glm::dmat4(1.0),
        Ref<const StaticMesh> mesh = CreateFakeMesh()
    )
    {
        return {
            .Mesh = std::move(mesh),
            .Transform = transform,
            .LocalBounds = SMeshBounds{ glm::vec3(-1.0f), glm::vec3(1.0f) }
        };
    }

    /**
     * @brief Creates a transform that only moves an object.
     * @param x World-space position on the X axis.
     */
    glm::dmat4 MoveTo(const double x)
    {
        return glm::translate(glm::dmat4(1.0), { x, 0.0, 0.0 });
    }

    class SceneTest : public testing::Test
    {
    protected:
        QueuedGraphicsContext m_Context;
        Scene m_Scene{ m_Context };
    };
}

TEST_F(SceneTest, AppliesChangesWhenTheRenderingThreadRunsThem)
{
    const auto mesh = CreateFakeMesh();
    const auto object = m_Scene.AddObject(CreateObject(MoveTo(1.0), mesh));

    ASSERT_TRUE(m_Scene.Contains(object));
    EXPECT_TRUE(m_Scene.GetData().Objects.empty());

    m_Context.RunTasks();
    ASSERT_EQ(m_Scene.GetData().Objects.size(), 1);
    EXPECT_EQ(m_Scene.GetData().Objects[object.Index].Mesh, mesh);
    EXPECT_EQ(m_Scene.GetData().Objects[object.Index].Transform, MoveTo(1.0));

    m_Scene.SetTransform(object, MoveTo(2.0));
    EXPECT_EQ(m_Scene.GetData().Objects[object.Index].Transform, MoveTo(1.0));

    m_Context.RunTasks();
    EXPECT_EQ(m_Scene.GetData().Objects[object.Index].Transform, MoveTo(2.0));
}

TEST_F(SceneTest, RejectsTheHandleOfARemovedObject)
{
    const auto first = m_Scene.AddObject(CreateObject());
    m_Scene.RemoveObject(first);
    EXPECT_FALSE(m_Scene.Contains(first));

    const auto mesh = CreateFakeMesh();
    const auto second = m_Scene.AddObject(CreateObject(MoveTo(1.0), mesh));
    ASSERT_EQ(second.Index, first.Index);
    EXPECT_NE(second.Generation, first.Generation);

    m_Scene.SetTransform(first, MoveTo(5.0));
    m_Scene.RemoveObject(first);
    m_Context.RunTasks();

    EXPECT_TRUE(m_Scene.Contains(second));
    EXPECT_EQ(m_Scene.GetData().Objects[second.Index].Mesh, mesh);
    EXPECT_EQ(m_Scene.GetData().Objects[second.Index].Transform, MoveTo(1.0));
}

TEST_F(SceneTest, QueuesOneChangeForEachBatch)
{
    const std::array objects{
        CreateObject(MoveTo(1.0)),
        SSceneObject{},
        CreateObject(MoveTo(3.0))
    };
    const auto handles = m_Scene.AddObjects(objects);
    EXPECT_EQ(m_Context.GetTaskCount(), 1);
    ASSERT_EQ(handles.size(), 3);
    EXPECT_TRUE(m_Scene.Contains(handles[0]));
    EXPECT_FALSE(handles[1].IsValid());
    EXPECT_TRUE(m_Scene.Contains(handles[2]));

    const std::array transforms{
        SSceneObjectTransform{ handles[0], MoveTo(10.0) },
        SSceneObjectTransform{ handles[1], MoveTo(20.0) },
        SSceneObjectTransform{ handles[2], MoveTo(30.0) }
    };
    m_Scene.SetTransforms(transforms);
    EXPECT_EQ(m_Context.GetTaskCount(), 2);

    m_Context.RunTasks();
    EXPECT_EQ(m_Scene.GetData().Objects[handles[0].Index].Transform, MoveTo(10.0));
    EXPECT_EQ(m_Scene.GetData().Objects[handles[2].Index].Transform, MoveTo(30.0));

    m_Scene.RemoveObjects(handles);
    EXPECT_EQ(m_Context.GetTaskCount(), 1);
    m_Context.RunTasks();
    EXPECT_FALSE(m_Scene.GetData().Objects[handles[0].Index].Mesh);
    EXPECT_FALSE(m_Scene.GetData().Objects[handles[2].Index].Mesh);
}

TEST_F(SceneTest, IgnoresChangesWithoutValidData)
{
    EXPECT_FALSE(m_Scene.AddObject({}).IsValid());
    EXPECT_TRUE(m_Scene.AddObjects({}).empty());
    m_Scene.SetTransforms({});
    m_Scene.RemoveObjects({});
    m_Scene.RemoveObject({});
    m_Scene.SetEnvironment({});
    m_Scene.SetDirectionalLight({ .Direction = glm::vec3(0.0f) });

    EXPECT_EQ(m_Context.GetTaskCount(), 0);
}

TEST_F(SceneTest, KeepsAMeshUntilItsRemovalRuns)
{
    std::weak_ptr<const StaticMesh> mesh;
    SHandle<SSceneObject> object;
    {
        const auto created = CreateFakeMesh();
        mesh = created;
        object = m_Scene.AddObject(CreateObject(MoveTo(0.0), created));
    }
    m_Context.RunTasks();

    m_Scene.RemoveObject(object);
    EXPECT_FALSE(mesh.expired());

    m_Context.RunTasks();
    EXPECT_TRUE(mesh.expired());
}

TEST_F(SceneTest, KeepsThePrecisionOfDistantObjects)
{
    constexpr auto distant = 10'000'000.001;
    const auto object = m_Scene.AddObject(CreateObject(MoveTo(distant)));
    m_Context.RunTasks();

    EXPECT_EQ(m_Scene.GetData().Objects[object.Index].Transform[3].x, distant);
}

TEST_F(SceneTest, KeepsTheWorldBoundsOfEachObject)
{
    const std::array objects{ CreateObject(MoveTo(1.0)), CreateObject(MoveTo(3.0)) };
    const auto handles = m_Scene.AddObjects(objects);
    m_Context.RunTasks();

    const auto& bounds = m_Scene.GetData().Bounds;
    ASSERT_EQ(bounds.size(), 2);
    EXPECT_EQ(bounds[handles[0].Index].Center, glm::dvec3(1.0, 0.0, 0.0));
    EXPECT_EQ(bounds[handles[0].Index].Extent, glm::dvec3(1.0));
    EXPECT_EQ(bounds[handles[1].Index].Center, glm::dvec3(3.0, 0.0, 0.0));

    m_Scene.SetTransform(handles[0], glm::scale(MoveTo(5.0), glm::dvec3(2.0)));
    m_Context.RunTasks();
    EXPECT_EQ(bounds[handles[0].Index].Center, glm::dvec3(5.0, 0.0, 0.0));
    EXPECT_EQ(bounds[handles[0].Index].Extent, glm::dvec3(2.0));
    EXPECT_EQ(bounds[handles[1].Index].Center, glm::dvec3(3.0, 0.0, 0.0));
}

TEST(SceneLifetimeTest, CanBeDestroyedBeforeItsChangesRun)
{
    QueuedGraphicsContext context;
    {
        Scene scene(context);
        const auto object = scene.AddObject(CreateObject());
        scene.SetTransform(object, MoveTo(1.0));
        scene.RemoveObject(object);
    }
    context.RunTasks();
    EXPECT_EQ(context.GetTaskCount(), 0);
}
