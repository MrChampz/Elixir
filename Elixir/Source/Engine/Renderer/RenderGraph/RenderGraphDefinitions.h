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

    /** @brief Declares how a pass uses a registered image. */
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

    /** @brief Lists every graph resource used by a pass, once per resource. */
    struct SRGPassParameters
    {
        std::vector<SRGImageAccess> Images;
        std::vector<SRGBufferAccess> Buffers;
    };

    /** @brief Orders the accesses to an image before a pass executes. */
    struct SRGImageBarrier
    {
        SRGImageHandle Image;

        /** Accesses that must finish first. */
        EResourceAccess Before = EResourceAccess::Unknown;

        /** Accesses that must wait, including those of later passes that only read. */
        EResourceAccess After = EResourceAccess::None;
    };

    /** @brief Orders the accesses to a buffer before a pass executes. */
    struct SRGBufferBarrier
    {
        SRGBufferHandle Buffer;

        /** Accesses that must finish first. */
        EResourceAccess Before = EResourceAccess::Unknown;

        /** Accesses that must wait, including those of later passes that only read. */
        EResourceAccess After = EResourceAccess::None;
    };
}
