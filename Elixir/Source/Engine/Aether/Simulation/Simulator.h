#pragma once

#include <Engine/Aether/Core/ParticleStateLayout.h>
#include <Engine/Aether/Core/ResourceAllocation.h>
#include <Engine/Aether/Simulation/RenderFrame.h>
#include <Engine/Aether/Simulation/ResourcePool.h>
#include <Engine/Aether/Rendering/FrameSubmission.h>
#include <Engine/Renderer/RenderGraph/RenderGraphDefinitions.h>

namespace Elixir
{
    class CommandBuffer;
    class GraphicsContext;
    class ShaderLoader;
    class Timestep;
}

namespace Elixir::Aether { class Manager; }
namespace Elixir::Renderer { class RenderGraphBuilder; }

namespace Elixir::Aether::Simulation
{
    using namespace Core;
    using namespace Rendering;
    using namespace Renderer;

    /**
     * @brief Reports the simulation work for the latest frame submission.
     *
     * Requested values include all instances in the frame submission. Submitted
     * values include only instances that the simulator accepted. An instance may
     * be rejected when its particle layout is unsupported or its resources cannot
     * be allocated.
     *
     * Simulator replaces these values each time AddPasses() runs.
     */
    struct SSimulationMetrics
    {
        uint64_t SubmissionSerial = 0u;
        float DeltaTimeSeconds = 0.0f;
        float ElapsedTimeSeconds = 0.0f;

        size_t RequestedSystemInstanceCount = 0;
        size_t SubmittedSystemInstanceCount = 0;

        size_t RequestedEmitterCount = 0u;
        size_t SubmittedEmitterCount = 0u;

        uint32_t RequestedParticleCapacity = 0u;
        uint32_t SubmittedParticleCapacity = 0u;

        uint32_t ScheduledEmitterCount = 0;
        uint32_t SpawnDispatchCount = 0;
        size_t   SimulationBatchCount = 0;

        uint32_t TriggerEventCapacityPerEmitter = 0;
    };

    /**
     * @brief Simulates Aether particle systems on the GPU.
     *
     * Simulator owns particle allocations, simulation buffers, compute pipelines,
     * and deferred resource retirement. It consumes immutable frame submissions and
     * produces immutable render frames.
     *
     * Simulator adds its work to the render graph of the frame. It does not render
     * particle geometry.
     *
     * @thread_safety Use this class only from the render-frame thread.
     */
    class ELIXIR_API Simulator final
    {
    public:
        /** Number of threads used by emitter scheduler dispatches. */
        static constexpr uint32_t COMPUTE_GROUP_SIZE = 256;

        /** Number of threads used by spawn dispatches. */
        static constexpr uint32_t SPAWN_GROUP_SIZE = 256;

        /** Number of threads used by update dispatches. */
        static constexpr uint32_t UPDATE_GROUP_SIZE = 256;

        /**
         * @brief Creates the GPU resources required for particle simulation.
         *
         * @param context Graphics context that owns the GPU resources.
         * @param shaderLoader Loader used to create the simulation shaders.
         * @param limits Maximum capacity of each shared simulation resource.
         *
         * @pre context is not null and outlives the simulator.
         * @pre shaderLoader is not null.
         */
        Simulator(
            const GraphicsContext* context,
            const ShaderLoader* shaderLoader,
            const SResourcePoolLimits& limits = {}
        );

        /**
         * @brief Prepares the simulator for a new frame.
         *
         * This method releases allocations whose GPU work has completed. It also
         * updates the current and total simulation time.
         *
         * @param timestep Time elapsed since the previous frame.
         *
         * @note Call this method once per frame, after the graphics context prepares
         * the current frame slot and before calling AddPasses().
         */
        void BeginFrame(const Timestep& timestep);

        /**
         * @brief Adds the passes that simulate a frame submission.
         *
         * The method resolves instance allocations and uploads changed system data. Every
         * pass added to the graph afterwards can read the particles without declaring them.
         * The graph always runs the simulation, because later frames continue from it.
         *
         * @param graphBuilder Graph that receives the passes.
         * @param submission Immutable system instances requested for the frame.
         * @return Immutable render data, or no frame when the simulation is unavailable.
         *
         * @pre BeginFrame() was called for the current frame.
         * @pre The graph has no passes of this simulator yet.
         * @pre The simulator stays alive until the graph executes.
         */
        Ref<const RenderFrame> AddPasses(
            Elixir::Renderer::RenderGraphBuilder& graphBuilder,
            const Rendering::FrameSubmission& submission
        );

