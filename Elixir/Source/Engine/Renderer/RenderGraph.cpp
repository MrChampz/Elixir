#include "epch.h"
#include "RenderGraph.h"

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

    /* RenderGraphPassContext */

    Ref<Image> RenderGraphPassContext::GetImage(const RGImageHandle handle) const
    {
        const auto* resource = m_Graph.ResolvePassResource(m_PassIndex, handle);
        if (!resource) return nullptr;

        return resource->Image;
    }

    Ref<Buffer> RenderGraphPassContext::GetBuffer(const RGBufferHandle handle) const
    {
        const auto* resource = m_Graph.ResolvePassResource(m_PassIndex, handle);
        if (!resource) return nullptr;

        return resource->Buffer;
    }

    RenderGraphPassContext::RenderGraphPassContext(
        RenderGraph& graph,
        const uint32_t passIndex
    ) : m_Graph(graph),
        m_PassIndex(passIndex) {}

    /* RenderGraph */

    RenderGraph::RenderGraph()
    {
        const auto generation = NextGraphGeneration.fetch_add(1);
        if (generation > UINT32_MAX)
        {
            Fail("Render graph handle generations are exhausted.");
            return;
        }

        m_Generation = (uint32_t)generation;
    }

    RenderGraph::~RenderGraph() = default;

    RGImageHandle RenderGraph::RegisterExternalImage(
        std::string name,
        Ref<Image> image,
        const ERGInitialContents contents
    )
    {
        if (!EnsureBuilding())
            return {};

        if (!image || !image->IsValid())
        {
            Fail("RegisterExternalImage requires a valid image.");
            return {};
        }

        for (uint32_t index = 0; index < m_Resources.size(); ++index)
        {
            if (m_Resources[index].Image != image)
                continue;

            if (FullValidation && m_Resources[index].Contents != contents)
            {
                Fail("Repeated image registrations must agree on their initial contents.");
                return {};
            }

            return { index, m_Generation };
        }

        if (m_Resources.size() >= UINT32_MAX)
        {
            Fail("Too many graph resources.");
            return {};
        }

        const auto index = (uint32_t)m_Resources.size();

        m_Resources.push_back({
            .Name = std::move(name),
            .Type = EResourceType::Image,
            .Image = std::move(image),
            .Buffer = {},
            .Contents = contents
        });

        return { index, m_Generation };
    }

    RGBufferHandle RenderGraph::RegisterExternalBuffer(
        std::string name,
        Ref<Buffer> buffer,
        const ERGInitialContents contents
    )
    {
        if (!EnsureBuilding())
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

        for (uint32_t index = 0; index < m_Resources.size(); ++index)
        {
            if (m_Resources[index].Buffer != buffer)
                continue;

            if (FullValidation && m_Resources[index].Contents != contents)
            {
                Fail("Repeated buffer registrations must agree on their initial contents.");
                return {};
            }

            return { index, m_Generation };
        }

        if (m_Resources.size() >= UINT32_MAX)
        {
            Fail("Too many graph resources.");
            return {};
        }

        const auto index = (uint32_t)m_Resources.size();

        m_Resources.push_back({
            .Name = std::move(name),
            .Type = EResourceType::Buffer,
            .Image = {},
            .Buffer = std::move(buffer),
            .Contents = contents
        });

        return { index, m_Generation };
    }

    void RenderGraph::MarkOutput(const RGImageHandle handle)
    {
        if (!EnsureBuilding() || !ValidateHandle(handle))
            return;

        if (FullValidation && !ValidateResource(m_Resources[handle.Index]))
            return;

        m_Resources[handle.Index].Output = true;
    }

    void RenderGraph::MarkOutput(const RGBufferHandle handle)
    {
        if (!EnsureBuilding() || !ValidateHandle(handle))
            return;

        if (FullValidation && !ValidateResource(m_Resources[handle.Index]))
            return;

        m_Resources[handle.Index].Output = true;
    }

    RGPassHandle RenderGraph::AddPass(
        std::string name,
        SRGPassParameters parameters,
        RGExecutionFunc execute,
        const ERGPassFlags flags
    )
    {
        if (!EnsureBuilding())
            return {};

        if (!execute)
        {
            Fail("Passes require an execution callback.");
            return {};
        }

        std::vector<uint32_t> declared;

        const auto validate = [this, &declared](auto handle, const ERGAccess access)
        {
            if (!ValidateHandle(handle))
                return false;

            if constexpr (!FullValidation)
                return true;

            if (!ValidateResource(m_Resources[handle.Index]))
                return false;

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
            .Parameters = std::move(parameters),
            .Execute = std::move(execute),
            .Flags = flags,
            .DataDependencies = {}
        });
        m_PassInfos.push_back({ std::move(name) });
        return { index, m_Generation };
    }

    bool RenderGraph::Compile()
    {
        if (m_State == EState::Compiled)
            return ValidateResources();

        if (!EnsureBuilding())
            return false;

        if (!ValidateResources())
            return false;

        struct SResourceState
        {
            uint32_t Writer = UINT32_MAX;
            std::vector<uint32_t> Readers;
        };

        std::vector<SResourceState> states(m_Resources.size());
        std::vector dataMembership(m_Passes.size(), UINT32_MAX);
        std::vector hazardMembership(m_Passes.size(), UINT32_MAX);

        for (uint32_t index = 0; index < m_Passes.size(); ++index)
        {
            auto& pass = m_Passes[index];
            auto& info = m_PassInfos[index];

            std::vector<uint32_t> hazards;

            const auto visit = [&, this, index](uint32_t resourceIndex, ERGAccess access)
            {
                auto& state = states[resourceIndex];
                const auto& resource = m_Resources[resourceIndex];

                if (access != ERGAccess::Write)
                {
                    if (state.Writer == UINT32_MAX &&
                        resource.Contents == ERGInitialContents::Undefined)
                    {
                        const auto message = std::format(
                            "Pass '{}' reads '{}' before its first write.",
                            info.Name,
                            resource.Name
                        );
                        return Fail(message);
                    }

                    AppendUnique(pass.DataDependencies, dataMembership, index, state.Writer);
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
                    return false;
            }

            for (const auto& access : pass.Parameters.Buffers)
            {
                if (!visit(access.Buffer.Index, access.Access))
                    return false;
            }

            for (const auto predecessor : hazards)
                info.Dependencies.push_back({ predecessor, m_Generation });

            info.Culled = true;
        }

        std::vector<uint32_t> pending;
        for (uint32_t index = 0; index < m_Resources.size(); ++index)
        {
            if (!m_Resources[index].Output)
                continue;

            if (states[index].Writer == UINT32_MAX &&
                m_Resources[index].Contents == ERGInitialContents::Undefined)
                return Fail("Output has neither initial contents nor a producer.");

            if (states[index].Writer != UINT32_MAX)
                pending.push_back(states[index].Writer);
        }

        for (uint32_t index = 0; index < m_Passes.size(); ++index)
        {
            if (m_Passes[index].Flags == ERGPassFlags::NeverCull)
                pending.push_back(index);
        }

        while (!pending.empty())
        {
            const uint32_t index = pending.back();
            pending.pop_back();

            if (!m_PassInfos[index].Culled)
                continue;

            m_PassInfos[index].Culled = false;

            for (const auto producer : m_Passes[index].DataDependencies)
                pending.push_back(producer);
        }

        m_State = EState::Compiled;
        return true;
    }

    bool RenderGraph::Execute()
    {
        if (m_State == EState::Building && !Compile())
            return false;

        if (m_State != EState::Compiled)
            return Fail("Graph cannot execute twice, recursively, or after failure.");

        if (!ValidateResources())
            return false;

        m_State = EState::Executing;

        for (uint32_t index = 0; index < m_Passes.size(); ++index)
        {
            if (m_PassInfos[index].Culled)
                continue;

            if (!ValidatePassResources(index))
                return false;

            m_ActivePass = index;

            const RenderGraphPassContext context(*this, index);
            const bool recorded = m_Passes[index].Execute(context);

            m_ActivePass = UINT32_MAX;

            if (!recorded || m_State != EState::Executing)
            {
                const auto message = std::format(
                    "Pass '{}' failed to record.",
                    m_PassInfos[index].Name
                );
                return Fail(message);
            }

            m_PassInfos[index].Executed = true;
        }

        for (const auto& resource : m_Resources)
        {
            if (resource.Output && !ValidateResource(resource))
                return false;
        }

        m_State = EState::Executed;
        return true;
    }

    bool RenderGraph::EnsureBuilding()
    {
        if (m_State == EState::Building)
            return true;

        return Fail("Graph declarations cannot change after compilation or failure.");
    }

    template <typename T>
    requires (std::same_as<T, SRGImageTag> || std::same_as<T, SRGBufferTag>)
    bool RenderGraph::ValidateHandle(const SHandle<T> handle)
    {
        constexpr auto type = std::same_as<T, SRGImageTag>
            ? EResourceType::Image
            : EResourceType::Buffer;

        if (handle.Index >= m_Resources.size() || m_Resources[handle.Index].Type != type)
            return Fail("Resource handle is invalid or has the wrong type.");

        if (FullValidation && handle.Generation != m_Generation)
            return Fail("Resource handle belongs to another graph.");

        return true;
    }

    bool RenderGraph::ValidateResources()
    {
        for (const auto& resource : m_Resources)
        {
            if (!ValidateResource(resource))
                return false;
        }

        return true;
    }

    bool RenderGraph::ValidateResource(const SResource& resource)
    {
        const bool valid = resource.Type == EResourceType::Image
            ? resource.Image->IsValid()
            : resource.Buffer->IsValid();

        if (!valid)
            return Fail("External resource has been destroyed.");

        return true;
    }

    bool RenderGraph::ValidatePassResources(const uint32_t passIndex)
    {
        const auto& parameters = m_Passes[passIndex].Parameters;

        for (const auto& access : parameters.Images)
        {
            if (!ValidateHandle(access.Image) ||
                !ValidateResource(m_Resources[access.Image.Index]))
                return false;
        }

        for (const auto& access : parameters.Buffers)
        {
            if (!ValidateHandle(access.Buffer) ||
                !ValidateResource(m_Resources[access.Buffer.Index]))
                return false;
        }

        return true;
    }

    template <typename T>
    requires (std::same_as<T, SRGImageTag> || std::same_as<T, SRGBufferTag>)
    const RenderGraph::SResource* RenderGraph::ResolvePassResource(
        const uint32_t passIndex,
        const SHandle<T> handle
    )
    {
        if (m_State != EState::Executing || m_ActivePass != passIndex)
        {
            Fail("Graph resources can only be resolved inside the active callback.");
            return nullptr;
        }

        if (!ValidateHandle(handle) || !ValidateResource(m_Resources[handle.Index]))
            return nullptr;

        const auto* resource = &m_Resources[handle.Index];

        if constexpr (!FullValidation)
            return resource;

        const auto& parameters = m_Passes[passIndex].Parameters;

        if constexpr (std::same_as<T, SRGImageTag>)
        {
            for (const auto& access : parameters.Images)
            {
                if (access.Image.Index == handle.Index)
                    return resource;
            }

            Fail("Pass tried to resolve an undeclared image.");
        }
        else
        {
            for (const auto& access : parameters.Buffers)
            {
                if (access.Buffer.Index == handle.Index)
                    return resource;
            }

            Fail("Pass tried to resolve an undeclared buffer.");
        }

        return nullptr;
    }

    bool RenderGraph::Fail(const std::string_view message)
    {
        if (m_State != EState::Failed)
            EE_CORE_ERROR("Render graph: {}", message)

        m_State = EState::Failed;
        return false;
    }
}