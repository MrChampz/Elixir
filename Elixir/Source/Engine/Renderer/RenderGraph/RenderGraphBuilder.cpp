#include "epch.h"
#include "RenderGraphBuilder.h"

#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/Image.h>
#include <Engine/Graphics/Utils.h>
#include <Engine/Renderer/Pools/ResourcePools.h>
#include <Engine/Renderer/RenderGraph/RenderGraphValidator.h>

namespace Elixir::Renderer
{
    namespace
    {
        std::atomic<uint64_t> NextGraphGeneration{ 1 };

        /** What an access does with the contents that a resource already has. */
        enum class EPriorContents : uint8_t
        {
            /** Reads them, so they must exist. */
            Required,

            /** Keeps those that it does not overwrite. */
            Preserved,

            /** Replaces all of them. */
            Discarded
        };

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

            /** Pass that holds the barrier shared by those reads. */
            uint32_t ReadPass = 0;

            /** Index of that barrier in the pass. */
            size_t ReadBarrier = 0;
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
         * @tparam T Access type: SRGImageAccess, SRGBufferAccess, or SRGRenderTarget.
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
         * @brief Checks that targets are declared once and only as targets.
         * @param pass Diagnostic pass name.
         * @param parameters Resources used by the pass.
         * @return False after logging an error.
         */
        bool CheckTargets(const std::string_view pass, const SRGPassParameters& parameters)
        {
            const auto& targets = parameters.RenderTargets;
            const auto& depth = parameters.DepthStencil;

            if (targets.size() > MAX_RENDER_TARGETS)
            {
                EE_CORE_ERROR(
                    "Render graph: Pass '{}' has {} render targets, but the limit is {}.",
                    pass,
                    targets.size(),
                    MAX_RENDER_TARGETS
                )
                return false;
            }

            const auto readsDepth = depth && depth->Access == EDepthStencilAccess::Read;
            if (readsDepth && depth->LoadAction != ELoadAction::Load)
            {
                EE_CORE_ERROR(
                    "Render graph: Pass '{}' must load its read-only depth-stencil target.",
                    pass
                )
                return false;
            }

            const auto isRenderTarget = [&targets](const SRGImageHandle image)
            {
                const auto found = std::ranges::find(
                    targets,
                    image.Index,
                    [](const SRGRenderTarget& target) { return target.Image.Index; }
                );
                return found != targets.end();
            };

            if (depth && isRenderTarget(depth->Image))
            {
                EE_CORE_ERROR(
                    "Render graph: Pass '{}' uses one image as render and depth-stencil "
                    "target.",
                    pass
                )
                return false;
            }

            constexpr auto depthAccesses = EResourceAccess::DepthStencilRead |
                EResourceAccess::DepthStencilWrite;

            for (const auto& access : parameters.Images)
            {
                if (HasAnyFlags(access.Access, EResourceAccess::RenderTarget | depthAccesses))
                {
                    EE_CORE_ERROR(
                        "Render graph: Pass '{}' must declare its targets as "
                        "SRGPassParameters::RenderTargets and DepthStencil.",
                        pass
                    )
                    return false;
                }

                const auto isDepth = depth && depth->Image.Index == access.Image.Index;

                // Shaders can sample the depth that the pass only tests.
                const auto samplesReadOnlyDepth = isDepth && readsDepth &&
                    access.Access == EResourceAccess::ShaderReadGraphics;

                if (isRenderTarget(access.Image) || (isDepth && !samplesReadOnlyDepth))
                {
                    EE_CORE_ERROR(
                        "Render graph: Pass '{}' also declares a target as an image access. "
                        "Only graphics shaders can read a target, when it is read-only depth.",
                        pass
                    )
                    return false;
                }
            }

            return true;
        }

        /**
         * @brief Returns the target whose size every other target of a pass must have.
         * @param parameters Resources used by the pass.
         * @return The first render target, else the depth-stencil target, else no image.
         */
        SRGImageHandle GetReferenceTarget(const SRGPassParameters& parameters)
        {
            if (!parameters.RenderTargets.empty())
                return parameters.RenderTargets.front().Image;

            return parameters.DepthStencil
                ? parameters.DepthStencil->Image
                : SRGImageHandle{};
        }