        /**
         * @brief Stops tracking a system instance and schedules its allocation for release.
         *
         * The allocation remains valid until the GPU finishes the frame that last
         * used it. An unknown key has no effect.
         *
         * @param key Internal key of the system instance to retire.
         */
        void Retire(const SSystemInstanceKey& key);

        /**
         * @brief Returns metrics from the latest simulation.
         * @return Metrics produced by the latest call to AddPasses().
         * @note A later call to AddPasses() replaces the reported values.
         */
        const SSimulationMetrics& GetLastMetrics() const
        {
            return m_LastMetrics;
        }

    private:
        friend class Elixir::Aether::Manager;

        // Owns GPU resources and compute pipelines for one particle-state layout.
        struct SParticleStateLayoutRuntime
        {
            EParticleStateLayout Key = EParticleStateLayout::CoreV1;
            Ref<StorageBuffer> ParticleStateBuffer;

            Ref<Shader> SpawnShader;
            Ref<ComputePipeline> SpawnPipeline;
            Ref<Shader> UpdateShader;
            Ref<ComputePipeline> UpdatePipeline;
            Ref<Shader> ConstraintShader;
            Ref<ComputePipeline> ConstraintPipeline;

            bool IsReady() const
            {
                return ParticleStateBuffer &&
                    SpawnShader && SpawnPipeline &&
                    UpdateShader && UpdatePipeline && ConstraintShader && ConstraintPipeline;
            }
        };

        // Tracks the GPU allocation and uploaded revisions for one live system instance.
        struct SInstanceRecord
        {
            SSystemInstanceKey SystemInstanceKey;
            uint32_t SystemInstanceRevision = 0;
            UUID CompiledSystemId;
            uint32_t CompilationRevision = 0;
            uint32_t ParameterRevision = 0;
            SSystemInstanceAllocation Allocation;
        };

        // Pairs one immutable render proxy with its simulator-owned GPU allocation.
        struct SSubmittedSystemInstance
        {
            Ref<const Rendering::SystemInstanceRenderProxy> Proxy;
            SSystemInstanceAllocation Allocation;
            EParticleStateLayout ParticleStateLayout = EParticleStateLayout::CoreV1;
        };

        // Groups submitted instances that use the same particle-state layout.
        struct SSimulationBatch
        {
            EParticleStateLayout ParticleStateLayout = EParticleStateLayout::CoreV1;
            std::vector<SSubmittedSystemInstance> Instances;

            /** @brief Checks whether any emitter needs the constraint solver. */
            bool HasConstraints() const;
        };

        /** Graph handles of the buffers that all batches share. */
        struct SGraphBuffers;

        /**
         * @brief Initializes the scheduler and particle simulation shaders and pipelines.
         * @param shaderLoader Loader used to create the simulation shaders.
         * @return Whether all required shaders loaded successfully.
         */
        bool Init(const ShaderLoader* shaderLoader);

        /**
         * @brief Creates the GPU runtime for the built-in CoreV1 particle-state layout.
         * @param shaderLoader Loader used to create the particle and strand shaders.
         * @return Whether all required shaders loaded successfully.
         */
        bool CreateCoreV1ParticleStateLayoutRuntime(const ShaderLoader* shaderLoader);

        // Creates shared GPU buffers sized from the configured resource-pool limits.
        void CreateBuffers();

        // Binds shared Aether buffers to scheduler and simulation shaders.
        void BindShaderParameters();

        // Binds buffers and constants specific to one particle-state layout.
        void BindParticleStateLayoutShaderParameters(const SParticleStateLayoutRuntime& runtime) const;

        // Finds or creates the simulation record required by an immutable instance proxy.
        SInstanceRecord* ResolveInstanceRecord(const Rendering::SystemInstanceRenderProxy& proxy);

