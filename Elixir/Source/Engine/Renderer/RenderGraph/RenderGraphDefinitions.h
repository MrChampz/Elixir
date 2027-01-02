#pragma once

#include <Engine/Core/Handle.h>
#include <Engine/Graphics/GraphicsTypes.h>
#include <Engine/Graphics/Image.h>

namespace Elixir::Renderer
{
    class RenderGraphPassContext;
    struct SRGPass;

    /** Identifies an image registered or created in one render graph. */
    using SRGImageHandle = SHandle<Image>;

    /** Identifies a buffer registered or created in one render graph. */
    using SRGBufferHandle = SHandle<Buffer>;

    /** Identifies a pass declared in one render graph. */
    using SRGPassHandle = SHandle<SRGPass>;

    /** Records one pass. */
    using RGExecutionFunc = std::function<void(const RenderGraphPassContext&)>;

    /** @brief Describes whether an external resource can be read before its first write. */
    enum class ERGInitialContents : uint8_t
    {
        /** The resource already has contents that passes can read. */
        Existing,

        /** The resource has no usable contents until a pass writes to it. */
        None
    };

    /**
     * @brief Describes an image of a graph.
     *
     * An image that the graph creates has two dimensions, one mip level, and one array layer.
     */
    struct SRGImageInfo
    {
        /** Size in texels. For an external image, the size of its base level. */
        Extent3D Extent{ 0, 0, 1 };

        /** Format of the texels. An image that the graph creates needs a defined format. */
        EImageFormat Format = EImageFormat::Undefined;

        /**
         * @brief Compares two descriptions.
         * @param other Description to compare with.
         */
        bool operator==(const SRGImageInfo& other) const
        {
            return Extent == other.Extent && Format == other.Format;
        }
    };

    /** @brief Describes a buffer of a graph. */
    struct SRGBufferInfo
    {
        /** Size in bytes. A buffer that the graph creates needs a multiple of four. */
        size_t Size = 0;

        /**
         * @brief Compares two descriptions.
         * @param other Description to compare with.
         */
        bool operator==(const SRGBufferInfo& other) const { return Size == other.Size; }
    };

    /** @brief Controls whether a pass may be removed when its results are unused. */
    enum class ERGPassFlags : uint8_t
    {
        /** Removes the pass when no output or retained pass needs its results. */
        None,

        /** Keeps a pass with an observable effect not represented by its outputs. */
        NeverCull
    };

    /**
     * @brief Declares how a pass uses an image of the graph.
     *
     * Declare the images that receive color output as SRGPassParameters::RenderTargets and the
     * image used for depth testing as SRGPassParameters::DepthStencil. If that depth is
     * read-only and the pass also samples it, declare it here too, with ShaderReadGraphics.
     */
    struct SRGImageAccess
    {
        /** Image that the pass uses. */
        SRGImageHandle Image;

        /** GPU access made by the pass. Every pass must set it. */
        EResourceAccess Access = EResourceAccess::None;
    };

    /** @brief Declares how a pass uses a buffer of the graph. */
    struct SRGBufferAccess
    {
        /** Buffer that the pass uses. */
        SRGBufferHandle Buffer;

        /** GPU access made by the pass. Every pass must set it. */
        EResourceAccess Access = EResourceAccess::None;
    };

    /** @brief Declares an image that receives color output of a pass. */
    struct SRGRenderTarget
    {
        /** Image with one mip level, one array layer, and a depth of one. */
        SRGImageHandle Image;

        /**
         * What happens to the earlier contents. Clear and NoAction do not need them, so the
         * graph can cull the passes that wrote them. Use NoAction only when the pass covers
         * every pixel.
         */
        ELoadAction LoadAction = ELoadAction::Load;

        /** Linear RGBA color used only by ELoadAction::Clear. */
        glm::vec4 ClearColor{ 0.0f };
    };

    /** @brief Declares the image that a pass uses for depth and stencil testing. */
    struct SRGDepthStencil
    {
        /** Image with one mip level, one array layer, and the size of the render targets. */
        SRGImageHandle Image;

        /**
         * What happens to the earlier depth and stencil. Clear and NoAction do not need them,
         * so the graph can cull the passes that wrote them.
         */
        ELoadAction LoadAction = ELoadAction::Load;

        /**
         * Depth used only by ELoadAction::Clear, which also clears stencil to zero. Cameras
         * give a depth of zero to the far plane.
         */
        float ClearDepth = 0.0f;

        /**
         * What the pass can do with depth and stencil. With EDepthStencilAccess::Read, it can
         * also sample the image, and does not wait for other passes that only read it.
         */
        EDepthStencilAccess Access = EDepthStencilAccess::Write;
    };

    /**
     * @brief Lists every graph resource used by a pass.
     *
     * List each resource once. Only a read-only DepthStencil can also be in Images.
     */
    struct SRGPassParameters
    {
        /** Images that the pass uses in shaders or copies. */
        std::vector<SRGImageAccess> Images;

        /** Buffers that the pass uses. */
        std::vector<SRGBufferAccess> Buffers;

        /**
         * Optional color output, at most MAX_RENDER_TARGETS images of the same size. The pixel
         * shader writes SV_Target0 to the first, SV_Target1 to the second, and so on.
         *
         * The graph begins rendering to them before the callback, with a viewport and scissor
         * that cover the images, and ends rendering afterwards. It does the same for a pass
         * that only has a DepthStencil.
         */
        std::vector<SRGRenderTarget> RenderTargets;

        /**
         * Optional depth and stencil, with the size of the render targets. Without render
         * targets, the pass only renders depth, as shadow maps do. The graph treats it as
         * written unless it is read-only.
         */
        std::optional<SRGDepthStencil> DepthStencil;
    };

    /** @brief Orders the accesses to one resource before a pass executes. */
    struct SRGBarrier
    {
        /** Image or buffer whose accesses are ordered. */
        std::variant<SRGImageHandle, SRGBufferHandle> Resource;

        /** Accesses that must finish first. */
        EResourceAccess Before = EResourceAccess::Unknown;

        /** Accesses that must wait, including those of later passes that only read. */
        EResourceAccess After = EResourceAccess::None;
    };
}
