#include "epch.h"
#include "RenderGraph.h"

#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/Image.h>
#include <algorithm>
#include <atomic>

namespace Elixir::Renderer
{
    namespace
    {
        std::atomic<uint64_t> NextGraphGeneration{1};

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
            uint32_t passIndex,
            uint32_t predecessor
        )
        {
            if (predecessor == UINT32_MAX) return;
            if (membership[predecessor] == passIndex) return;
            membership[predecessor] = passIndex;
            dependencies.push_back(predecessor);
        }
    }

    RenderGraph::RenderGraph()
    {
        const auto generation = NextGraphGeneration.fetch_add(1);
        if (generation > UINT32_MAX)
        {
            Fail("Render graph handle generations are exhausted.");
            return;
        }
        m_Generation = uint32_t(generation);
    }

    RenderGraph::~RenderGraph() = default;

    bool RenderGraph::Fail(std::string message)
    {
        if (m_Error.empty())
        {
            m_Error = std::move(message);
            EE_CORE_ERROR("Render graph: {}", m_Error);
        }
        m_State = EState::Failed;
        return false;
    }

    bool RenderGraph::RequireBuilding()
    {
        if (m_State == EState::Building) return true;
        return Fail("Graph declarations cannot change after compilation or failure.");
    }

    bool RenderGraph::ValidateResource(uint32_t index, uint32_t generation, EResourceType type)
    {
        if (generation != m_Generation || index >= m_Resources.size() ||
            m_Resources[index].Type != type)
            return Fail("Resource handle is invalid, foreign, or has the wrong type.");
        const auto& resource = m_Resources[index];
        const bool valid = type == EResourceType::Texture
            ? resource.Texture->IsValid() : resource.NativeBuffer->IsValid();
        if (!valid) return Fail("Imported resource has been destroyed.");
        return true;
    }

    bool RenderGraph::ValidateImports()
    {
        for (uint32_t index = 0; index < m_Resources.size(); ++index)
            if (!ValidateResource(index, m_Generation, m_Resources[index].Type)) return false;
        return true;
    }

    bool RenderGraph::ValidatePassResources(uint32_t passIndex)
    {
        const auto& parameters = m_Passes[passIndex].Parameters;
        for (const auto& access : parameters.Textures)
        {
            if (!ValidateResource(
                access.Texture.Index,
                access.Texture.Generation,
                EResourceType::Texture
            )) return false;
        }
        for (const auto& access : parameters.Buffers)
        {
            if (!ValidateResource(
                access.Buffer.Index,
                access.Buffer.Generation,
                EResourceType::Buffer
            )) return false;
        }
        return true;
    }

    RGTextureHandle RenderGraph::ImportTexture(
        std::string name,
        Ref<Image> image,
        ERGInitialContents contents
    )
    {
        if (!RequireBuilding()) return {};
        if (!image || !image->IsValid() ||
            (contents != ERGInitialContents::Defined &&
                contents != ERGInitialContents::Undefined))
        {
            Fail("ImportTexture requires a valid image and initial-contents mode.");
            return {};
        }
        for (uint32_t index = 0; index < m_Resources.size(); ++index)
        {
            if (m_Resources[index].Texture != image) continue;
            if (m_Resources[index].Contents != contents)
            {
                Fail("Repeated image imports must agree on their initial contents.");
                return {};
            }
            return {index, m_Generation};
        }
        if (m_Resources.size() >= UINT32_MAX)
        {
            Fail("Too many graph resources.");
            return {};
        }
        const auto index = uint32_t(m_Resources.size());
        m_Resources.push_back({std::move(name), EResourceType::Texture,
            std::move(image), {}, contents});
        return {index, m_Generation};
    }

    RGBufferHandle RenderGraph::ImportBuffer(
        std::string name,
        Ref<Buffer> buffer,
        ERGInitialContents contents
    )
    {
        if (!RequireBuilding()) return {};
        if (!buffer || !buffer->IsValid() || buffer->GetSize() == 0 ||
            (contents != ERGInitialContents::Defined &&
                contents != ERGInitialContents::Undefined))
        {
            Fail("ImportBuffer requires a valid nonempty buffer and initial-contents mode.");
            return {};
        }
        for (uint32_t index = 0; index < m_Resources.size(); ++index)
        {
            if (m_Resources[index].NativeBuffer != buffer) continue;
            if (m_Resources[index].Contents != contents)
            {
                Fail("Repeated buffer imports must agree on their initial contents.");
                return {};
            }
            return {index, m_Generation};
        }
        if (m_Resources.size() >= UINT32_MAX)
        {
            Fail("Too many graph resources.");
            return {};
        }
        const auto index = uint32_t(m_Resources.size());
        m_Resources.push_back({std::move(name), EResourceType::Buffer,
            {}, std::move(buffer), contents});
        return {index, m_Generation};
    }

    bool RenderGraph::MarkExternalOutput(RGTextureHandle handle)
    {
        if (!RequireBuilding() ||
            !ValidateResource(handle.Index, handle.Generation, EResourceType::Texture))
            return false;
        m_Resources[handle.Index].ExternalOutput = true;
        return true;
    }

    bool RenderGraph::MarkExternalOutput(RGBufferHandle handle)
    {
        if (!RequireBuilding() ||
            !ValidateResource(handle.Index, handle.Generation, EResourceType::Buffer))
            return false;
        m_Resources[handle.Index].ExternalOutput = true;
        return true;
    }

    RGPassHandle RenderGraph::AddPass(
        std::string name,
        SRGPassParameters parameters,
        std::function<bool(const RenderGraphPassContext&)> execute,
        ERGPassFlags flags
    )
    {
        if (!RequireBuilding()) return {};
        if (!execute || (flags != ERGPassFlags::None && flags != ERGPassFlags::NeverCull))
        {
            Fail("Passes require an execution callback and valid flags.");
            return {};
        }
        std::vector<uint32_t> declared;
        const auto validate = [this, &declared](
            auto handle,
            EResourceType type,
            ERGAccess access
        )
        {
            if (!ValidateResource(handle.Index, handle.Generation, type)) return false;
            if (access != ERGAccess::Read && access != ERGAccess::Write &&
                access != ERGAccess::ReadWrite)
                return Fail("Pass resource access mode is invalid.");
            if (std::find(declared.begin(), declared.end(), handle.Index) != declared.end())
                return Fail("Declare each resource once; use ReadWrite for combined access.");
            declared.push_back(handle.Index);
            return true;
        };
        for (const auto& access : parameters.Textures)
            if (!validate(access.Texture, EResourceType::Texture, access.Access)) return {};
        for (const auto& access : parameters.Buffers)
            if (!validate(access.Buffer, EResourceType::Buffer, access.Access)) return {};
        if (m_Passes.size() >= UINT32_MAX)
        {
            Fail("Too many graph passes.");
            return {};
        }
        const auto index = uint32_t(m_Passes.size());
        m_Passes.push_back({std::move(parameters), std::move(execute), flags, {}});
        m_PassInfos.push_back({std::move(name)});
        return {index, m_Generation};
    }

    bool RenderGraph::Compile()
    {
        if (m_State == EState::Compiled) return ValidateImports();
        if (!RequireBuilding()) return false;
        if (!ValidateImports()) return false;
        struct SResourceState
        {
            uint32_t Writer = UINT32_MAX;
            std::vector<uint32_t> Readers;
        };
        std::vector<SResourceState> states(m_Resources.size());
        std::vector<uint32_t> dataMembership(m_Passes.size(), UINT32_MAX);
        std::vector<uint32_t> hazardMembership(m_Passes.size(), UINT32_MAX);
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
                else state.Readers.push_back(index);
                return true;
            };
            for (const auto& access : pass.Parameters.Textures)
                if (!visit(access.Texture.Index, access.Access)) return false;
            for (const auto& access : pass.Parameters.Buffers)
                if (!visit(access.Buffer.Index, access.Access)) return false;
            for (const auto predecessor : hazards)
                info.Dependencies.push_back({predecessor, m_Generation});
            info.Culled = true;
        }

        std::vector<uint32_t> pending;
        for (uint32_t index = 0; index < m_Resources.size(); ++index)
        {
            if (!m_Resources[index].ExternalOutput) continue;
            if (states[index].Writer == UINT32_MAX &&
                m_Resources[index].Contents == ERGInitialContents::Undefined)
                return Fail("External output has neither initial contents nor a producer.");
            if (states[index].Writer != UINT32_MAX) pending.push_back(states[index].Writer);
        }
        for (uint32_t index = 0; index < m_Passes.size(); ++index)
            if (m_Passes[index].Flags == ERGPassFlags::NeverCull) pending.push_back(index);
        while (!pending.empty())
        {
            const uint32_t index = pending.back();
            pending.pop_back();
            if (!m_PassInfos[index].Culled) continue;
            m_PassInfos[index].Culled = false;
            for (const auto producer : m_Passes[index].DataDependencies)
                pending.push_back(producer);
        }
        m_State = EState::Compiled;
        return true;
    }

    bool RenderGraph::Execute()
    {
        if (m_State == EState::Building && !Compile()) return false;
        if (m_State != EState::Compiled)
            return Fail("Graph cannot execute twice, recursively, or after failure.");
        if (!ValidateImports()) return false;
        m_State = EState::Executing;
        for (uint32_t index = 0; index < m_Passes.size(); ++index)
        {
            if (m_PassInfos[index].Culled) continue;
            if (!ValidatePassResources(index)) return false;
            m_ActivePass = index;
            const RenderGraphPassContext context(*this, index);
            const bool recorded = m_Passes[index].Execute(context);
            m_ActivePass = UINT32_MAX;
            if (!recorded || m_State != EState::Executing)
            {
                const auto message =
                    std::format("Pass '{}' failed to record.", m_PassInfos[index].Name);
                return Fail(message);
            }
            m_PassInfos[index].Executed = true;
        }
        for (uint32_t index = 0; index < m_Resources.size(); ++index)
        {
            if (m_Resources[index].ExternalOutput &&
                !ValidateResource(index, m_Generation, m_Resources[index].Type))
                return false;
        }
        m_State = EState::Executed;
        return true;
    }

    RenderGraphPassContext::RenderGraphPassContext(RenderGraph& graph, uint32_t passIndex)
      : m_Graph(graph), m_PassIndex(passIndex) {}

    Ref<Image> RenderGraphPassContext::GetTexture(RGTextureHandle handle) const
    {
        if (m_Graph.m_State != RenderGraph::EState::Executing ||
            m_Graph.m_ActivePass != m_PassIndex)
        {
            m_Graph.Fail("Graph resources can only be resolved inside the active callback.");
            return nullptr;
        }
        if (!m_Graph.ValidateResource(
            handle.Index,
            handle.Generation,
            RenderGraph::EResourceType::Texture
        )) return nullptr;
        for (const auto& access : m_Graph.m_Passes[m_PassIndex].Parameters.Textures)
            if (access.Texture.Index == handle.Index)
                return m_Graph.m_Resources[handle.Index].Texture;
        m_Graph.Fail("Pass tried to resolve an undeclared image.");
        return nullptr;
    }

    Ref<Buffer> RenderGraphPassContext::GetBuffer(RGBufferHandle handle) const
    {
        if (m_Graph.m_State != RenderGraph::EState::Executing ||
            m_Graph.m_ActivePass != m_PassIndex)
        {
            m_Graph.Fail("Graph resources can only be resolved inside the active callback.");
            return nullptr;
        }
        if (!m_Graph.ValidateResource(
            handle.Index,
            handle.Generation,
            RenderGraph::EResourceType::Buffer
        )) return nullptr;
        for (const auto& access : m_Graph.m_Passes[m_PassIndex].Parameters.Buffers)
            if (access.Buffer.Index == handle.Index)
                return m_Graph.m_Resources[handle.Index].NativeBuffer;
        m_Graph.Fail("Pass tried to resolve an undeclared buffer.");
        return nullptr;
    }
}
