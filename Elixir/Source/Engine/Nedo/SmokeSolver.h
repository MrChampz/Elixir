#pragma once

#include <Engine/Graphics/GraphicsContext.h>
#include <Engine/Graphics/Shader/ShaderLoader.h>
#include <Engine/Graphics/Pipeline/Pipeline.h>
#include <Engine/Graphics/Buffer.h>
#include <span>

namespace Elixir::Nedo
{
    /** Runs the tinyNeDO Eulerian smoke examples with the published pressure checkpoint. */
    class ELIXIR_API SmokeSolver final
    {
      public:
        /**
         * @brief Allocates the upstream 128-square or 32-cubed smoke simulation.
         * @param context Initialized graphics context on its rendering thread.
         * @param loader Shader loader belonging to the context.
         * @param volume Selects the 3D example instead of the 2D example.
         * @param weights Joint smoke FP32 checkpoint.
         * @param shaders Directory containing the neural and Examples shaders.
         * @return A solver, or null after logging a resource failure.
         */
        static Scope<SmokeSolver> Create(
            const GraphicsContext& context,
            const ShaderLoader& loader,
            bool volume,
            const std::filesystem::path& weights,
            const std::filesystem::path& shaders = "./Shaders/Nedo"
        );
        /** @brief Releases resources after outstanding device work completes. */
        ~SmokeSolver();
        /**
         * @brief Records advection, forces, learned pressure projection, and state commit.
         * @param command Recording graphics-queue command buffer.
         * @param wind Horizontal wind intensity.
         * @param iterations Learned pressure iterations, between four and twenty.
         * @pre Record at most once per frame slot before rendering.
         */
        bool RecordStep(
            const Ref<CommandBuffer>& command,
            float wind,
            uint32_t iterations = 8
        );
        /**
         * @brief Clears all density, temperature, and velocity fields.
         * @param command Recording command buffer.
         */
        void RecordReset(const Ref<CommandBuffer>& command);
        /**
         * @brief Advances one frame synchronously for offline diagnostics.
         * @param wind Horizontal wind intensity.
         * @param iterations Learned pressure iteration count.
         */
        bool Step(float wind = 0, uint32_t iterations = 8);
        /**
         * @brief Configures the smoke injection brush.
         * @param position Normalized brush center in [0, 1] cubed.
         * @param impulse Velocity impulse in grid cells per simulation step.
         * @param active Whether to inject smoke and heat.
         */
        void SetBrush(const glm::vec3& position, const glm::vec3& impulse, bool active);
        /**
         * @brief Moves the normalized obstacle sphere or circle.
         * @param center Normalized center in [0, 1] cubed.
         */
        void SetObstacle(const glm::vec3& center);
        /**
         * @brief Reads density and temperature for diagnostics.
         * @param fields Destination with one float4 per cell.
         */
        bool ReadFields(std::span<glm::vec4> fields) const;
        /** @brief Returns the density and temperature GPU stream. */
        Ref<Buffer> GetFields() const;
        /** @brief Returns the projected velocity GPU stream. */
        Ref<Buffer> GetVelocity() const;
        /** @brief Returns the grid width, height, and depth. */
        glm::uvec3 GetDimensions() const;
        /** @brief Returns the normalized obstacle center and radius. */
        glm::vec4 GetObstacle() const;

      private:
        struct State;
        /**
         * @brief Takes ownership of initialized resources.
         * @param state Prepared simulation state.
         */
        explicit SmokeSolver(Scope<State> state);
        Scope<State> m_State;
    };
}
