#pragma once

#include <Engine/Core/Handle.h>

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
    using RGImageHandle = SHandle<Image>;

    /** Identifies a buffer registered in one render graph. */
    using RGBufferHandle = SHandle<Buffer>;

    /** Identifies a pass declared in one render graph. */
    using RGPassHandle = SHandle<SRGPass>;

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

    /** @brief Declares how a pass accesses a whole resource. */
    enum class ERGAccess : uint8_t
    {
        /** Uses the current contents without changing them. */
        Read,

        /**
         * Replaces all prior contents. Earlier passes that only produced those contents
         * may be culled, so use ReadWrite when any part of them must remain.
         */
        Write,

        /** Preserves prior contents, including attachment loads and partial writes. */
        ReadWrite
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
        RGImageHandle Image;
        ERGAccess Access = ERGAccess::Read;
    };

    /** @brief Declares how a pass uses a registered buffer. */
    struct SRGBufferAccess
    {
        RGBufferHandle Buffer;
        ERGAccess Access = ERGAccess::Read;
    };

    /** @brief Lists every graph resource used by a pass, once per resource. */
    struct SRGPassParameters
    {
        std::vector<SRGImageAccess> Images;
        std::vector<SRGBufferAccess> Buffers;
    };
}
