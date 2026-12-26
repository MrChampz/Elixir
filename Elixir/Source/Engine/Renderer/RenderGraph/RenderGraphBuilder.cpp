#include "epch.h"
#include "RenderGraphBuilder.h"

#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/Image.h>
#include <Engine/Graphics/Utils.h>
#include <Engine/Renderer/RenderGraph/RenderGraphValidator.h>

namespace Elixir::Renderer
{
    namespace
    {
        std::atomic<uint64_t> NextGraphGeneration{ 1 };

        /** Passes that used the current contents of one resource. */
        struct SResourceUsage
        {
            /** Last pass that wrote the resource, or an invalid handle before any write. */
            SRGPassHandle Writer;

            /** Passes that only read the resource since its last write. */
            std::vector<SRGPassHandle> Readers;
        };

        /** Accesses to one resource made by the retained passes planned so far. */
        struct SResourceState
        {
            /** Last write. The graph does not know what happened before it executes. */
            EResourceAccess Write = EResourceAccess::Unknown;

            /** All reads since the last write. */
            EResourceAccess Reads = EResourceAccess::None;

            /** Index of the barrier shared by those reads. */
            size_t ReadBarrier = 0;
        };

        /** Barrier that is not yet assigned to its pass. */
        struct SPlannedBarrier
        {
            uint32_t Pass = 0;
            uint32_t Resource = 0;
            EResourceAccess Before = EResourceAccess::Unknown;
            EResourceAccess After = EResourceAccess::None;
        };

        /**
         * @brief Checks that a pass declared an access from which barriers can be planned.
         * @param pass Diagnostic pass name.
         * @param access Access declared by the pass.
         * @return False after logging an error.
         */
        bool CheckAccess(const std::string_view pass, const EResourceAccess access)
        {
            if (access != EResourceAccess::None &&
                !HasAnyFlags(access, EResourceAccess::Unknown))
                return true;

            EE_CORE_ERROR(
                "Render graph: Pass '{}' must declare how it accesses each resource.",
                pass
            )
            return false;
        }

        /**
         * @brief Checks that a pass declares each resource once, so barriers can be planned.
         * @tparam T Access type, either SRGImageAccess or SRGBufferAccess.
         * @tparam H Handle type of the accessed resource.
         * @param pass Diagnostic pass name.
         * @param accesses Accesses declared by the pass.
         * @param resource Member that identifies the accessed resource.
         * @return False after logging an error.
         */
        template <typename T, typename H>
        bool CheckDeclaredOnce(
            const std::string_view pass,
            const std::vector<T>& accesses,
            H T::* resource
        )
        {
            for (auto current = accesses.begin(); current != accesses.end(); ++current)
            {
                const auto index = ((*current).*resource).Index;
                const auto isSame = [index, resource](const T& access)
                {
                    return (access.*resource).Index == index;
                };

                if (std::any_of(accesses.begin(), current, isSame))
                {
                    EE_CORE_ERROR(
                        "Render graph: Pass '{}' declares a resource more than once. "
                        "Combine its reads, or declare only the write.",
                        pass
                    )
                    return false;
                }
            }

            return true;
        }

        /**
         * @brief Sorts passes in declaration order and removes repeated ones.
         * @param passes Passes of one graph.
         */
        void RemoveDuplicates(std::vector<SRGPassHandle>& passes)
        {
            std::ranges::sort(passes, {}, &SRGPassHandle::Index);
            const auto duplicates = std::ranges::unique(passes, {}, &SRGPassHandle::Index);
            passes.erase(duplicates.begin(), duplicates.end());
        }
    }

    RenderGraphBuilder::RenderGraphBuilder()
    {
        const auto generation = NextGraphGeneration.fetch_add(1);
        if (generation > UINT32_MAX)
        {
            EE_CORE_ERROR("Render graph: Handle generations are exhausted.")
            m_Failed = true;
            return;
        }

        m_Resources.Generation = (uint32_t)generation;
    }

