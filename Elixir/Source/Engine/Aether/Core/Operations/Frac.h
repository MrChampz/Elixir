#pragma once

#include <Engine/Aether/Core/Operation.h>
#include <array>

namespace Elixir::Aether::Core::Operations
{
    /** Returns fractional components in [0, 1), preserving nonfinite inputs. */
    class Frac final : public Operation
    {
    public:
        /** @brief Returns the value input and supported execution phases. */
        const SOperationDefinition& GetDefinition() const override
        {
            static constexpr std::array inputs{ EOperandInput::Target };
            static constexpr SOperationDefinition definition{
                EOperationType::Frac, inputs, true, true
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