        /**
         * @brief Uploads the instance table entry, and the parameter values if they changed.
         * @param proxy Immutable state of the instance.
         * @param record Simulation record of the instance, updated to the uploaded revision.
         */
        void UploadInstanceData(
            const Rendering::SystemInstanceRenderProxy& proxy,
            SInstanceRecord& record
        );

        // Uploads compiled emitter, operation, trigger, and system data for an allocation.
        void UploadCompiledSystem(
            const Rendering::SystemInstanceRenderProxy& proxy,
            const SSystemInstanceAllocation& allocation
        ) const;

        // Uploads resolved instance parameter values for an allocation.
        void UploadInstanceParameters(
            const Rendering::SystemInstanceRenderProxy& proxy,
            const SSystemInstanceAllocation& allocation
        ) const;

        // Finds the mutable GPU runtime for a registered particle-state layout.
        SParticleStateLayoutRuntime* FindParticleStateLayoutRuntime(EParticleStateLayout layout);

        // Finds the read-only GPU runtime for a registered particle-state layout.
        const SParticleStateLayoutRuntime* FindParticleStateLayoutRuntime(EParticleStateLayout layout) const;

        // Returns whether the simulator has a ready GPU runtime for the layout.
        bool IsParticleStateLayoutSupported(EParticleStateLayout layout) const;

        // Resolves allocations and removes instances that cannot be simulated.
        std::vector<SSubmittedSystemInstance> ResolveSubmittedInstances(
            const Rendering::FrameSubmission& submission
        );

        // Groups submitted instances into simulation batches by particle-state layout.
        static std::vector<SSimulationBatch> BuildSimulationBatches(
            const std::vector<SSubmittedSystemInstance>& instances
        );

        // Collects the particle-state buffers required for rendering.
        std::vector<SParticleStateRenderResource> BuildRenderResources() const;

        // Creates one render item for each renderable emitter.
        static std::vector<SRenderItem> BuildRenderItems(
            const std::vector<SSubmittedSystemInstance>& instances
        );

        /**
         * @brief Records the dispatches that turn emitter state into spawn requests.
         * @param cmd Command buffer that records the dispatches.
         * @param batch Instances sharing the same particle layout.
         */
        void DispatchSchedule(
            const Ref<CommandBuffer>& cmd,
            const SSimulationBatch& batch
        ) const;

        /**
         * @brief Records one spawn dispatch for each emitter that can own particles.
         * @param cmd Command buffer that records the dispatches.
         * @param batch Instances sharing the same particle layout.
         */
        void DispatchSpawn(const Ref<CommandBuffer>& cmd, const SSimulationBatch& batch) const;

        /**
         * @brief Records one particle update dispatch for each instance.
         * @param cmd Command buffer that records the dispatches.
         * @param batch Instances sharing the same particle layout.
         */
        void DispatchUpdate(
            const Ref<CommandBuffer>& cmd,
            const SSimulationBatch& batch
        ) const;

        /**
         * @brief Records the solver iterations of each emitter that has constraints.
         * @param cmd Command buffer that records the dispatches.
         * @param batch Instances sharing the same particle layout.
         * @param deltaSeconds Duration of this simulation step, in seconds.
         */
        void DispatchConstraints(
            const Ref<CommandBuffer>& cmd,
            const SSimulationBatch& batch,
            float deltaSeconds
        ) const;

        // Defers an allocation release until its frame slot is safe to recycle.
        void QueueRetirement(SSystemInstanceAllocation allocation);

        // Returns allocations whose associated GPU work has completed to ResourcePool.
        void ProcessCompletedRetirements();

        /**
         * @brief Orders scheduler writes between the dispatches of the schedule pass.
         * @param cmd Command buffer that records the dispatches.
         */
        void BarrierSchedulingBuffers(const Ref<CommandBuffer>& cmd) const;

        // Clears persistent particle state before a released allocation is reused.
        void ClearParticleAllocation(const SSystemInstanceAllocation& allocation);

        /**
         * @brief Adds ordered simulation steps with separate GPU time values for each step.
         * @param graphBuilder Graph that receives the passes.
         * @param submission Immutable system instances requested for the frame.
         * @param steps Finite, nonnegative step durations in seconds, in execution order.
         * @param initialTime Finite, nonnegative time before the first step, in seconds.
         * @return Immutable render data, or no frame when the simulation is unavailable.
         */
        Ref<const RenderFrame> AddStepPasses(
            Elixir::Renderer::RenderGraphBuilder& graphBuilder,
            const FrameSubmission& submission,
            std::span<const float> steps,
            float initialTime
        );

