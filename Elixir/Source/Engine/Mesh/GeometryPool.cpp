#include "epch.h"
#include "GeometryPool.h"

#include <Engine/Mesh/StaticMesh.h>
#include <Engine/Mesh/SkeletalMesh.h>
#include <Engine/Graphics/GraphicsContext.h>

namespace Elixir
{
    GeometryPool::GeometryPool(
        const GraphicsContext& context,
        const SGeometryPoolConfig config
    ) : m_State(CreateRef<SGeometryPoolState>()),
        m_GraphicsContext(context)
    {
        m_State->VertexCapacity = config.VertexCapacity;
        m_State->IndexCapacity = config.IndexCapacity;
        m_VertexStride = config.VertexStride;

        if (config.VertexCapacity == 0 ||
            config.VertexStride == 0 ||
            config.VertexStride % sizeof(uint32_t) != 0 ||
            uint64_t(config.VertexCapacity) * config.VertexStride > UINT32_MAX)
        {
            EE_CORE_ERROR(
                "GeometryPool requires nonzero vertex capacity and a word-aligned stride "
                "within the 32-bit byte range."
            )
            return;
        }

        if (!HasAnyFlags(config.VertexUsage, EBufferUsage::VertexBuffer))
        {
            EE_CORE_ERROR("GeometryPool requires the vertex buffer usage flag.")
            return;
        }

        const SBufferCreateInfo vertexInfo{
            .Buffer = SBuffer(size_t(config.VertexCapacity) * config.VertexStride),
            .Usage = config.VertexUsage | EBufferUsage::TransferSrc | EBufferUsage::TransferDst,
            .AllocationInfo = { .PreferredFlags = EMemoryProperty::DeviceLocal },
        };
        m_VertexBuffer = VertexBuffer::Create(&context, vertexInfo);

        if (config.IndexCapacity > 0)
        {
            m_IndexBuffer = DynamicIndexBuffer::Create(
                &context,
                size_t(config.IndexCapacity) * sizeof(uint32_t)
            );
        }

        if (!IsValid())
            EE_CORE_ERROR("GeometryPool failed to create its GPU buffers.")
    }

    bool GeometryPool::IsValid() const
    {
        return m_VertexBuffer && m_VertexBuffer->IsValid() &&
            (m_State->IndexCapacity == 0 || (m_IndexBuffer && m_IndexBuffer->IsValid()));
    }

    GeometryAllocation GeometryPool::Upload(const SStaticMeshData& data)
    {
        EE_PROFILE_ZONE_SCOPED()
        if (data.Vertices.size() > UINT32_MAX) return {};
        return UploadData(
            data.Vertices.data(),
            (uint32_t)data.Vertices.size(),
            sizeof(SStaticMeshVertex),
            data.Indices
        );
    }

    GeometryAllocation GeometryPool::Upload(const SSkeletalMeshData& data)
    {
        EE_PROFILE_ZONE_SCOPED()
        if (data.Vertices.size() > UINT32_MAX) return {};
        return UploadData(
            data.Vertices.data(),
            (uint32_t)data.Vertices.size(),
            sizeof(SSkeletalMeshVertex),
            data.Indices
        );
    }

