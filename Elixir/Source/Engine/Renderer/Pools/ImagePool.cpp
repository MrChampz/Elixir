#include "epch.h"
#include "ImagePool.h"

namespace Elixir::Renderer
{
    namespace
    {
        /**
         * @brief Checks whether no user holds an image of the pool.
         * @param image Image stored in the pool, which holds one reference to it.
         */
        bool IsAvailable(const Ref<SPooledImage>& image)
        {
            return image.use_count() == 1;
        }

        /**
         * @brief Checks whether two descriptions without initial pixels create equal images.
         * @param left First description.
         * @param right Second description.
         */
        bool IsSameImage(const SImageCreateInfo& left, const SImageCreateInfo& right)
        {
            return left.Width == right.Width &&
                left.Height == right.Height &&
                left.Depth == right.Depth &&
                left.Type == right.Type &&
                left.Format == right.Format &&
                left.MipmapMode == right.MipmapMode &&
                left.MipLevels == right.MipLevels &&
                left.ArrayLayers == right.ArrayLayers &&
                left.Usage == right.Usage &&
                left.InitialLayout == right.InitialLayout &&
                left.AllocationInfo.RequiredFlags == right.AllocationInfo.RequiredFlags &&
                left.AllocationInfo.PreferredFlags == right.AllocationInfo.PreferredFlags;
        }
    }

    ImagePool::ImagePool(const GraphicsContext& context)
      : m_Context(context) {}

    void ImagePool::BeginFrame()
    {
        ++m_Frame;

        std::erase_if(m_Images, [this](const Ref<SPooledImage>& image)
        {
            return IsAvailable(image) && m_Frame - image->LastUsedFrame > UNUSED_FRAMES;
        });
    }

    Ref<SPooledImage> ImagePool::Acquire(const SImageCreateInfo& info)
    {
        if (info.InitialData || !info.InitialMipData.empty())
        {
            EE_CORE_ERROR("An image pool cannot create images with initial pixels.")
            return nullptr;
        }

        for (const auto& pooled : m_Images)
        {
            if (!IsAvailable(pooled) || !IsSameImage(pooled->Info, info))
                continue;

            pooled->LastUsedFrame = m_Frame;
            return pooled;
        }

        auto image = CreateImage(info);

        if (!image || !image->IsValid())
            return nullptr;

        const auto pooled = CreateRef<SPooledImage>();
        pooled->Image = std::move(image);
        pooled->Info = info;
        pooled->LastUsedFrame = m_Frame;

        m_Images.push_back(pooled);
        return pooled;
    }

    Ref<Image> ImagePool::CreateImage(const SImageCreateInfo& info) const
    {
        return Image::Create(&m_Context, info);
    }
}
