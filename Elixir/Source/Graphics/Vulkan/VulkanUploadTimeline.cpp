#include "epch.h"
#include "VulkanUploadTimeline.h"

#include <Graphics/Vulkan/Utils.h>

namespace Elixir::Vulkan
{
    namespace
    {
        /** Time between attempts of a call that ran out of memory. */
        constexpr auto OUT_OF_MEMORY_RETRY_INTERVAL = std::chrono::milliseconds(10);

        /**
         * @brief Check whether a call failed only because memory ran out.
         * @param result Result of the call.
         */
        bool IsOutOfMemory(const VkResult result)
        {
            return result == VK_ERROR_OUT_OF_HOST_MEMORY ||
                result == VK_ERROR_OUT_OF_DEVICE_MEMORY;
        }

        /**
         * @brief Repeat a timeline call until it no longer runs out of memory.
         *
         * Giving up would leave the timeline behind and block its waiters forever.
         *
         * @tparam TCall Callable that returns a VkResult.
         * @param call Vulkan call to repeat.
         * @return The first result that is not an out-of-memory error.
         */
        template <typename TCall>
        VkResult RetryWhileOutOfMemory(const TCall& call)
        {
            auto result = call();

            if (IsOutOfMemory(result))
                EE_CORE_ERROR("Upload timeline is out of memory. Retrying.")

            while (IsOutOfMemory(result))
            {
                std::this_thread::sleep_for(OUT_OF_MEMORY_RETRY_INTERVAL);
                result = call();
            }

            return result;
        }
    }

    VulkanUploadTimeline::VulkanUploadTimeline(const VkDevice device)
      : m_Device(device)
    {
        VkSemaphoreTypeCreateInfo typeInfo = {};
        typeInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
        typeInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        typeInfo.initialValue = COMPLETED_VALUE;

        VkSemaphoreCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        info.pNext = &typeInfo;

        VK_CHECK_RESULT(
            vkCreateSemaphore(
                m_Device,
                &info,
                nullptr,
                &m_Semaphore
            )
        );
    }

    VulkanUploadTimeline::~VulkanUploadTimeline()
    {
        if (m_Semaphore != VK_NULL_HANDLE)
            vkDestroySemaphore(m_Device, m_Semaphore, nullptr);
    }

    uint64_t VulkanUploadTimeline::GetReachedValue() const
    {
        uint64_t value = 0;
        const auto result = vkGetSemaphoreCounterValue(m_Device, m_Semaphore, &value);

        if (result != VK_SUCCESS)
        {
            EE_CORE_ERROR("Upload timeline read failed: {0}.", Utils::GetErrorString(result))
            return 0;
        }

        return value;
    }

    bool VulkanUploadTimeline::Wait(const uint64_t value) const
    {
        if (value <= COMPLETED_VALUE)
            return true;

        VkSemaphoreWaitInfo waitInfo = {};
        waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
        waitInfo.semaphoreCount = 1;
        waitInfo.pSemaphores = &m_Semaphore;
        waitInfo.pValues = &value;

        const auto result = RetryWhileOutOfMemory([this, &waitInfo]
        {
            return vkWaitSemaphores(m_Device, &waitInfo, UINT64_MAX);
        });

        if (result != VK_SUCCESS)
        {
            EE_CORE_ERROR("Upload wait failed: {0}.", Utils::GetErrorString(result))
            return false;
        }

        return true;
    }

    void VulkanUploadTimeline::Fail(const uint64_t value)
    {
        {
            std::scoped_lock lock(m_FailedMutex);
            m_FailedValues.push_back(value);
        }

        // Earlier batches still run, and reaching this value would mark them as complete.
        if (!Wait(value - 1))
        {
            // Without the earlier batches, the timeline cannot advance safely.
            EE_CORE_ERROR("Could not skip a failed upload on its timeline.")
            return;
        }

        // Signal from the host so waiters and later submissions do not wait forever.
        VkSemaphoreSignalInfo signalInfo = {};
        signalInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO;
        signalInfo.semaphore = m_Semaphore;
        signalInfo.value = value;

        const auto result = RetryWhileOutOfMemory([this, &signalInfo]
        {
            return vkSignalSemaphore(m_Device, &signalInfo);
        });

        if (result != VK_SUCCESS)
            EE_CORE_ERROR("Upload timeline signal failed: {0}.", Utils::GetErrorString(result))
    }

    bool VulkanUploadTimeline::IsFailed(const uint64_t value) const
    {
        std::scoped_lock lock(m_FailedMutex);
        const auto failed = std::ranges::find(m_FailedValues, value);
        return failed != m_FailedValues.end();
    }
}