        /**
         * @brief Returns the access that a pass makes to its depth-stencil target.
         * @param target Depth-stencil target of the pass.
         */
        EResourceAccess GetDepthStencilAccess(const SRGDepthStencil& target)
        {
            return target.Access == EDepthStencilAccess::Read
                ? EResourceAccess::DepthStencilRead
                : EResourceAccess::DepthStencilWrite;
        }

        /**
         * @brief Returns the usages that an image needs for an access.
         * @param access Access declared by a pass.
         */
        EImageUsage GetRequiredImageUsage(const EResourceAccess access)
        {
            constexpr auto shaderReads = EResourceAccess::ShaderReadGraphics |
                EResourceAccess::ShaderReadCompute;
            constexpr auto shaderWrites = EResourceAccess::ShaderWriteGraphics |
                EResourceAccess::ShaderWriteCompute;

            auto usage = (EImageUsage)0;
            if (HasAnyFlags(access, shaderReads))
                usage |= EImageUsage::Sampled;
            if (HasAnyFlags(access, shaderWrites))
                usage |= EImageUsage::Storage;
            if (HasAnyFlags(access, EResourceAccess::TransferSrc))
                usage |= EImageUsage::TransferSrc;
            if (HasAnyFlags(access, EResourceAccess::TransferDst))
                usage |= EImageUsage::TransferDst;
            return usage;
        }

