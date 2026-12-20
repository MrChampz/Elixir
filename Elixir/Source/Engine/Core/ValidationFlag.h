#pragma once

#include <Engine/Core/Core.h>

namespace Elixir
{
    /**
     * @brief Turns the validation of one engine system on or off at runtime.
     *
     * Validation detects incorrect API use. It starts enabled in Debug, starts disabled in
     * Release, and is never enabled in Dist. Checks that prevent crashes or memory
     * corruption must always run, so they must not depend on a flag.
     *
     * @thread_safety All functions can be called from any thread.
     */
    class ELIXIR_API ValidationFlag final
    {
    public:
        /**
         * @brief Registers a flag.
         * @param name Unique configuration name, such as "RenderGraph.Validation".
         */
        explicit ValidationFlag(std::string name);

        /** @brief Removes the flag from the registry. */
        ~ValidationFlag();

        /** @brief Enables validation. Has no effect in Dist. */
        void Enable() { m_Enabled.store(true, std::memory_order_relaxed); }

        /** @brief Disables validation. */
        void Disable() { m_Enabled.store(false, std::memory_order_relaxed); }

        /**
         * @brief Checks whether validation is enabled.
         * @return True when enabled. Always false in Dist.
         */
        bool IsEnabled() const
        {
#ifdef EE_DIST
            return false;
#else
            return m_Enabled.load(std::memory_order_relaxed);
#endif
        }

        /**
         * @brief Finds a flag by its configuration name.
         * @param name Configuration name used to register the flag.
         * @return The flag, or null when the name is unknown.
         */
        static ValidationFlag* Find(std::string_view name);

        ValidationFlag(const ValidationFlag&) = delete;
        ValidationFlag& operator=(const ValidationFlag&) = delete;

    private:
        std::string m_Name;
        std::atomic<bool> m_Enabled;
    };
}
