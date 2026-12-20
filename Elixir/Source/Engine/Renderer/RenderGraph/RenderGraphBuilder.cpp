#include "epch.h"
#include "RenderGraphBuilder.h"

#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/Image.h>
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
            RGPassHandle Writer;

            /** Passes that only read the resource since its last write. */
            std::vector<RGPassHandle> Readers;
        };

        /** Earlier passes that one pass relates to. */
        struct SPassDependencies
        {
            /** Passes that wrote contents this pass reads. Culling follows only these. */
            std::vector<RGPassHandle> Producers;

            /** Passes that must run before this one, including the producers. */
            std::vector<RGPassHandle> Predecessors;
        };

        /**
         * @brief Records that a pass reads the current contents of a resource.
         * @param usage Usage of the resource by earlier passes.
         * @param dependencies Dependencies of the reading pass.
         */
        void RecordRead(const SResourceUsage& usage, SPassDependencies& dependencies)
        {
            if (!usage.Writer.IsValid())
                return;

            dependencies.Producers.push_back(usage.Writer);
            dependencies.Predecessors.push_back(usage.Writer);
        }

        /**
         * @brief Records that a pass writes a resource and becomes its last writer.
         * @param usage Usage of the resource by earlier passes.
         * @param dependencies Dependencies of the writing pass.
         * @param pass Writing pass.
         */
        void RecordWrite(
            SResourceUsage& usage,
            SPassDependencies& dependencies,
            const RGPassHandle pass
        )
        {
            auto& predecessors = dependencies.Predecessors;

            if (usage.Writer.IsValid())
                predecessors.push_back(usage.Writer);

            for (const auto reader : usage.Readers)
                predecessors.push_back(reader);

            usage.Readers.clear();
            usage.Writer = pass;
        }

        /**
         * @brief Sorts passes in declaration order and removes repeated ones.
         * @param passes Passes of one graph.
         */
        void RemoveDuplicates(std::vector<RGPassHandle>& passes)
        {
            std::ranges::sort(passes, {}, &RGPassHandle::Index);
            const auto duplicates = std::ranges::unique(passes, {}, &RGPassHandle::Index);
            passes.erase(duplicates.begin(), duplicates.end());
        }

        /**
         * @brief Retains the given passes and every pass that produces contents for them.
         * @param passes All passes, initially culled.
         * @param dependencies Dependencies of each pass, in the same order.
         * @param pending Passes to retain.
         */
        void RetainPasses(
            std::vector<SRGPass>& passes,
            const std::vector<SPassDependencies>& dependencies,
            std::vector<RGPassHandle> pending
        )
        {
            while (!pending.empty())
            {
                const auto index = pending.back().Index;
                pending.pop_back();

                if (!passes[index].Culled)
                    continue;

                passes[index].Culled = false;

                const auto& producers = dependencies[index].Producers;
                pending.insert(pending.end(), producers.begin(), producers.end());
            }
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

    RGImageHandle RenderGraphBuilder::RegisterExternalImage(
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

    RGBufferHandle RenderGraphBuilder::RegisterExternalBuffer(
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

    void RenderGraphBuilder::MarkOutput(const RGImageHandle handle)
    {
        MarkResourceOutput(handle);
    }

    void RenderGraphBuilder::MarkOutput(const RGBufferHandle handle)
    {
        MarkResourceOutput(handle);
    }

    RGPassHandle RenderGraphBuilder::AddPass(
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
        }

        if (!RenderGraphValidator::ValidatePassParameters(name, parameters))
        {
            m_Failed = true;
            return {};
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
        std::vector<SPassDependencies> dependencies(m_Passes.size());

        std::vector<SRGPass> passes;
        passes.reserve(m_Passes.size());

        // Passes that must execute even when no other pass needs their results.
        std::vector<RGPassHandle> roots;

        for (uint32_t index = 0; index < m_Passes.size(); ++index)
        {
            auto& pass = m_Passes[index];
            auto& passDependencies = dependencies[index];
            const RGPassHandle handle{ index, m_Resources.Generation };

            const auto recordAccess = [&](const uint32_t resourceIndex, const ERGAccess access)
            {
                const auto& resource = entries[resourceIndex];
                auto& usage = usages[resourceIndex];

                if (access != ERGAccess::Write)
                {
                    if (!usage.Writer.IsValid() &&
                        resource.Contents == ERGInitialContents::None)
                    {
                        EE_CORE_ERROR(
                            "Render graph: Pass '{}' reads '{}' before its first write.",
                            pass.Name,
                            resource.Name
                        )
                        return false;
                    }

                    RecordRead(usage, passDependencies);
                }

                if (access == ERGAccess::Read)
                    usage.Readers.push_back(handle);
                else
                    RecordWrite(usage, passDependencies, handle);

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

            RemoveDuplicates(passDependencies.Predecessors);

            if (pass.Flags == ERGPassFlags::NeverCull)
                roots.push_back(handle);

            passes.push_back({
                .Name = std::move(pass.Name),
                .Parameters = std::move(pass.Parameters),
                .Execute = std::move(pass.Execute),
                .Dependencies = std::move(passDependencies.Predecessors),
                .Culled = true
            });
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

        RetainPasses(passes, dependencies, std::move(roots));

        return RenderGraph(std::move(m_Resources), std::move(passes));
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
