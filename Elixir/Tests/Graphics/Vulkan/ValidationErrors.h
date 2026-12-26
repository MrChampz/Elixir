#pragma once

#include <Graphics/Vulkan/VulkanGraphicsContext.h>

/** @brief Collects Vulkan validation errors until it is destroyed. */
class ValidationErrors final
{
public:
    /**
     * @brief Starts to collect errors.
     * @param context Graphics context whose Vulkan instance reports the errors.
     */
    explicit ValidationErrors(const Elixir::Vulkan::VulkanGraphicsContext& context)
      : m_Instance(context.GetInstance())
    {
        const auto create = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
            m_Instance,
            "vkCreateDebugUtilsMessengerEXT"
        );
        if (!create) return;

        VkDebugUtilsMessengerCreateInfoEXT info{
            VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT
        };
        info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        info.pUserData = this;
        info.pfnUserCallback = [](
            VkDebugUtilsMessageSeverityFlagBitsEXT,
            VkDebugUtilsMessageTypeFlagsEXT,
            const VkDebugUtilsMessengerCallbackDataEXT* data,
            void* userData
        ) -> VkBool32
        {
            auto* errors = static_cast<ValidationErrors*>(userData);
            std::scoped_lock lock(errors->m_Mutex);
            errors->m_Messages.emplace_back(data->pMessage);
            return VK_FALSE;
        };
        create(m_Instance, &info, nullptr, &m_Messenger);
    }

    ~ValidationErrors()
    {
        const auto destroy = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
            m_Instance,
            "vkDestroyDebugUtilsMessengerEXT"
        );
        if (destroy && m_Messenger)
            destroy(m_Instance, m_Messenger, nullptr);
    }

    ValidationErrors(const ValidationErrors&) = delete;
    ValidationErrors& operator=(const ValidationErrors&) = delete;

    /** @brief Checks whether the Vulkan instance can report errors. */
    bool IsAvailable() const { return m_Messenger != VK_NULL_HANDLE; }

    /** @brief Gets the errors collected so far. */
    std::vector<std::string> Get()
    {
        std::scoped_lock lock(m_Mutex);
        return m_Messages;
    }

private:
    VkInstance m_Instance;
    VkDebugUtilsMessengerEXT m_Messenger = VK_NULL_HANDLE;
    std::mutex m_Mutex;
    std::vector<std::string> m_Messages;
};
