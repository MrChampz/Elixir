#pragma once

#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/GraphicsContext.h>
#include <Engine/Mesh/GeometryAllocation.h>
#include <Engine/Mesh/StaticMesh.h>

namespace Elixir
{
    struct SStaticMeshData;
    struct SSkeletalMeshData;

    /** @brief Defines the fixed capacity of one geometry pool. */
    struct SGeometryPoolConfig
    {
        uint32_t VertexCapacity = 4'000'000;

        /** Maximum index count; zero disables index buffer creation and indexed allocations. */
        uint32_t IndexCapacity = 12'000'000;

        /** Byte stride of source or output vertices; the default is the Surface layout. */
        uint32_t VertexStride = sizeof(SStaticMeshVertex);

        /**
         * Vertex buffer roles, including VertexBuffer. The pool adds transfer source and
         * destination usages.
         */
        EBufferUsage VertexUsage = EBufferUsage::VertexBuffer;
    };

    /**
     * @brief Owns shared GPU geometry buffers for upload, compute, and drawing.
     *
     * An index buffer is optional. Vertex-only uploads and allocations work in either mode.
     * Geometry remains valid until all submitted draws using it complete.
     *
     * Allocate, Get, Upload, and allocation release can run on different threads. Upload
     * publishes the vertex copy and returns without waiting for the GPU. Later frames and
     * uploads wait for that copy on the GPU. Reset has its own precondition.
     */
    class ELIXIR_API GeometryPool final
    {
        friend class GeometryAllocation;

    public:
        /**
         * @brief Create shared GPU buffers with the configured vertex stride.
         * @param context Graphics context that owns the buffers.
         * @param config Capacity of the shared buffers.
         */
        explicit GeometryPool(
            const GraphicsContext& context,
            SGeometryPoolConfig config = {}
        );

        /**
         * @brief Upload static source geometry matching the pool vertex stride.
         * @param data Source vertices and optional section-local triangle indices.
         * @return An owning allocation, or an empty allocation for invalid data or upload
         * failure.
         * @pre See GraphicsContext::Upload() for the locks that the caller must not hold.
         */
        GeometryAllocation Upload(const SStaticMeshData& data);

        /**
         * @brief Upload skeletal source geometry matching the pool vertex stride.
         * @param data Source vertices and optional section-local triangle indices.
         * @return An owning allocation, or an empty allocation for invalid data or upload
         * failure.
         * @pre See GraphicsContext::Upload() for the locks that the caller must not hold.
         */
        GeometryAllocation Upload(const SSkeletalMeshData& data);

        /**
         * @brief Reserve geometry without uploading vertices.
         * @param vertexCount Nonzero number of vertices to reserve.
         * @param indexCount Indices to reserve; zero reserves none. Nonzero requires index
         * capacity.
         * @return An allocation, or an empty allocation for invalid input or insufficient
         * capacity.
         */
        GeometryAllocation Allocate(uint32_t vertexCount, uint32_t indexCount = 0);

        /**
         * @brief Invalidate all allocations and reuse their storage.
         * @pre All GPU work using this pool completed, including work in other frame slots.
         */
        void Reset() const;

        /**
         * @brief Check whether the vertex buffer and any configured index buffer were created.
         */
        bool IsValid() const;

        /**
         * @brief Get a copy of the geometry metadata for a live handle.
         * @param handle Allocation handle to resolve.
         * @return Geometry metadata, or no value for an invalid or expired handle.
         */
        std::optional<SGeometry> Get(SHandle<SGeometry> handle) const;

        /** @brief Get the shared vertex buffer. */
        const Ref<VertexBuffer>& GetVertexBuffer() const { return m_VertexBuffer; }

        /** @brief Get the shared index buffer, or null when IndexCapacity is zero. */
        const Ref<DynamicIndexBuffer>& GetIndexBuffer() const { return m_IndexBuffer; }

