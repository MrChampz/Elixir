#pragma once

#include <Engine/Aether/Core/Operation.h>

namespace Elixir::Aether::Core::Operations
{
    /**
     * Returns fractional components in [0, 1), preserving nonfinite inputs.
     * Position.w keeps the destination's existing liveness value.
     */
    class Frac final : public Operation
    {
    public:
        /** @brief Returns the value input and supported execution phases. */
        const SOperationDefinition& GetDefinition() const override
        {
            static constexpr std::array inputs{ EOperandInput::Target };
            
            static constexpr SOperationDefinition definition{
                .Type = EOperationType::Frac,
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
