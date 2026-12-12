#pragma once

#include <Engine/Aether/Core/Operation.h>

namespace Elixir::Aether::Core::Operations
{
    /**
     * Divides components in place, broadcasting scalar divisors to every component.
     * A zero divisor produces zero in the corresponding component. Position.w is preserved.
     */
    class Div final : public Operation
    {
    public:
        /** @brief Returns the divisor input and supported execution phases. */
        const SOperationDefinition& GetDefinition() const override
        {
            static constexpr std::array inputs{ EOperandInput::Target };

            static constexpr SOperationDefinition definition{
                .Type = EOperationType::Div,
                .Inputs = inputs,
                .SupportsSpawn = true,
                .SupportsUpdate = true
            };

            return definition;
        }

        /**
         * @brief Allows numeric destinations except the integer group identifier.
         * @param target Destination attribute requested by the module.
         */
        bool IsValidTarget(EParticleAttribute target) const override
        {
            return target <= EParticleAttribute::Temp3 && target != EParticleAttribute::GroupId;
        }
    };
}