        /** @brief Get the configured byte stride of vertices. */
        uint32_t GetVertexStride() const { return m_VertexStride; }

    private:
        /**
         * @brief Upload geometry bytes after checking the configured vertex stride.
         * @param vertices First source vertex byte; must not be null.
         * @param vertexCount Nonzero number of source vertices.
         * @param stride Byte stride of each source vertex; must match the pool stride.
         * @param indices Optional section-local triangle indices. Nonempty input requires index
         * capacity.
         * @return An owning allocation, or an empty allocation if validation or upload fails.
         */
        GeometryAllocation UploadData(
            const void* vertices,
            uint32_t vertexCount,
            uint32_t stride,
            std::span<const uint32_t> indices
        );

        struct SGeometryPoolRange
        {
            uint32_t Offset = 0;
            uint32_t Count = 0;
        };

        struct SGeometryPoolSlot
        {
            SGeometry Geometry;
            uint32_t Generation = 0;
            bool Allocated = false;
        };

        /** @brief Holds allocation metadata that can outlive the pool. */
        struct SGeometryPoolState
        {
            /**
             * Guards every member except the capacities, which never change after
             * construction. Do not hold it while deferring a release, because the graphics
             * context can run the release immediately.
             */
            std::mutex Mutex;

            uint32_t VertexCapacity = 0;
            uint32_t IndexCapacity = 0;
            uint32_t NextVertexOffset = 0;
            uint32_t NextIndexOffset = 0;

            std::vector<SGeometryPoolRange> FreeVertexRanges;
            std::vector<SGeometryPoolRange> FreeIndexRanges;
            std::vector<SGeometryPoolSlot> Slots;
            std::vector<uint32_t> FreeSlots;
        };

        /**
         * @brief Defer a geometry release until submitted draws finish.
         * @param handle Allocation handle to release.
         */
        void Free(SHandle<SGeometry> handle) const;

        /**
         * @brief Release a geometry range when its handle is valid.
         * @param state Pool state that owns the allocation.
         * @param handle Allocation handle to release.
         */
        static void FreeCompleted(SGeometryPoolState& state, SHandle<SGeometry> handle);

        /**
         * @brief Check whether an allocation still identifies live pool geometry.
         * @param handle Allocation handle to check.
         */
        bool IsValid(const SHandle<SGeometry>& handle) const;

        /**
         * @brief Check whether a handle identifies live geometry in a pool state.
         * @param state Pool state that owns the allocation.
         * @param handle Allocation handle to check.
         * @pre The caller holds the state mutex.
         */
        static bool IsHandleValid(
            const SGeometryPoolState& state,
            const SHandle<SGeometry>& handle
        );

        /**
         * @brief Allocate a contiguous range in a pool buffer.
         * @param freeRanges Reusable ranges updated when a range is allocated.
         * @param nextOffset End of the occupied buffer prefix, advanced when needed.
         * @param capacity Maximum number of buffer elements.
         * @param count Number of contiguous elements to reserve.
         * @return First element offset, or no value when capacity is exhausted.
         */
        static std::optional<uint32_t> AllocateRange(
            std::vector<SGeometryPoolRange>& freeRanges,
            uint32_t& nextOffset,
            uint32_t capacity,
            uint32_t count
        );

        /**
         * @brief Release a range and merge it with adjacent free ranges.
         * @param freeRanges Reusable ranges to update.
         * @param range Element range to release.
         */
        static void FreeRange(
            std::vector<SGeometryPoolRange>& freeRanges,
            SGeometryPoolRange range
        );

        Ref<SGeometryPoolState> m_State;

        Ref<VertexBuffer> m_VertexBuffer;
        uint32_t m_VertexStride = 0;
        Ref<DynamicIndexBuffer> m_IndexBuffer;
        std::vector<SGeometry> m_Geometries;
        std::vector<uint32_t> m_Generations;

        const GraphicsContext& m_GraphicsContext;
    };
}
