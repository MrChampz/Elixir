#pragma once

#include <Engine/Aether/Core/Operation.h>

namespace Elixir::Aether::Core::Operations
{
    /**
     * Samples one cubic path segment by distance into a selected vector destination.
     *
     * Supply finite control points, an increasing phase interval, and 32 nondecreasing
     * cumulative distances normalized to one. The destination is unchanged for nonfinite
     * phases, phases outside the interval, or unknown sample kinds. Tangent samples written
     * to Position preserve its existing liveness component.
     */
    class SamplePath final : public Operation
    {
    public:
        /** Selects the vector returned by a path sample. */
        enum class ESample : uint32_t
        {
            Position = 0,
            UnitTangent = 1
        };

        /** Identifies each operand in the compiled sampling instruction. */
        struct Inputs
        {
            static constexpr uint32_t Start = 0;
            static constexpr uint32_t ControlA = 1;
            static constexpr uint32_t ControlB = 2;
            static constexpr uint32_t End = 3;

            /** Inclusive start and exclusive end of this segment's phase range, in x and y. */
            static constexpr uint32_t Interval = 4;
            static constexpr uint32_t Phase = 5;
            static constexpr uint32_t Sample = 6;

            /** First of eight Float4 blocks with distances at t = (index + 1) / 32. */
            static constexpr uint32_t Distances = 7;
        };

        /** @brief Returns control points, phase, sample kind, and normalized distances. */
        const SOperationDefinition& GetDefinition() const override
        {
            static constexpr std::array inputs{
                EOperandInput::Float3,
                EOperandInput::Float3,
                EOperandInput::Float3,
                EOperandInput::Float3,
                EOperandInput::Float4,
                EOperandInput::Float,
                EOperandInput::UInt,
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
                .Type = EOperationType::SamplePath,
                .Inputs = inputs,
                .SupportsSpawn = true,
                .SupportsUpdate = true
            };

            return definition;
        }

        /**
         * @brief Allows vector attributes and temporary registers.
         * @param target Destination attribute requested by the module.
         */
        bool IsValidTarget(EParticleAttribute target) const override
        {
            return target == EParticleAttribute::Position ||
                target == EParticleAttribute::Velocity ||
                target == EParticleAttribute::Tangent ||
                (target >= EParticleAttribute::Temp0 && target <= EParticleAttribute::Temp3);
        }
    };
}
