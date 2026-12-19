#include "epch.h"
#include "RenderGraphBuilder.h"

#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/Image.h>

namespace Elixir::Renderer
{
    namespace
    {
#ifdef EE_DEBUG
        /** Enables checks that detect misuse but are not needed to prevent crashes. */
        constexpr bool FullValidation = true;
#else
        /** Enables checks that detect misuse but are not needed to prevent crashes. */
        constexpr bool FullValidation = false;
#endif

        std::atomic<uint64_t> NextGraphGeneration{ 1 };

        /**
         * @brief Adds one dependency unless it is already recorded.
         * @param dependencies Indices of predecessor passes.
         * @param membership Per-predecessor stamps shared across all passes.
         * @param passIndex Current pass index used as the membership stamp.
         * @param predecessor Pass index, or UINT32_MAX when no producer exists.
         */
        void AppendUnique(
            std::vector<uint32_t>& dependencies,
            std::vector<uint32_t>& membership,
            const uint32_t passIndex,
            const uint32_t predecessor
        )
        {
            if (predecessor == UINT32_MAX)
                return;

            if (membership[predecessor] == passIndex)
                return;

            membership[predecessor] = passIndex;
            dependencies.push_back(predecessor);
        }
    }

    RenderGraphBuilder::RenderGraphBuilder()
    {
        const auto generation = NextGraphGeneration.fetch_add(1);
        if (generation > UINT32_MAX)
        {
            Fail("Render graph handle generations are exhausted.");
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
            Fail("RegisterExternalImage requires a valid image.");
            return {};
        }

        auto& entries = m_Resources.Entries;

        for (uint32_t index = 0; index < entries.size(); ++index)
        {
            if (entries[index].Image != image)
                continue;

            if (FullValidation && entries[index].Contents != contents)
            {
                Fail("Repeated image registrations must agree on their initial contents.");
                return {};
            }

            return { index, m_Resources.Generation };
        }

        if (entries.size() >= UINT32_MAX)
        {
            Fail("Too many graph resources.");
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
            Fail("RegisterExternalBuffer requires a valid buffer.");
            return {};
        }

        if (FullValidation && buffer->GetSize() == 0)
        {
            Fail("RegisterExternalBuffer requires a nonempty buffer.");
            return {};
        }

        auto& entries = m_Resources.Entries;

        for (uint32_t index = 0; index < entries.size(); ++index)
        {
            if (entries[index].Buffer != buffer)
                continue;

            if (FullValidation && entries[index].Contents != contents)
            {
                Fail("Repeated buffer registrations must agree on their initial contents.");
                return {};
            }

            return { index, m_Resources.Generation };
        }

        if (entries.size() >= UINT32_MAX)
        {
            Fail("Too many graph resources.");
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
            Fail("Passes require an execution callback.");
            return {};
        }

        std::vector<uint32_t> declared;

        const auto validate = [this, &declared](const auto handle, const ERGAccess access)
        {
            const auto* resource = m_Resources.Find(handle);
            if (!resource)
                return Fail("Resource handle is invalid, foreign, or has the wrong type.");

            if constexpr (!FullValidation)
                return true;

            if (access != ERGAccess::Read &&
                access != ERGAccess::Write &&
                access != ERGAccess::ReadWrite)
                return Fail("Pass resource access mode is invalid.");

            const auto found = std::ranges::find(declared, handle.Index);
            if (found != declared.end())
                return Fail("Declare each resource once; use ReadWrite for combined access.");

            declared.push_back(handle.Index);
            return true;
        };

        for (const auto& access : parameters.Images)
        {
            if (!validate(access.Image, access.Access))
                return {};
        }

        for (const auto& access : parameters.Buffers)
        {
            if (!validate(access.Buffer, access.Access))
                return {};
        }

        if (m_Passes.size() >= UINT32_MAX)
        {
            Fail("Too many graph passes.");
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

        struct SResourceState
        {
            uint32_t Writer = UINT32_MAX;
            std::vector<uint32_t> Readers;
        };

        const auto& entries = m_Resources.Entries;

        std::vector<SResourceState> states(entries.size());
        std::vector dataMembership(m_Passes.size(), UINT32_MAX);
        std::vector hazardMembership(m_Passes.size(), UINT32_MAX);

        // Consumed-version producers; ordering-only hazards do not keep passes live.
        std::vector<std::vector<uint32_t>> dataDependencies(m_Passes.size());

        std::vector<SRGPass> passes;
        passes.reserve(m_Passes.size());

        std::vector<uint32_t> pending;

        for (uint32_t index = 0; index < m_Passes.size(); ++index)
        {
            auto& pass = m_Passes[index];

            std::vector<uint32_t> hazards;

            const auto visit = [&, this, index](uint32_t resourceIndex, ERGAccess access)
            {
                auto& state = states[resourceIndex];
                const auto& resource = entries[resourceIndex];

                if (access != ERGAccess::Write)
                {
                    if (state.Writer == UINT32_MAX &&
                        resource.Contents == ERGInitialContents::None)
                    {
                        const auto message = std::format(
                            "Pass '{}' reads '{}' before its first write.",
                            pass.Name,
                            resource.Name
                        );
                        return Fail(message);
                    }

                    AppendUnique(
                        dataDependencies[index],
                        dataMembership,
                        index,
                        state.Writer
                    );
                    AppendUnique(hazards, hazardMembership, index, state.Writer);
                }

                if (access != ERGAccess::Read)
                {
                    AppendUnique(hazards, hazardMembership, index, state.Writer);

                    for (const auto reader : state.Readers)
                        AppendUnique(hazards, hazardMembership, index, reader);

                    state.Readers.clear();
                    state.Writer = index;
                }
                else
                {
                    state.Readers.push_back(index);
                }

                return true;
            };

            for (const auto& access : pass.Parameters.Images)
            {
                if (!visit(access.Image.Index, access.Access))
                    return std::nullopt;
            }

            for (const auto& access : pass.Parameters.Buffers)
            {
                if (!visit(access.Buffer.Index, access.Access))
                    return std::nullopt;
            }

            std::vector<RGPassHandle> dependencies;
            dependencies.reserve(hazards.size());

            for (const auto predecessor : hazards)
                dependencies.push_back({ predecessor, m_Resources.Generation });

            if (pass.Flags == ERGPassFlags::NeverCull)
                pending.push_back(index);

            passes.push_back({
                .Name = std::move(pass.Name),
                .Parameters = std::move(pass.Parameters),
                .Execute = std::move(pass.Execute),
                .Dependencies = std::move(dependencies),
                .Culled = true
            });
        }

        for (uint32_t index = 0; index < entries.size(); ++index)
        {
            if (!entries[index].Output)
                continue;

            if (states[index].Writer != UINT32_MAX)
            {
                pending.push_back(states[index].Writer);
            }
            else if (entries[index].Contents == ERGInitialContents::None)
            {
                Fail("Output has neither initial contents nor a producer.");
                return std::nullopt;
            }
        }

        while (!pending.empty())
        {
            const uint32_t index = pending.back();
            pending.pop_back();

            if (!passes[index].Culled)
                continue;

            passes[index].Culled = false;

            for (const auto producer : dataDependencies[index])
                pending.push_back(producer);
        }

        m_Failed = true;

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
            Fail("Resource handle is invalid, foreign, or has the wrong type.");
            return;
        }

        m_Resources.Entries[handle.Index].Output = true;
    }

    bool RenderGraphBuilder::Fail(const std::string_view message)
    {
        if (!m_Failed)
            EE_CORE_ERROR("Render graph: {}", message)

        m_Failed = true;
        return false;
    }
}