        /**
         * @brief Returns the usages that a buffer needs for an access.
         * @param access Access declared by a pass.
         */
        EBufferUsage GetRequiredBufferUsage(const EResourceAccess access)
        {
            constexpr auto shaderAccesses = EResourceAccess::ShaderReadGraphics |
                EResourceAccess::ShaderReadCompute |
                EResourceAccess::ShaderWriteGraphics |
                EResourceAccess::ShaderWriteCompute;

            auto usage = (EBufferUsage)0;
            if (HasAnyFlags(access, EResourceAccess::IndirectBuffer))
                usage |= EBufferUsage::IndirectBuffer;
            if (HasAnyFlags(access, EResourceAccess::VertexBuffer))
                usage |= EBufferUsage::VertexBuffer;
            if (HasAnyFlags(access, EResourceAccess::IndexBuffer))
                usage |= EBufferUsage::IndexBuffer;
            if (HasAnyFlags(access, EResourceAccess::ConstantBuffer))
                usage |= EBufferUsage::UniformBuffer;
            if (HasAnyFlags(access, shaderAccesses))
                usage |= EBufferUsage::StorageBuffer;
            if (HasAnyFlags(access, EResourceAccess::TransferSrc))
                usage |= EBufferUsage::TransferSrc;
            if (HasAnyFlags(access, EResourceAccess::TransferDst))
                usage |= EBufferUsage::TransferDst;
            return usage;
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

    RenderGraphBuilder::RenderGraphBuilder(const GraphicsContext& context)
      : m_Context(context)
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

        const auto handle = FindImage(image);
        if (handle.IsValid())
        {
            const auto& entry = entries[handle.Index];
            if (!RenderGraphValidator::ValidateInitialContents(
                entry.Name,
                entry.Contents,
                contents
            ))
            {
                m_Failed = true;
                return {};
            }

            return handle;
        }

        if (entries.size() >= UINT32_MAX)
        {
            EE_CORE_ERROR("Render graph: Too many resources to register '{}'.", name)
            m_Failed = true;
            return {};
        }

        const auto index = (uint32_t)entries.size();

        const SRGImageInfo info{ .Extent = image->GetExtent(), .Format = image->GetFormat() };

        entries.push_back({
            .Name = std::move(name),
            .Buffer = {},
            .ImageInfo = info,
            .Image = std::move(image),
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

        const SRGBufferInfo info{ .Size = buffer->GetSize() };

        entries.push_back({
            .Name = std::move(name),
            .BufferInfo = info,
            .Buffer = std::move(buffer),
            .Image = {},
            .Contents = contents
        });

        return { index, m_Resources.Generation };
    }

    SRGImageHandle RenderGraphBuilder::CreateImage(std::string name, const SRGImageInfo& info)
    {
        if (m_Failed)
            return {};

        if (!ResourcePools::GetImagePool(m_Context))
        {
            EE_CORE_ERROR(
                "Render graph: Creating image '{}' requires initialized resource pools.",
                name
            )
            m_Failed = true;
            return {};
        }

        const auto& extent = info.Extent;
        if (!extent.Width || !extent.Height || info.Format == EImageFormat::Undefined)
        {
            EE_CORE_ERROR("Render graph: Image '{}' requires an extent and a format.", name)
            m_Failed = true;
            return {};
        }

        if (extent.Depth != 1)
        {
            EE_CORE_ERROR("Render graph: Image '{}' requires a depth of one.", name)
            m_Failed = true;
            return {};
        }

        auto& entries = m_Resources.Entries;
        if (entries.size() >= UINT32_MAX)
        {
            EE_CORE_ERROR("Render graph: Too many resources to create '{}'.", name)
            m_Failed = true;
            return {};
        }

        const auto index = (uint32_t)entries.size();

        entries.push_back({
            .Name = std::move(name),
            .Buffer = {},
            .ImageInfo = info,
            .Image = {},
            .Contents = ERGInitialContents::None
        });

        return { index, m_Resources.Generation };
    }

    SRGBufferHandle RenderGraphBuilder::CreateBuffer(
        std::string name,
        const SRGBufferInfo& info
    )
    {
        if (m_Failed)
            return {};

        if (!ResourcePools::GetBufferPool(m_Context))
        {
            EE_CORE_ERROR(
                "Render graph: Creating buffer '{}' requires initialized resource pools.",
                name
            )
            m_Failed = true;
            return {};
        }

        if (info.Size == 0 || info.Size % sizeof(uint32_t) != 0)
        {
            EE_CORE_ERROR(
                "Render graph: Buffer '{}' requires a size that is a multiple of four.",
                name
            )
            m_Failed = true;
            return {};
        }

        auto& entries = m_Resources.Entries;
        if (entries.size() >= UINT32_MAX)
        {
            EE_CORE_ERROR("Render graph: Too many resources to create '{}'.", name)
            m_Failed = true;
            return {};
        }

        const auto index = (uint32_t)entries.size();

        entries.push_back({
            .Name = std::move(name),
            .BufferInfo = info,
            .Buffer = {},
            .Image = {},
            .Contents = ERGInitialContents::None
        });

        return { index, m_Resources.Generation };
    }

    std::optional<SRGImageInfo> RenderGraphBuilder::GetImageInfo(
        const SRGImageHandle handle
    ) const
    {
        const auto* resource = m_Resources.Find(handle);
        return resource ? resource->ImageInfo : std::nullopt;
    }

    std::optional<SRGBufferInfo> RenderGraphBuilder::GetBufferInfo(
        const SRGBufferHandle handle
    ) const
    {
        const auto* resource = m_Resources.Find(handle);
        return resource ? resource->BufferInfo : std::nullopt;
    }

    SRGImageHandle RenderGraphBuilder::FindImage(const Ref<Image>& image) const
    {
        // The entries of buffers and created images have no image.
        if (!image) return {};

        const auto& entries = m_Resources.Entries;
        for (uint32_t index = 0; index < entries.size(); ++index)
        {
            if (entries[index].Image == image)
                return { index, m_Resources.Generation };
        }

        return {};
    }

    void RenderGraphBuilder::MarkOutput(const SRGImageHandle handle)
    {
        MarkResourceOutput(handle);
    }

    void RenderGraphBuilder::MarkOutput(const SRGBufferHandle handle)
    {
        MarkResourceOutput(handle);
    }

    void RenderGraphBuilder::UseExternalAccess(
        const SRGBufferHandle handle,
        const EResourceAccess access
    )
    {
        if (m_Failed)
            return;

        const auto* resource = m_Resources.Find(handle);
        if (!resource)
        {
            EE_CORE_ERROR(
                "Render graph: UseExternalAccess requires a buffer handle from this graph."
            )
            m_Failed = true;
            return;
        }

        if (!resource->Buffer)
        {
            EE_CORE_ERROR(
                "Render graph: Created buffer '{}' cannot have external access, because it "
                "exists only in this graph.",
                resource->Name
            )
            m_Failed = true;
            return;
        }

        if (access == EResourceAccess::None || Utils::IsWriteAccess(access))
        {
            EE_CORE_ERROR(
                "Render graph: External access to '{}' must only read it.",
                resource->Name
            )
            m_Failed = true;
            return;
        }

        if (resource->ExternalAccess != EResourceAccess::None)
        {
            EE_CORE_ERROR(
                "Render graph: Buffer '{}' already has external access.",
                resource->Name
            )
            m_Failed = true;
            return;
        }

        if (!RenderGraphValidator::ValidateExternalAccess(
            resource->Name,
            *resource->Buffer,
            access
        ))
        {
            m_Failed = true;
            return;
        }

        m_Resources.Entries[handle.Index].ExternalAccess = access;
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
            const auto* resource = m_Resources.Find(access.Buffer);
            if (!resource)
            {
                EE_CORE_ERROR(
                    "Render graph: Pass '{}' uses an invalid or foreign buffer handle.",
                    name
                )
                m_Failed = true;
                return {};
            }

            if (resource->ExternalAccess != EResourceAccess::None)
            {
                EE_CORE_ERROR(
                    "Render graph: Pass '{}' declares buffer '{}' after UseExternalAccess.",
                    name,
                    resource->Name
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

        for (const auto& target : parameters.RenderTargets)
        {
            if (!m_Resources.Find(target.Image))
            {
                EE_CORE_ERROR(
                    "Render graph: Pass '{}' uses an invalid or foreign render target handle.",
                    name
                )
                m_Failed = true;
                return {};
            }
        }

        if (parameters.DepthStencil &&
            !m_Resources.Find(parameters.DepthStencil->Image))
        {
            EE_CORE_ERROR(
                "Render graph: Pass '{}' uses an invalid or foreign depth-stencil target "
                "handle.",
                name
            )
            m_Failed = true;
            return {};
        }

        if (!CheckDeclaredOnce(name, parameters.Images, &SRGImageAccess::Image) ||
            !CheckDeclaredOnce(name, parameters.Buffers, &SRGBufferAccess::Buffer) ||
            !CheckDeclaredOnce(name, parameters.RenderTargets, &SRGRenderTarget::Image) ||
            !CheckTargets(name, parameters))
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

            // A created image gets only the usages that the graph deduces from its accesses.
            const auto usage = resource.Image
                ? resource.Image->GetUsage()
                : GetRequiredImageUsage(access.Access);

            if (!RenderGraphValidator::ValidateImageAccess(
                name,
                resource.Name,
                usage,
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

            // A created buffer gets only the usages that the graph deduces from its accesses.
            const auto usage = resource.Buffer
                ? resource.Buffer->GetUsage()
                : GetRequiredBufferUsage(access.Access);

            if (!RenderGraphValidator::ValidateBufferAccess(
                name,
                resource.Name,
                usage,
                access.Access
            ))
            {
                m_Failed = true;
                return {};
            }
        }

        const auto referenceTarget = GetReferenceTarget(parameters);

        for (const auto& target : parameters.RenderTargets)
        {
            const auto& resource = m_Resources.Entries[target.Image.Index];
            if (resource.Image && !RenderGraphValidator::ValidateRenderTarget(
                name,
                resource.Name,
                *resource.Image
            ))
            {
                m_Failed = true;
                return {};
            }

            if (!RenderGraphValidator::ValidateTargetExtent(
                name,
                resource.Name,
                GetImageInfo(target.Image)->Extent,
                GetImageInfo(referenceTarget)->Extent
            ))
            {
                m_Failed = true;
                return {};
            }
        }

        if (parameters.DepthStencil)
        {
            const auto& depth = m_Resources.Entries[parameters.DepthStencil->Image.Index];
            if (depth.Image && !RenderGraphValidator::ValidateDepthStencil(
                name,
                depth.Name,
                *depth.Image
            ))
            {
                m_Failed = true;
                return {};
            }

            if (!RenderGraphValidator::ValidateTargetExtent(
                name,
                depth.Name,
                GetImageInfo(parameters.DepthStencil->Image)->Extent,
                GetImageInfo(referenceTarget)->Extent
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

        // The pass can read these buffers without declaring them, so assume that it does.
        const auto& entries = m_Resources.Entries;
        for (uint32_t entry = 0; entry < entries.size(); ++entry)
        {
            const auto access = entries[entry].ExternalAccess;
            if (access != EResourceAccess::None)
                parameters.Buffers.push_back({{ entry, m_Resources.Generation }, access });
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
                const bool writes,
                const EPriorContents prior
            )
            {
                const auto& resource = entries[resourceIndex];
                auto& usage = usages[resourceIndex];

                if (usage.Writer.IsValid())
                {
                    pass.Dependencies.push_back(usage.Writer);
                    if (prior != EPriorContents::Discarded)
                        pass.Producers.push_back(usage.Writer);
                }
                else if (prior == EPriorContents::Required &&
                    resource.Contents == ERGInitialContents::None)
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
                const auto writes = Utils::IsWriteAccess(access.Access);
                const auto prior = writes
                    ? EPriorContents::Preserved
                    : EPriorContents::Required;

                if (!recordAccess(access.Image.Index, writes, prior))
                    return std::nullopt;
            }

            for (const auto& access : pass.Parameters.Buffers)
            {
                const auto writes = Utils::IsWriteAccess(access.Access);
                const auto prior = writes
                    ? EPriorContents::Preserved
                    : EPriorContents::Required;

                if (!recordAccess(access.Buffer.Index, writes, prior))
                    return std::nullopt;
            }

            const auto recordTarget = [&](const auto& target, const bool writes)
            {
                const auto prior = target.LoadAction == ELoadAction::Load
                    ? EPriorContents::Required
                    : EPriorContents::Discarded;
                return recordAccess(target.Image.Index, writes, prior);
            };

            for (const auto& target : pass.Parameters.RenderTargets)
            {
                if (!recordTarget(target, true))
                    return std::nullopt;
            }

            const auto& depth = pass.Parameters.DepthStencil;
            const auto writesDepth = depth && depth->Access == EDepthStencilAccess::Write;
            if (depth && !recordTarget(*depth, writesDepth))
                return std::nullopt;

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

        if (!AcquireImages() || !AcquireBuffers())
            return std::nullopt;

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
                .Barriers = std::move(pass.Barriers),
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

    bool RenderGraphBuilder::AcquireImages()
    {
        auto& entries = m_Resources.Entries;
        auto* pool = ResourcePools::GetImagePool(m_Context);

        std::vector usages(entries.size(), (EImageUsage)0);
        for (const auto& pass : m_Passes)
        {
            if (!pass.Retained)
                continue;

            for (const auto& access : pass.Parameters.Images)
            {
                usages[access.Image.Index] |= GetRequiredImageUsage(access.Access);
            }

            for (const auto& target : pass.Parameters.RenderTargets)
                usages[target.Image.Index] |= EImageUsage::RenderTarget;

            if (const auto& target = pass.Parameters.DepthStencil)
                usages[target->Image.Index] |= EImageUsage::DepthStencil;
        }

        for (size_t index = 0; index < entries.size(); ++index)
        {
            auto& entry = entries[index];

            // External images already have storage. Buffers and unused images have no usages.
            if (entry.Image || usages[index] == (EImageUsage)0)
                continue;

            if (!pool)
            {
                EE_CORE_ERROR(
                    "Render graph: Creating image '{}' requires initialized resource pools.",
                    entry.Name
                )
                return false;
            }

            const auto& info = *entry.ImageInfo;
            entry.PooledImage = pool->Acquire({
                .Width = info.Extent.Width,
                .Height = info.Extent.Height,
                .Depth = info.Extent.Depth,
                .Format = info.Format,
                .Usage = usages[index],
                .InitialLayout = EImageLayout::General
            });

            if (!entry.PooledImage)
            {
                EE_CORE_ERROR("Render graph: Image '{}' could not be created.", entry.Name)
                return false;
            }

            entry.Image = entry.PooledImage->Image;
        }

        return true;
    }

    bool RenderGraphBuilder::AcquireBuffers()
    {
        auto& entries = m_Resources.Entries;
        auto* pool = ResourcePools::GetBufferPool(m_Context);

        std::vector usages(entries.size(), (EBufferUsage)0);
        for (const auto& pass : m_Passes)
        {
            if (!pass.Retained)
                continue;

            for (const auto& access : pass.Parameters.Buffers)
                usages[access.Buffer.Index] |= GetRequiredBufferUsage(access.Access);
        }

        for (size_t index = 0; index < entries.size(); ++index)
        {
            auto& entry = entries[index];

            // External buffers already have storage. Images and unused buffers have no usages.
            if (entry.Buffer || usages[index] == (EBufferUsage)0)
                continue;

            if (!pool)
            {
                EE_CORE_ERROR(
                    "Render graph: Creating buffer '{}' requires initialized resource pools.",
                    entry.Name
                )
                return false;
            }

            entry.PooledBuffer = pool->Acquire({
                .Size = entry.BufferInfo->Size,
                .Usage = usages[index]
            });

            if (!entry.PooledBuffer)
            {
                EE_CORE_ERROR("Render graph: Buffer '{}' could not be created.", entry.Name)
                return false;
            }

            entry.Buffer = entry.PooledBuffer->Buffer;
        }

        return true;
    }

    void RenderGraphBuilder::PlanBarriers()
    {
        std::vector<SResourceState> states(m_Resources.Entries.size());

        const auto planAccess = [this, &states](
            const uint32_t index,
            const auto resource,
            const EResourceAccess access
        )
        {
            auto& state = states[resource.Index];
            auto& barriers = m_Passes[index].Barriers;

            if (Utils::IsWriteAccess(access))
            {
                // Wait for the last write even after reads. MoltenVK does not chain two
                // barriers when the stage between them is idle.
                const auto before = state.Write | state.Reads;
                barriers.push_back({ resource, before, access });
                state = { .Write = access };
                return;
            }

            // Reads do not wait for each other, so one barrier before the first is enough.
            if (state.Reads != EResourceAccess::None)
            {
                m_Passes[state.ReadPass].Barriers[state.ReadBarrier].After |= access;
            }
            else
            {
                state.ReadPass = index;
                state.ReadBarrier = barriers.size();
                barriers.push_back({ resource, state.Write, access });
            }

            state.Reads |= access;
        };

        for (uint32_t index = 0; index < m_Passes.size(); ++index)
        {
            const auto& pass = m_Passes[index];
            if (!pass.Retained)
                continue;

            for (const auto& access : pass.Parameters.Images)
                planAccess(index, access.Image, access.Access);

            for (const auto& access : pass.Parameters.Buffers)
                planAccess(index, access.Buffer, access.Access);

            for (const auto& target : pass.Parameters.RenderTargets)
                planAccess(index, target.Image, EResourceAccess::RenderTarget);

            if (const auto& target = pass.Parameters.DepthStencil)
                planAccess(index, target->Image, GetDepthStencilAccess(*target));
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

        if (!resource->Image && !resource->Buffer)
        {
            EE_CORE_ERROR(
                "Render graph: Created resource '{}' cannot be an output, because its "
                "contents are lost after the graph executes.",
                resource->Name
            )
            m_Failed = true;
            return;
        }

        m_Resources.Entries[handle.Index].Output = true;
    }
}