    SRGImageHandle RenderGraphBuilder::RegisterExternalImage(
        std::string name,
        Ref<Image> image,
        const ERGInitialContents contents
    )
    {
        if (m_Failed)
            return {};

        if (!image || !image->IsValid())
        {
            EE_CORE_ERROR("Render graph: Image '{}' is invalid.", name)
            m_Failed = true;
            return {};
        }

        auto& entries = m_Resources.Entries;

        for (uint32_t index = 0; index < entries.size(); ++index)
        {
            if (entries[index].Image != image)
                continue;

            const auto& entry = entries[index];
            if (!RenderGraphValidator::ValidateInitialContents(
                entry.Name,
                entry.Contents,
                contents
            ))
            {
                m_Failed = true;
                return {};
            }

            return { index, m_Resources.Generation };
        }

        if (entries.size() >= UINT32_MAX)
        {
            EE_CORE_ERROR("Render graph: Too many resources to register '{}'.", name)
            m_Failed = true;
            return {};
        }

        const auto index = (uint32_t)entries.size();

        entries.push_back({
            .Name = std::move(name),
            .Image = std::move(image),
            .Buffer = {},
            .Contents = contents
        });

        return { index, m_Resources.Generation };
    }

    SRGBufferHandle RenderGraphBuilder::RegisterExternalBuffer(
        std::string name,
        Ref<Buffer> buffer,
        const ERGInitialContents contents
    )
    {
        if (m_Failed)
            return {};

        if (!buffer || !buffer->IsValid())
        {
            EE_CORE_ERROR("Render graph: Buffer '{}' is invalid.", name)
            m_Failed = true;
            return {};
        }

        if (!RenderGraphValidator::ValidateBuffer(name, *buffer))
        {
            m_Failed = true;
            return {};
        }

        auto& entries = m_Resources.Entries;

        for (uint32_t index = 0; index < entries.size(); ++index)
        {
            if (entries[index].Buffer != buffer)
                continue;

            const auto& entry = entries[index];
            if (!RenderGraphValidator::ValidateInitialContents(
                entry.Name,
                entry.Contents,
                contents
            ))
            {
                m_Failed = true;
                return {};
            }

            return { index, m_Resources.Generation };
        }

        if (entries.size() >= UINT32_MAX)
        {
            EE_CORE_ERROR("Render graph: Too many resources to register '{}'.", name)
            m_Failed = true;
            return {};
        }

        const auto index = (uint32_t)entries.size();

        entries.push_back({
            .Name = std::move(name),
            .Image = {},
            .Buffer = std::move(buffer),
            .Contents = contents
        });

        return { index, m_Resources.Generation };
    }

    void RenderGraphBuilder::MarkOutput(const SRGImageHandle handle)
    {
        MarkResourceOutput(handle);
    }

    void RenderGraphBuilder::MarkOutput(const SRGBufferHandle handle)
    {
        MarkResourceOutput(handle);
    }