        /**
         * @brief Adds the parameter upload and the simulation passes of every step.
         * @param graphBuilder Graph that receives the passes.
         * @param batches Instances to simulate, grouped by particle-state layout.
         * @param upload Shader parameters of every step, in execution order.
         * @param steps Step durations in seconds, in execution order.
         * @return Whether the graph accepted every pass.
         */
        bool AddSimulationPasses(
            Elixir::Renderer::RenderGraphBuilder& graphBuilder,
            std::vector<SSimulationBatch> batches,
            const Ref<StagingBuffer>& upload,
            std::span<const float> steps
        );

        /**
         * @brief Adds one pass for each stage that simulates a batch in one step.
         * @param graphBuilder Graph that receives the passes.
         * @param buffers Buffers that all batches share.
         * @param particles Particle states of the batch.
         * @param batch Instances sharing the same particle layout.
         * @param deltaSeconds Duration of this simulation step, in seconds.
         */
        void AddBatchPasses(
            Elixir::Renderer::RenderGraphBuilder& graphBuilder,
            const SGraphBuffers& buffers,
            Elixir::Renderer::SRGBufferHandle particles,
            const Ref<const SSimulationBatch>& batch,
            float deltaSeconds
        );

        SResourcePoolLimits m_Limits;
        ParticleStateLayoutRegistry m_ParticleStateLayouts;
        std::vector<SParticleStateLayoutRuntime> m_ParticleStateLayoutRuntimes;
        std::unordered_set<SSystemInstanceKey> m_AllocationFailures;
        std::unordered_set<SSystemInstanceKey> m_UnsupportedParticleStateLayoutInstances;
        ResourcePool m_ResourcePool;
        std::unordered_map<SSystemInstanceKey, SInstanceRecord> m_InstanceRecords;
        std::array<
            std::vector<SSystemInstanceAllocation>,
            GraphicsContext::FRAMES
        > m_DeferredRetirements;

        // Retains parameter uploads until their frame slot is safe to reuse.
        std::array<
            std::vector<Ref<StagingBuffer>>,
            GraphicsContext::FRAMES
        > m_ParameterUploads;

        Ref<StorageBuffer> m_EmitterStateBuffer;
        Ref<StorageBuffer> m_SpawnRequestBuffer;
        Ref<DynamicStorageBuffer> m_TriggerTargetBuffer;
        std::array<Ref<StorageBuffer>, 2> m_TriggerEventBuffers;
        Ref<StorageBuffer> m_TriggerQueueStateBuffer;
        Ref<StorageBuffer> m_SystemSchedulerStateBuffer;

        Ref<DynamicStorageBuffer> m_SystemInstanceBuffer;
        Ref<DynamicStorageBuffer> m_EmitterBuffer;
        Ref<DynamicStorageBuffer> m_OperationBuffer;
        Ref<DynamicStorageBuffer> m_OperandBuffer;
        Ref<DynamicStorageBuffer> m_ConstantBuffer;
        Ref<DynamicStorageBuffer> m_ParameterBuffer;
        Ref<UniformBuffer> m_ParamsBuffer;

        Ref<Shader> m_SchedulerBeginShader;
        Ref<ComputePipeline> m_SchedulerBeginPipeline;
        Ref<Shader> m_SchedulerInitEmittersShader;
        Ref<ComputePipeline> m_SchedulerInitEmittersPipeline;
        Ref<Shader> m_SchedulerScheduleEmittersShader;
        Ref<ComputePipeline> m_SchedulerScheduleEmittersPipeline;
        Ref<Shader> m_SchedulerFinalizeShader;
        Ref<ComputePipeline> m_SchedulerFinalizePipeline;

        uint64_t m_SubmissionSerial = 0;
        SSimulationMetrics m_LastMetrics{};

        const GraphicsContext* m_GraphicsContext = nullptr;
        float m_LastDeltaTimeSeconds = 0.0f;
        float m_ElapsedTimeSeconds = 0.0f;
    };
}
