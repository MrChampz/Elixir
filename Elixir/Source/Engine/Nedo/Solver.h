#pragma once

#include <Engine/Nedo/ClothMesh.h>
#include <Engine/Graphics/GraphicsContext.h>
#include <Engine/Graphics/Shader/ShaderLoader.h>
#include <Engine/Graphics/Buffer.h>
#include <filesystem>
#include <unordered_map>

namespace Elixir::Nedo
{
    /** Controls one cloth step in meters, seconds, and kilograms. */
    struct SSettings
    {
        /** Substeps per frame, from 1 to 16. */
        uint32_t Substeps = 4;
        /** Learned V-cycles per substep, from 1 to 64. */
        uint32_t Iterations = 4;
        /** Colored strain-limiting sweeps at the end of each substep, from 1 to 128. */
        uint32_t StretchIterations = 32;
        /** Target edge-length limit relative to rest, between 1 and 2. */
        float MaximumStretch = 1.1f;
        /** Downward acceleration in meters per second squared. */
        float Gravity = 9.81f;
        /** Nonnegative velocity decay rate in inverse seconds. */
        float Damping = 2;
        /** Positive membrane shear coefficient in newtons per meter. */
        float Shear = 20;
        /** Positive membrane area coefficient in newtons per meter. */
        float Bulk = 20;
        /** Nonnegative dihedral bending coefficient in joules. */
        float Bending = 0.0001f;
        /** Ground-plane height in meters. */
        float Floor = 0;
        /** Bounds displacement from the previous substep position, in meters. */
        float MaximumDisplacement = 0.05f;
        /** Sphere center in meters and radius; a zero radius disables the collider. */
        glm::vec4 Sphere{0, 1, 0, 0.65f};
        /** Wind velocity in meters per second, followed by its drag coefficient. */
        glm::vec4 Wind{0.5f, 0, 0.2f, 0.02f};
    };

    /** Runs Tiny-NeDO v3 neural inference and implicit cloth steps on the graphics device. */
    class ELIXIR_API Solver final
    {
      public:
        /**
         * @brief Creates a solver using immutable prepared topology and FP32 model weights.
         * @param context Graphics context that must outlive this solver.
         * @param loader Shader loader for the same context.
         * @param mesh Prepared cloth topology.
         * @param weights Path to tiny_nedo_v3_w32.f32.bin.
         * @param shaders Directory containing the compiled NeDO shaders.
         * @pre Call on the rendering thread of an initialized context.
         * @return A solver, or null after logging invalid inputs or resource failures.
         */
        static Scope<Solver> Create(
            const GraphicsContext& context,
            const ShaderLoader& loader,
            const ClothMesh& mesh,
            const std::filesystem::path& weights,
            const std::filesystem::path& shaders = "./Shaders/Nedo"
        );
        /** @brief Releases resources after outstanding draws using the solver finish. */
        ~Solver();

        /**
         * @brief Advances cloth synchronously on the rendering thread.
         * @param seconds Frame duration between 0.00001 and 0.1 seconds.
         * @param settings Physical coefficients and bounded iteration counts.
         * @return True when commands were recorded and completed.
         */
        bool Step(float seconds, const SSettings& settings = {});
        /**
         * @brief Records a cloth step without submitting or waiting for the device.
         * @param command Recording command buffer on the context's graphics queue.
         * @param seconds Frame duration between 0.00001 and 0.1 seconds.
         * @param settings Physical coefficients and bounded iteration counts.
         * @pre Call on the rendering thread, before draws that consume the positions.
         * @pre Keep the solver alive until the submitted commands have completed.
         * @return True when valid inputs were recorded; GPU completion is asynchronous.
         */
        bool RecordStep(
            const Ref<CommandBuffer>& command,
            float seconds,
            const SSettings& settings = {}
        );
        /** @brief Restores rest positions, zero velocities, and initial neural history. */
        bool Reset();

        /**
         * @brief Evaluates one learned V-cycle without changing cloth positions.
         * @param gradients Per-vertex gradient, with pin flags in w.
         * @param previousGradients Previous iteration's gradient and flags.
         * @param previousUpdates Previous accepted displacement and unused w.
         * @param logScale Natural logarithm of the current per-axis step size.
         * @param updates Destination for one displacement per vertex.
         * @param nextLogScale Destination for the updated per-axis log step size.
         * @return True for finite inputs, valid sizes, and completed inference.
         */
        bool Infer(
            std::span<const glm::vec4> gradients,
            std::span<const glm::vec4> previousGradients,
            std::span<const glm::vec4> previousUpdates,
            const glm::vec3& logScale,
            std::span<glm::vec4> updates,
            glm::vec3& nextLogScale
        );
        /**
         * @brief Copies current positions and masses from the GPU for diagnostics.
         * @param positions Destination with one entry per vertex.
         */
        bool ReadPositions(std::span<glm::vec4> positions);
        /** @brief Returns the GPU position buffer for rendering without readback. */
        const Ref<DynamicStorageBuffer>& GetPositions() const
        {
            return m_Buffers.find("positions")->second;
        }
        /** @brief Returns immutable rest positions and masses for rendering. */
        const Ref<DynamicStorageBuffer>& GetRestPositions() const
        {
            return m_Buffers.find("rest")->second;
        }
        /** @brief Returns the number of simulated vertices. */
        uint32_t GetVertexCount() const { return m_Counts.x; }

      private:
        /**
         * @brief Retains the graphics context for initialized solver resources.
         * @param context Context that owns every solver resource.
         */
        explicit Solver(const GraphicsContext& context) : m_Context(context) {}
        /**
         * @brief Transitions solver buffers once at the start of a compute sequence.
         * @param command Recording command buffer.
         */
        void PrepareBuffers(const Ref<CommandBuffer>& command);
        /**
         * @brief Records one stage with explicit storage-buffer dependencies.
         * @param command Recording command buffer.
         * @param name Stage name loaded during creation.
         * @param count Number of elements to process.
         * @param parameters Push-constant data matching the selected stage.
         * @param bytes Push-constant byte count.
         * @param groupSize Number of invocations in each workgroup.
         */
        void Dispatch(
            const Ref<CommandBuffer>& command,
            const std::string& name,
            uint32_t count,
            void* parameters,
            size_t bytes,
            uint32_t groupSize = 64
        );
        /**
         * @brief Records the complete three-level learned V-cycle.
         * @param command Recording command buffer.
         */
        void RecordInference(const Ref<CommandBuffer>& command);
        /**
         * @brief Reads one completed GPU buffer through staging memory.
         * @param name Solver buffer name.
         * @param output Destination bytes.
         * @param bytes Byte count within the source buffer.
         */
        bool Read(const std::string& name, void* output, size_t bytes);
        const GraphicsContext& m_Context;
        /** Vertex, face, and hinge counts packed for physics push constants. */
        glm::uvec4 m_Counts{};
        /** Vertex, reduction-block, cluster, and super-cluster counts. */
        glm::uvec4 m_NeuralCounts{};
        /** Offset and count of independent edges in each projection batch. */
        std::vector<glm::uvec2> m_StretchBatches;
        std::unordered_map<std::string, Ref<DynamicStorageBuffer>> m_Buffers;
        std::unordered_map<std::string, Ref<ComputePipeline>> m_Stages;
    };
}