    SRGPassHandle RenderGraphBuilder::AddPass(
        std::string name,
        SRGPassParameters parameters,
        RGExecutionFunc execute,
        const ERGPassFlags flags
    )
    {
        if (m_Failed)
            return {};

        if (!execute)
        {
            EE_CORE_ERROR("Render graph: Pass '{}' requires an execution callback.", name)
            m_Failed = true;
            return {};
        }

        for (const auto& access : parameters.Images)
        {
            if (!m_Resources.Find(access.Image))
            {
                EE_CORE_ERROR(
                    "Render graph: Pass '{}' uses an invalid or foreign image handle.",
                    name
                )
                m_Failed = true;
                return {};
            }

            if (!CheckAccess(name, access.Access))
            {
                m_Failed = true;
                return {};
            }
        }

        for (const auto& access : parameters.Buffers)
        {
            if (!m_Resources.Find(access.Buffer))
            {
                EE_CORE_ERROR(
                    "Render graph: Pass '{}' uses an invalid or foreign buffer handle.",
                    name
                )
                m_Failed = true;
                return {};
            }

            if (!CheckAccess(name, access.Access))
            {
                m_Failed = true;
                return {};
            }
        }

        if (!CheckDeclaredOnce(name, parameters.Images, &SRGImageAccess::Image) ||
            !CheckDeclaredOnce(name, parameters.Buffers, &SRGBufferAccess::Buffer))
        {
            m_Failed = true;
            return {};
        }

        if (!RenderGraphValidator::ValidatePassParameters(name, parameters))
        {
            m_Failed = true;
            return {};
        }

        for (const auto& access : parameters.Images)
        {
            const auto& resource = m_Resources.Entries[access.Image.Index];
            if (!RenderGraphValidator::ValidateImageAccess(
                name,
                resource.Name,
                *resource.Image,
                access.Access
            ))
            {
                m_Failed = true;
                return {};
            }
        }

        for (const auto& access : parameters.Buffers)
        {
            const auto& resource = m_Resources.Entries[access.Buffer.Index];
            if (!RenderGraphValidator::ValidateBufferAccess(
                name,
                resource.Name,
                *resource.Buffer,
                access.Access
            ))
            {
                m_Failed = true;
                return {};
            }
        }

        if (m_Passes.size() >= UINT32_MAX)
        {
            EE_CORE_ERROR("Render graph: Too many passes to add '{}'.", name)
            m_Failed = true;
            return {};
        }

        const auto index = (uint32_t)m_Passes.size();

        m_Passes.push_back({
            .Name = std::move(name),
            .Parameters = std::move(parameters),
            .Execute = std::move(execute),
            .Flags = flags
        });
        return { index, m_Resources.Generation };
    }

    std::optional<RenderGraph> RenderGraphBuilder::Build() &&
    {
        if (m_Failed)
            return std::nullopt;

        // Building consumes the declarations, so later calls must be ignored.
        m_Failed = true;

        const auto& entries = m_Resources.Entries;

        std::vector<SResourceUsage> usages(entries.size());

        // Passes that must execute even when no other pass needs their results.
        std::vector<SRGPassHandle> roots;

        for (uint32_t index = 0; index < m_Passes.size(); ++index)
        {
            auto& pass = m_Passes[index];
            const SRGPassHandle handle{ index, m_Resources.Generation };

            const auto recordAccess = [&](
                const uint32_t resourceIndex,
                const EResourceAccess access
            )
            {
                const auto& resource = entries[resourceIndex];
                auto& usage = usages[resourceIndex];

                const auto writes = Utils::IsWriteAccess(access);

                if (usage.Writer.IsValid())
                {
                    pass.Dependencies.push_back(usage.Writer);
                    pass.Producers.push_back(usage.Writer);
                }
                else if (!writes && resource.Contents == ERGInitialContents::None)
                {
                    EE_CORE_ERROR(
                        "Render graph: Pass '{}' reads '{}' before its first write.",
                        pass.Name,
                        resource.Name
                    )
                    return false;
                }

                if (!writes)
                {
                    usage.Readers.push_back(handle);
                    return true;
                }

                for (const auto reader : usage.Readers)
                    pass.Dependencies.push_back(reader);

                usage.Readers.clear();
                usage.Writer = handle;
                return true;
            };

            for (const auto& access : pass.Parameters.Images)
            {
                if (!recordAccess(access.Image.Index, access.Access))
                    return std::nullopt;
            }

            for (const auto& access : pass.Parameters.Buffers)
            {
                if (!recordAccess(access.Buffer.Index, access.Access))
                    return std::nullopt;
            }

            RemoveDuplicates(pass.Dependencies);

            if (pass.Flags == ERGPassFlags::NeverCull)
                roots.push_back(handle);
        }

        for (size_t index = 0; index < entries.size(); ++index)
        {
            const auto& resource = entries[index];
            if (!resource.Output)
                continue;

            const auto writer = usages[index].Writer;
            if (writer.IsValid())
            {
                roots.push_back(writer);
            }
            else if (resource.Contents == ERGInitialContents::None)
            {
                EE_CORE_ERROR(
                    "Render graph: Output '{}' has neither initial contents nor a producer.",
                    resource.Name
                )
                return std::nullopt;
            }
        }

        RetainPasses(std::move(roots));
        PlanBarriers();

        std::vector<SRGPass> passes;
        passes.reserve(m_Passes.size());

        for (auto& pass : m_Passes)
        {
            passes.push_back({
                .Name = std::move(pass.Name),
                .Parameters = std::move(pass.Parameters),
                .Execute = std::move(pass.Execute),
                .Dependencies = std::move(pass.Dependencies),
                .ImageBarriers = std::move(pass.ImageBarriers),
                .BufferBarriers = std::move(pass.BufferBarriers),
                .Culled = !pass.Retained
            });
        }

        return RenderGraph(std::move(m_Resources), std::move(passes));
    }

