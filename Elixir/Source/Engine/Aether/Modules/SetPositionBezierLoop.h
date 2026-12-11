#pragma once

#include <Engine/Aether/Modules/Module.h>
#include <Engine/Aether/Effect/ModuleParseContext.h>
#include <array>
#include <optional>

namespace Elixir::Aether::Modules
{
    /** @brief Defines a cubic Bezier segment in world units. */
    struct SBezierCurve
    {
        glm::vec3 Start{};
        glm::vec3 ControlA{};
        glm::vec3 ControlB{};
        glm::vec3 End{};
    };

    /** @brief Stores a sampled position and unit direction along a Bezier loop. */
    struct SBezierPathSample
    {
        glm::vec3 Position{};
        glm::vec3 Tangent{1, 0, 0};
    };

    /**
     * @brief Emits particles along a closed 3D Bezier path at approximately uniform speed.
     *
     * Segments must connect in order and the last must end at the first start. Each segment
     * must have positive length. A 32-interval distance table is built once per segment.
     * Control points are immutable; changing the path requires a new module and compilation.
     */
    class ELIXIR_API SetPositionBezierLoop final : public SpawnModule
    {
    public:
        /**
         * @brief Builds the distance tables for a closed path.
         * @param curves Connected cubic segments in traversal order.
         * @param duration Positive duration of one traversal, in seconds.
         * @param startOffset Time added before sampling, in seconds; may be negative.
         */
        SetPositionBezierLoop(
            std::vector<SBezierCurve> curves,
            float duration,
            float startOffset = 0.0f
        );

        /** @brief Reports whether the path and timing values are valid. */
        bool IsValid() const { return m_Error.empty(); }

        /** @brief Returns the validation error, or an empty view for a valid path. */
        std::string_view GetError() const { return m_Error; }

        /**
         * @brief Samples the loop on the CPU using the same distance tables as the GPU.
         * @param timeSeconds Emission time in seconds, after any spawn-batch compensation.
         * @return Position and unit tangent, or no value for invalid paths or times.
         */
        std::optional<SBezierPathSample> Sample(float timeSeconds) const;

        /**
         * @brief Emits one spawn operation per segment with its precomputed distance table.
         * @param context Compilation context that receives the path's operations.
         */
        void Compile(ModuleCompileContext& context) const override;

        /**
         * @brief Reads a closed path from an effect module object.
         * @param context Parser that receives validation errors.
         * @param object Object containing curves, duration, and optional startOffset.
         * @return The module, or nullptr when a field or the path is invalid.
         */
        static Scope<Module> Create(
            Effect::ModuleParseContext& context,
            simdjson::ondemand::object& object
        );

    private:
        struct SSegment
        {
            SBezierCurve Curve;

            /** Normalized cumulative distance at t = (index + 1) / 32. */
            std::array<float, 32> Distances{};

            /** Inclusive start and exclusive end of this segment in the loop phase [0, 1). */
            float Start = 0;
            float End = 1;
        };

        std::vector<SSegment> m_Segments;
        float m_Duration;
        float m_StartOffset;
        std::string m_Error;
    };
}