    GeometryAllocation GeometryPool::UploadData(
        const void* vertices,
        const uint32_t vertexCount,
        const uint32_t stride,
        const std::span<const uint32_t> indices
    )
    {
        EE_PROFILE_ZONE_SCOPED()
        EE_PROFILE_ZONE_VALUE(
            static_cast<uint64_t>(vertexCount) * stride + indices.size() * sizeof(uint32_t)
        )

        if (!vertices ||
            vertexCount == 0 ||
            indices.size() > UINT32_MAX ||
            stride != m_VertexStride
        )
        {
            EE_CORE_ERROR("GeometryPool upload requires nonempty geometry matching its vertex stride.")
            return {};
        }

        auto allocation = Allocate(vertexCount, (uint32_t)indices.size());
        const auto geometry = allocation.Get();
        if (!geometry) return {};

        const auto staging = StagingBuffer::Create(
            &m_GraphicsContext,
            size_t(vertexCount) * stride,
            vertices
        );

        if (!staging || !staging->IsValid())
        {
            EE_CORE_ERROR("GeometryPool failed to create its upload buffer.")
            return {};
        }

        const auto cmd = m_GraphicsContext.GetUploadCommandBuffer();
        if (!cmd) return {};

        cmd->Begin();
        m_VertexBuffer->Barrier(
            cmd,
            EPipelineStage::Transfer,
            EPipelineAccess::TransferWrite
        );

        SBufferCopy copy{
            .SrcOffset = 0,
            .DstOffset = size_t(geometry->VertexOffset) * stride,
            .Size = size_t(vertexCount) * stride
        };
        staging->Copy(cmd, m_VertexBuffer, std::span{ &copy, 1 });

        auto dstStage = EPipelineStage::VertexInput;
        auto dstAccess = EPipelineAccess::VertexAttributeRead;

        if (HasAnyFlags(m_VertexBuffer->GetUsage(), EBufferUsage::StorageBuffer))
        {
            dstStage |= EPipelineStage::ComputeShader;
            dstAccess |= EPipelineAccess::ShaderRead;
        }

        m_VertexBuffer->Barrier(cmd, dstStage, dstAccess);

        cmd->Flush();

        if (!indices.empty())
        {
            m_IndexBuffer->UpdateData(
                indices.data(),
                indices.size_bytes(),
                size_t(geometry->IndexOffset) * sizeof(uint32_t)
            );
        }

        return allocation;
    }

    GeometryAllocation GeometryPool::Allocate(
        const uint32_t vertexCount,
        const uint32_t indexCount
    )
    {
        if (!IsValid() || vertexCount == 0)
        {
            EE_CORE_ERROR("GeometryPool allocation requires valid buffers and a nonzero vertex count.")
            return {};
        }

        std::scoped_lock lock(m_State->Mutex);

        const auto vertexOffset = AllocateRange(
            m_State->FreeVertexRanges,
            m_State->NextVertexOffset,
            m_State->VertexCapacity,
            vertexCount
        );

        if (!vertexOffset)
        {
            EE_CORE_ERROR("GeometryPool has no free vertex range.")
            return {};
        }

        const auto indexOffset = indexCount == 0
            ? std::optional<uint32_t>(0)
            : AllocateRange(
                m_State->FreeIndexRanges,
                m_State->NextIndexOffset,
                m_State->IndexCapacity,
                indexCount
            );

        if (!indexOffset)
        {
            FreeRange(m_State->FreeVertexRanges, { *vertexOffset, vertexCount });
            EE_CORE_ERROR("GeometryPool has no free index range.")
            return {};
        }

        uint32_t slotIndex;
        if (!m_State->FreeSlots.empty())
        {
            slotIndex = m_State->FreeSlots.back();
            m_State->FreeSlots.pop_back();
        }
        else
        {
            slotIndex = (uint32_t)m_State->Slots.size();
            m_State->Slots.push_back({});
        }

        SGeometryPoolSlot& slot = m_State->Slots[slotIndex];
        slot.Geometry = {
            .VertexOffset = *vertexOffset,
            .IndexOffset = *indexOffset,
            .VertexCount = vertexCount,
            .IndexCount = indexCount,
        };
        slot.Allocated = true;

        return GeometryAllocation(
            this,
            {
                .Index = slotIndex,
                .Generation = slot.Generation,
            }
        );
    }

    void GeometryPool::Reset() const
    {
        std::scoped_lock lock(m_State->Mutex);

        m_State->NextVertexOffset = 0;
        m_State->NextIndexOffset = 0;
        m_State->FreeVertexRanges.clear();
        m_State->FreeIndexRanges.clear();
        m_State->FreeSlots.clear();

        for (uint32_t i = 0; i < m_State->Slots.size(); ++i)
        {
            auto& slot = m_State->Slots[i];
            slot.Allocated = false;
            slot.Geometry = {};
            ++slot.Generation;

            m_State->FreeSlots.push_back(i);
        }
    }

