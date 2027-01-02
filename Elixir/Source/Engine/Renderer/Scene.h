#pragma once

#include <Engine/Core/Handle.h>
#include <Engine/Mesh/MeshLighting.h>
#include <Engine/Renderer/Frustum.h>

namespace Elixir
{
    class GraphicsContext;
    class StaticMesh;
}

namespace Elixir::Renderer
{
    /** @brief Describes one object that a scene draws. */
    struct SSceneObject
    {
        /** Geometry and materials of the object. The scene keeps the mesh alive. */
        Ref<const StaticMesh> Mesh;

        /**
         * Transforms mesh-local space to world space. It uses double precision so that
         * objects far from the origin keep their exact position.
         */
        glm::dmat4 Transform{ 1.0 };

        /**
         * Box that contains the object in mesh-local space. Views skip the object when this
         * box is outside them. Leave it empty to use the bounds of the mesh. In that case, an
         * object whose materials move vertices is never skipped, because its size is unknown.
         */
        std::optional<SMeshBounds> LocalBounds;
    };

    /** @brief Describes a new transform for one object of a scene. */
    struct SSceneObjectTransform
    {
        /** Object to move. */
        SHandle<SSceneObject> Object;

        /** Transforms mesh-local space to world space. */
        glm::dmat4 Transform{ 1.0 };
    };

    /** @brief Stores the contents of a scene that the rendering thread draws. */
    struct SSceneData
    {
        /** Objects indexed by their handles. A slot without an object has no mesh. */
        std::vector<SSceneObject> Objects;

        /** World-space box of each object, at the same index as the object. */
        std::vector<SWorldBounds> Bounds;

        /** Light and environment shared by all objects. */
        SMeshLighting Lighting;
    };

    /**
     * @brief Keeps the objects, the light and the environment to draw between frames.
     *
     * Change the scene only when something changes: an object that stays still has no cost
     * here. Each change is queued for the rendering thread. A frame sees all changes made
     * before it was queued and none made after it. A skipped frame loses no changes.
     *
     * The scene does not know about cameras. One scene can be drawn from several views.
     * Change a scene only from the thread that queues its frames. The render queue does not
     * keep the order of tasks that come from different threads, even when they synchronize.
     *
     * Before destroying a scene, wait for the queued frames that draw it. Queued changes do
     * not need this wait, because they keep the contents alive.
     */
    class ELIXIR_API Scene final
    {
    public:
        /**
         * @brief Creates an empty scene, without an environment.
         * @param context Graphics context whose rendering thread draws the scene. It must
         * outlive the scene.
         */
        explicit Scene(const GraphicsContext& context);

        Scene(const Scene&) = delete;
        Scene& operator=(const Scene&) = delete;

        /**
         * @brief Adds one object.
         * @param object Object to add. An object without a mesh logs an error.
         * @return Handle of the object, or an invalid handle when it was not added.
         */
        SHandle<SSceneObject> AddObject(const SSceneObject& object);

        /**
         * @brief Adds several objects with a single change.
         * @param objects Objects to add. An object without a mesh logs an error.
         * @return One handle for each object, in the same order. The handle is invalid when
         * the object was not added.
         */
        std::vector<SHandle<SSceneObject>> AddObjects(std::span<const SSceneObject> objects);

        /**
         * @brief Moves one object.
         * @param object Object to move. A handle without an object logs an error.
         * @param transform Transforms mesh-local space to world space.
         */
        void SetTransform(SHandle<SSceneObject> object, const glm::dmat4& transform);

        /**
         * @brief Moves several objects with a single change.
         * @param transforms New transforms. A handle without an object logs an error and does
         * not affect the others.
         */
        void SetTransforms(std::span<const SSceneObjectTransform> transforms);

        /**
         * @brief Removes one object and invalidates its handle.
         * @param object Object to remove. A handle without an object logs an error.
         */
        void RemoveObject(SHandle<SSceneObject> object);

        /**
         * @brief Removes several objects with a single change and invalidates their handles.
         * @param objects Objects to remove. A handle without an object logs an error and does
         * not affect the others.
         */
        void RemoveObjects(std::span<const SHandle<SSceneObject>> objects);

        /**
         * @brief Replaces the image-based lighting of the scene.
         *
         * The objects are drawn only after the scene receives an environment.
         *
         * @param environment Environment with all its textures and its sampler. An incomplete
         * environment logs an error and changes nothing.
         */
        void SetEnvironment(const SSurfaceEnvironment& environment);

        /**
         * @brief Replaces the directional light of the scene.
         * @param light Light with a nonzero direction. A zero direction logs an error and
         * changes nothing.
         */
        void SetDirectionalLight(const SDirectionalLight& light);

        /**
         * @brief Checks whether a handle identifies an object of this scene.
         * @param object Handle to check.
         */
        bool Contains(SHandle<SSceneObject> object) const;

        /**
         * @brief Returns the contents that the rendering thread draws.
         * @pre The caller runs on the rendering thread.
         */
        const SSceneData& GetData() const { return *m_Data; }

    private:
        struct SSlot
        {
            uint32_t Generation = 0;
            bool Occupied = false;
        };

        /** @brief Occupies a free slot, or a new one when none is free. */
        SHandle<SSceneObject> AcquireSlot();

        // The thread that changes the scene owns the slots, so it gets handles at once.
        std::vector<SSlot> m_Slots;
        std::vector<uint32_t> m_FreeSlots;

        // Only the rendering thread uses the contents. Queued changes keep them alive.
        Ref<SSceneData> m_Data;

        const GraphicsContext& m_Context;
    };
}
