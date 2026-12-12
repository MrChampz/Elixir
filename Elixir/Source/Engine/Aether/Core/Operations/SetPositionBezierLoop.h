#pragma once

#include <Engine/Aether/Core/Operation.h>

namespace Elixir::Aether::Core::Operations
{
    /** @brief Defines one Bezier segment with a packed cumulative-distance table. */
    class SetPositionBezierLoop final : public Operation
    {
    public:
        /** @brief Returns four control points, timing, and eight Float4 distance blocks. */
        const SOperationDefinition& GetDefinition() const override
        {
            static constexpr std::array inputs{
                EOperandInput::Float3,
                EOperandInput::Float3,
                EOperandInput::Float3,
                EOperandInput::Float3,
                EOperandInput::Float4,
                EOperandInput::Float4,
                EOperandInput::Float4,
                EOperandInput::Float4,
                EOperandInput::Float4,
                EOperandInput::Float4,
                EOperandInput::Float4,
                EOperandInput::Float4,
                EOperandInput::Float4
            };

            static constexpr SOperationDefinition definition{
                EOperationType::SetPositionBezierLoop,
                inputs,
                true,
                false
            };

            return definition;
        }

        /**
         * @brief Restricts the operation to position, its associated tangent, and velocity.
         * @param target Destination attribute requested by the module.
         */
        bool IsValidTarget(EParticleAttribute target) const override
        {
            return target == EParticleAttribute::Position;
        }
    };
}