    std::optional<SGeometry> GeometryPool::Get(const SHandle<SGeometry> handle) const
    {
        std::scoped_lock lock(m_State->Mutex);
        if (!IsHandleValid(*m_State, handle))
            return std::nullopt;

        return m_State->Slots[handle.Index].Geometry;
    }

    void GeometryPool::Free(const SHandle<SGeometry> handle) const
    {
        if (!IsValid(handle))
            return;

        // The context can run the release immediately, so the state must be unlocked here.
        const Ref<SGeometryPoolState> state = m_State;

        m_GraphicsContext.DeferResourceRelease([state, handle]()
        {
            FreeCompleted(*state, handle);
        });
    }

    void GeometryPool::FreeCompleted(
        SGeometryPoolState& state,
        const SHandle<SGeometry> handle
    )
    {
        std::scoped_lock lock(state.Mutex);
        if (!IsHandleValid(state, handle))
            return;

        SGeometryPoolSlot& slot = state.Slots[handle.Index];

        FreeRange(
            state.FreeVertexRanges,
        {
                .Offset = slot.Geometry.VertexOffset,
                .Count = slot.Geometry.VertexCount,
            }
        );

        FreeRange(
            state.FreeIndexRanges,
        {
                .Offset = slot.Geometry.IndexOffset,
                .Count = slot.Geometry.IndexCount,
            }
        );

        slot.Allocated = false;
        ++slot.Generation;
        slot.Geometry = {};
        state.FreeSlots.push_back(handle.Index);
    }

    bool GeometryPool::IsValid(const SHandle<SGeometry>& handle) const
    {
        std::scoped_lock lock(m_State->Mutex);
        return IsHandleValid(*m_State, handle);
    }

    bool GeometryPool::IsHandleValid(
        const SGeometryPoolState& state,
        const SHandle<SGeometry>& handle
    )
    {
        return handle.IsValid() &&
            handle.Index < state.Slots.size() &&
            state.Slots[handle.Index].Allocated &&
            state.Slots[handle.Index].Generation == handle.Generation;
    }

    std::optional<uint32_t> GeometryPool::AllocateRange(
        std::vector<SGeometryPoolRange>& freeRanges,
        uint32_t& nextOffset,
        const uint32_t capacity,
        const uint32_t count
    )
    {
        for (auto it = freeRanges.begin(); it != freeRanges.end(); ++it)
        {
            if (it->Count < count)
                continue;

            const uint32_t offset = it->Offset;
            it->Offset += count;
            it->Count -= count;

            if (it->Count == 0)
                freeRanges.erase(it);

            return offset;
        }

        if (count > capacity - nextOffset)
            return std::nullopt;

        const uint32_t offset = nextOffset;
        nextOffset += count;
        return offset;
    }

    void GeometryPool::FreeRange(
        std::vector<SGeometryPoolRange>& freeRanges,
        const SGeometryPoolRange range
    )
    {
        if (range.Count == 0) return;

        auto it = std::lower_bound(
            freeRanges.begin(),
            freeRanges.end(),
            range.Offset,
            [](const SGeometryPoolRange& entry, const uint32_t offset)
            {
               return entry.Offset < offset;
            }
        );

        it = freeRanges.insert(it, range);

        if (it != freeRanges.begin())
        {
            const auto previous = std::prev(it);
            if (previous->Offset + previous->Count == it->Offset)
            {
                previous->Count += it->Count;
                it = freeRanges.erase(it);
                it = previous;
            }
        }

        const auto next = std::next(it);
        if (next != freeRanges.end() &&
            it->Offset + it->Count == next->Offset)
        {
            it->Count += next->Count;
            freeRanges.erase(next);
        }
    }
}
