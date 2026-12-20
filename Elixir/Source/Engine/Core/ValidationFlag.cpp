#include "epch.h"
#include "ValidationFlag.h"

#include <mutex>

namespace Elixir
{
    namespace
    {
#ifdef EE_DEBUG
        constexpr bool EnabledByDefault = true;
#else
        constexpr bool EnabledByDefault = false;
#endif

        struct SFlagRegistry
        {
            std::mutex Mutex;
            std::vector<ValidationFlag*> Flags;
        };

        /**
         * @brief Returns the registry, creating it on first use.
         *
         * Flags are static objects, so the first one can register before this file's own
         * static objects exist.
         */
        SFlagRegistry& GetRegistry()
        {
            static SFlagRegistry registry;
            return registry;
        }
    }

    ValidationFlag::ValidationFlag(std::string name)
      : m_Name(std::move(name)),
        m_Enabled(EnabledByDefault)
    {
        auto& registry = GetRegistry();
        std::scoped_lock lock(registry.Mutex);
        registry.Flags.push_back(this);
    }

    ValidationFlag::~ValidationFlag()
    {
        auto& registry = GetRegistry();
        std::scoped_lock lock(registry.Mutex);
        std::erase(registry.Flags, this);
    }

    ValidationFlag* ValidationFlag::Find(const std::string_view name)
    {
        auto& registry = GetRegistry();
        std::scoped_lock lock(registry.Mutex);

        const auto found = std::ranges::find(registry.Flags, name, &ValidationFlag::m_Name);
        return found != registry.Flags.end() ? *found : nullptr;
    }
}
