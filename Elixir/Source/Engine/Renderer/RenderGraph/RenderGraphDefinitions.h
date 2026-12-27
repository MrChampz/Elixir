#pragma once

#include <Engine/Core/Handle.h>
#include <Engine/Graphics/GraphicsTypes.h>

namespace Elixir
{
    class Buffer;
    class Image;
}

namespace Elixir::Renderer
{
    class RenderGraphPassContext;
    struct SRGPass;

    /** Identifies an image registered in one render graph. */
    using SRGImageHandle = SHandle<Image>;

    /** Identifies a buffer registered in one render graph. */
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

    /** @brief Controls whether a pass may be removed when its results are unused. */
    enum class ERGPassFlags : uint8_t
    {
        /** Removes the pass when no output or retained pass needs its results. */
        None,

        /** Keeps a pass with an observable effect not represented by its outputs. */
        NeverCull
    };

    /**
     * @brief Declares how a pass uses a registered image.
     *
     * Declare the image that receives color output as SRGPassParameters::RenderTarget and the
     * image used for depth testing as SRGPassParameters::DepthStencil.
     */
    struct SRGImageAccess
    {
        SRGImageHandle Image;

        /** GPU access made by the pass. Every pass must set it. */
        EResourceAccess Access = EResourceAccess::None;
    };

    /** @brief Declares how a pass uses a registered buffer. */
    struct SRGBufferAccess
    {
        SRGBufferHandle Buffer;

        /** GPU access made by the pass. Every pass must set it. */
        EResourceAccess Access = EResourceAccess::None;
    };

    /** @brief Declares the image that receives the color output of a pass. */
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
    struct SRGDepthStencilRenderTarget
    {
        /** Image with one mip level, one array layer, and the size of the render target. */
        SRGImageHandle Image;

        /**
         * What happens to the earlier depth and stencil. Clear and NoAction do not need them,
         * so the graph can cull the passes that wrote them.
         */
        ELoadAction LoadAction = ELoadAction::Load;

        /** Depth used only by ELoadAction::Clear, which also clears stencil to zero. */
        float ClearDepth = 1.0f;
    };

    /** @brief Lists every graph resource used by a pass, once per resource. */
    struct SRGPassParameters
    {
        std::vector<SRGImageAccess> Images;
        std::vector<SRGBufferAccess> Buffers;

        /**
         * Optional color output. The graph begins rendering to it before the callback, with a
         * viewport and scissor that cover the image, and ends rendering afterwards.
         */
        std::optional<SRGRenderTarget> RenderTarget;

        /**
         * Optional depth and stencil of the rendering that RenderTarget begins. Requires a
         * render target. The graph treats it as written, even if the pass only tests it.
         */
        std::optional<SRGDepthStencilRenderTarget> DepthStencil;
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
