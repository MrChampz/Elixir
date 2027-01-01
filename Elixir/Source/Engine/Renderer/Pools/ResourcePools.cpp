#include "epch.h"
#include "ResourcePools.h"

namespace Elixir::Renderer
{
    namespace
    {
        const GraphicsContext* s_Context = nullptr;
        Scope<ImagePool> s_ImagePool;
        Scope<BufferPool> s_BufferPool;
    }

    void ResourcePools::Initialize(const GraphicsContext& context)
    {
        Initialize(
            context,
            CreateScope<ImagePool>(context),
            CreateScope<BufferPool>(context)
        );
    }

    void ResourcePools::Initialize(
        const GraphicsContext& context,
        Scope<ImagePool> images,
        Scope<BufferPool> buffers
    )
    {
        if (s_Context)
        {
            EE_CORE_ERROR("Shut down the resource pools before initializing them again.")
            return;
        }

        s_Context = &context;
        s_ImagePool = std::move(images);
        s_BufferPool = std::move(buffers);
    }

    void ResourcePools::Shutdown()
    {
        s_ImagePool.reset();
        s_BufferPool.reset();
        s_Context = nullptr;
    }

    void ResourcePools::BeginFrame()
    {
        if (s_ImagePool)
            s_ImagePool->BeginFrame();

        if (s_BufferPool)
            s_BufferPool->BeginFrame();
    }

    bool ResourcePools::IsInitialized(const GraphicsContext& context)
    {
        return s_Context == &context;
    }

    ImagePool* ResourcePools::GetImagePool(const GraphicsContext& context)
    {
        if (!IsInitialized(context))
        {
            EE_CORE_ERROR("The image pool is not initialized with this graphics context.")
            return nullptr;
        }

        return s_ImagePool.get();
    }

    BufferPool* ResourcePools::GetBufferPool(const GraphicsContext& context)
    {
        if (!IsInitialized(context))
        {
            EE_CORE_ERROR("The buffer pool is not initialized with this graphics context.")
            return nullptr;
        }

        return s_BufferPool.get();
    }
}