    void RenderGraphBuilder::RetainPasses(std::vector<SRGPassHandle> pending)
    {
        while (!pending.empty())
        {
            auto& pass = m_Passes[pending.back().Index];
            pending.pop_back();

            if (pass.Retained)
                continue;

            pass.Retained = true;

            for (const auto producer : pass.Producers)
                pending.push_back(producer);
        }
    }

    void RenderGraphBuilder::PlanBarriers()
    {
        std::vector<SResourceState> states(m_Resources.Entries.size());
        std::vector<SPlannedBarrier> barriers;

        const auto planAccess = [&states, &barriers](
            const uint32_t pass,
            const uint32_t resource,
            const EResourceAccess access
        )
        {
            auto& state = states[resource];
            const auto hasReads = state.Reads != EResourceAccess::None;

            if (Utils::IsWriteAccess(access))
            {
                // Wait for the last write even after reads. MoltenVK does not chain two
                // barriers when the stage between them is idle.
                const auto before = state.Write | state.Reads;
                barriers.push_back({ pass, resource, before, access });
                state = { .Write = access };
                return;
            }

            // Reads do not wait for each other, so one barrier before the first is enough.
            if (hasReads)
            {
                barriers[state.ReadBarrier].After |= access;
            }
            else
            {
                state.ReadBarrier = barriers.size();
                barriers.push_back({ pass, resource, state.Write, access });
            }

            state.Reads |= access;
        };

        for (uint32_t index = 0; index < m_Passes.size(); ++index)
        {
            const auto& pass = m_Passes[index];
            if (!pass.Retained)
                continue;

            for (const auto& access : pass.Parameters.Images)
                planAccess(index, access.Image.Index, access.Access);

            for (const auto& access : pass.Parameters.Buffers)
                planAccess(index, access.Buffer.Index, access.Access);
        }

        for (const auto& barrier : barriers)
        {
            auto& pass = m_Passes[barrier.Pass];
            const auto generation = m_Resources.Generation;

            if (m_Resources.Entries[barrier.Resource].Image)
            {
                const SRGImageHandle image{ barrier.Resource, generation };
                pass.ImageBarriers.push_back({ image, barrier.Before, barrier.After });
            }
            else
            {
                const SRGBufferHandle buffer{ barrier.Resource, generation };
                pass.BufferBarriers.push_back({ buffer, barrier.Before, barrier.After });
            }
        }
    }

    template <typename T>
    void RenderGraphBuilder::MarkResourceOutput(const SHandle<T> handle)
    {
        if (m_Failed)
            return;

        const auto* resource = m_Resources.Find(handle);
        if (!resource)
        {
            EE_CORE_ERROR(
                "Render graph: MarkOutput requires a resource handle from this graph."
            )
            m_Failed = true;
            return;
        }

        m_Resources.Entries[handle.Index].Output = true;
    }
}
