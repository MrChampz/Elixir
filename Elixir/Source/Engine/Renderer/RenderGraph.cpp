#include "epch.h"
#include "RenderGraph.h"

#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/Image.h>

namespace Elixir::Renderer
{
    namespace
    {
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
        if (m_Graph.m_State != RenderGraph::EState::Executing ||
            m_Graph.m_ActivePass != m_PassIndex)
        {
            m_Graph.Fail("Graph resources can only be resolved inside the active callback.");
            return nullptr;
        }

        if (!m_Graph.ValidateHandle(handle) ||
            !m_Graph.ValidateResource(m_Graph.m_Resources[handle.Index]))
            return nullptr;

        for (const auto& access : m_Graph.m_Passes[m_PassIndex].Parameters.Images)
        {
            if (access.Image.Index == handle.Index)
                return m_Graph.m_Resources[handle.Index].Image;
        }

        m_Graph.Fail("Pass tried to resolve an undeclared image.");
        return nullptr;
    }

    Ref<Buffer> RenderGraphPassContext::GetBuffer(const RGBufferHandle handle) const
    {
        if (m_Graph.m_State != RenderGraph::EState::Executing ||
            m_Graph.m_ActivePass != m_PassIndex)
        {
            m_Graph.Fail("Graph resources can only be resolved inside the active callback.");
            return nullptr;
        }

        if (!m_Graph.ValidateHandle(handle) ||
            !m_Graph.ValidateResource(m_Graph.m_Resources[handle.Index]))
            return nullptr;

        for (const auto& access : m_Graph.m_Passes[m_PassIndex].Parameters.Buffers)
        {
            if (access.Buffer.Index == handle.Index)
                return m_Graph.m_Resources[handle.Index].Buffer;
        }

        m_Graph.Fail("Pass tried to resolve an undeclared buffer.");
        return nullptr;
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

    RGImageHandle RenderGraph::ImportImage(
        std::string name,
        Ref<Image> image,
        const ERGInitialContents contents
    )
    {
        if (!EnsureBuilding())
            return {};

        if (!image || !image->IsValid())
        {
            Fail("ImportImage requires a valid image.");
            return {};
        }

        for (uint32_t index = 0; index < m_Resources.size(); ++index)
        {
            if (m_Resources[index].Image != image)
                continue;

            if (m_Resources[index].Contents != contents)
            {
                Fail("Repeated image imports must agree on their initial contents.");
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

    RGBufferHandle RenderGraph::ImportBuffer(
        std::string name,
        Ref<Buffer> buffer,
        const ERGInitialContents contents
    )
    {
        if (!EnsureBuilding())
            return {};

        if (!buffer || !buffer->IsValid() || buffer->GetSize() == 0)
        {
            Fail("ImportBuffer requires a valid nonempty buffer.");
            return {};
        }

        for (uint32_t index = 0; index < m_Resources.size(); ++index)
        {
            if (m_Resources[index].Buffer != buffer)
                continue;

            if (m_Resources[index].Contents != contents)
            {
                Fail("Repeated buffer imports must agree on their initial contents.");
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

    bool RenderGraph::MarkExternalOutput(const RGImageHandle handle)
    {
        if (!EnsureBuilding() ||
            !ValidateHandle(handle) ||
            !ValidateResource(m_Resources[handle.Index]))
            return false;

        m_Resources[handle.Index].ExternalOutput = true;
        return true;
    }

    bool RenderGraph::MarkExternalOutput(const RGBufferHandle handle)
    {
        if (!EnsureBuilding() ||
            !ValidateHandle(handle) ||
            !ValidateResource(m_Resources[handle.Index]))
            return false;

        m_Resources[handle.Index].ExternalOutput = true;
        return true;
    }

    RGPassHandle RenderGraph::AddPass(
        std::string name,
        SRGPassParameters parameters,
        RGExecutionFunc execute,
        ERGPassFlags flags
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
            if (!ValidateHandle(handle) || !ValidateResource(m_Resources[handle.Index]))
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

    }

    bool RenderGraph::Execute()
    {

    }

    bool RenderGraph::EnsureBuilding()
    {
        if (m_State == EState::Building)
            return true;

        return Fail("Graph declarations cannot change after compilation or failure.");
    }

    bool RenderGraph::ValidateImports()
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
            return Fail("Imported resource has been destroyed.");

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

    bool RenderGraph::Fail(std::string message)
    {
        if (m_Error.empty())
        {
            m_Error = std::move(message);
            EE_CORE_ERROR("Render graph: {}", m_Error)
        }

        m_State = EState::Failed;
        return false;
    }
}