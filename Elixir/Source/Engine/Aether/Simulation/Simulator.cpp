#include "epch.h"
#include "Simulator.h"

#include <Engine/Core/Timer.h>
#include <Engine/Aether/Core/Operation.h>
#include <Engine/Renderer/RenderGraph/RenderGraphBuilder.h>

namespace Elixir::Aether::Simulation
{
    using namespace Core;
    using namespace Modules;
    using Rendering::SystemInstanceRenderProxy;
    using Rendering::FrameSubmission;
    using Elixir::Renderer::RenderGraphBuilder;
    using Elixir::Renderer::RenderGraphPassContext;
    using Elixir::Renderer::SRGBufferHandle;

    namespace
    {
        struct alignas(16) SParamsData
        {
            glm::vec4 Time{};
            glm::vec4 Viewport{};
        };

        struct alignas(16) SGPUEmitter
        {
            uint32_t    LocalParticleOffset{};
            uint32_t    MaxParticles{};
            uint32_t    SpawnOperationOffset{};
            uint32_t    SpawnOperationCount{};
            uint32_t    UpdateOperationOffset{};
            uint32_t    UpdateOperationCount{};
            uint32_t    TriggerTargetOffset{};
            uint32_t    TriggerTargetCount{};
            uint32_t    RenderMode{};
            float       SpawnRatePerSecond{};
            float       GravityScale{};
            float       BurstDelaySeconds = 0;
            float       BurstIntervalSeconds{};
            uint32_t    BurstCount{};
            uint32_t    IsTriggerDriven{};
            uint32_t    KillOnLifetimeExpired = 1;
        };

        struct SGPUSystemInstance
        {
            uint32_t ParticleBaseOffset = 0;
            uint32_t EmitterBaseOffset = 0;
            uint32_t OperationBaseOffset = 0;
            uint32_t OperandBaseOffset = 0;
            uint32_t ConstantBaseOffset = 0;
            uint32_t ParameterBaseOffset = 0;

            uint32_t EmitterStateBaseOffset = 0;
            uint32_t SpawnRequestBaseOffset = 0;
            uint32_t TriggerEventBaseOffset = 0;
            uint32_t TriggerQueueStateBaseOffset = 0;

            uint32_t ParticleCount = 0;
            uint32_t EmitterCount = 0;
            uint32_t TriggerEventCapacityPerEmitter = 0;
            uint32_t Generation = 0;

            uint32_t ParticleStateLayoutIndex = 0;
        };

        struct SGPUEmitterInstanceState
        {
            float SpawnAccumulator = 0.0f;
            float BurstAccumulator = 0.0f;
            uint32_t BufferCursor = 0;
            uint32_t EmissionIndex = 0;

            uint32_t Generation = 0;
        };

        struct SGPUSpawnRequest
        {
            uint32_t SpawnCursor = 0;
            uint32_t SpawnCount = 0;
            uint32_t EmissionIndex = 0;
            uint32_t Generation = 0;
        };

        struct SGPUTriggerTarget
        {
            uint32_t TargetEmitterIndex = 0;
            uint32_t BurstCount = 0;
            float    DelaySeconds = 0.0f;
        };

        struct SGPUTriggerEvent
        {
            float RemainingDelaySeconds = 0.0f;
            uint32_t SpawnCount = 0;
            uint32_t Generation = 0;
        };

        struct SGPUTriggerQueueState
        {
            uint32_t Count = 0;
            uint32_t OverflowCount = 0;
        };

        struct SGPUSystemSchedulerState
        {
            uint32_t Generation = 0;
            uint32_t ActiveTriggerBufferIndex = 0;
            uint32_t ResetPending = 0;
        };

        // Identifies the system instance processed by scheduler compute dispatches.
        struct SSchedulePushConstants
        {
            uint32_t InstanceIndex = 0;
        };

        // Identifies the system instance and emitter processed by spawn dispatches.
        struct SSpawnPushConstants
        {
            uint32_t InstanceIndex = 0;
            uint32_t EmitterIndex = 0;
        };

        // Matches ParticlesConstraints.cs.hlsl (36 bytes).
        struct SConstraintPushConstants
        {
            uint32_t ParticleOffset = 0;
            uint32_t ParticleCount = 0;
            uint32_t MaxPoints = 0;
            uint32_t OrderStep = 1;
            float SegmentLength = 0;
            float Stiffness = 0;
            uint32_t SolverIterations = 0;
            uint32_t PinFirstParticle = 1;
            float DeltaSeconds = 0;
        };

        // Update dispatches use the same ABI as scheduler dispatches.
        using SUpdatePushConstants = SSchedulePushConstants;

        SGPUEmitter ToEmitterData(
            const SCompiledEmitter& emitter,
            uint32_t operationBaseOffset,
            uint32_t triggerTargetBaseOffset
        )
        {
            return {
                .LocalParticleOffset = emitter.LocalParticleOffset,
                .MaxParticles = emitter.MaxParticles,
                .SpawnOperationOffset = operationBaseOffset + emitter.SpawnOperationOffset,
                .SpawnOperationCount = emitter.SpawnOperationCount,
                .UpdateOperationOffset = operationBaseOffset + emitter.UpdateOperationOffset,
                .UpdateOperationCount = emitter.UpdateOperationCount,
                .TriggerTargetOffset = triggerTargetBaseOffset + emitter.TriggerTargetOffset,
                .TriggerTargetCount = emitter.TriggerTargetCount,
                .RenderMode = uint32_t(emitter.RenderMode),
                .SpawnRatePerSecond = emitter.SpawnRatePerSecond,
                .GravityScale = emitter.GravityScale,
                .BurstDelaySeconds = emitter.BurstDelaySeconds,
                .BurstIntervalSeconds = emitter.BurstIntervalSeconds,
                .BurstCount = emitter.BurstCount,
                .IsTriggerDriven = emitter.IsTriggerDriven ? 1u : 0u,
                .KillOnLifetimeExpired = emitter.KillOnLifetimeExpired ? 1u : 0u,
            };
        }

        SGPUTriggerTarget ToTriggerTargetData(const SCompiledTriggerTarget& target)
        {
            return {
                .TargetEmitterIndex = target.TargetEmitterIndex,
                .BurstCount = target.BurstCount,
                .DelaySeconds = target.DelaySeconds,
            };
        }

        glm::mat4 GetParticleRenderTransform(
            const SCompiledEmitter& emitter,
            const SystemInstanceRenderProxy& proxy
        )
        {
            return emitter.SimulationSpace == EParticleSimulationSpace::Local
                ? proxy.GetWorldTransform()
                : glm::mat4{ 1.0f };
        }
    }

    struct Simulator::SGraphBuffers
    {
        /** Params constant buffer. */
        SRGBufferHandle Params;

        SRGBufferHandle EmitterStates;
        SRGBufferHandle SpawnRequests;
        SRGBufferHandle TriggerEventsA;
        SRGBufferHandle TriggerEventsB;
        SRGBufferHandle TriggerQueues;
        SRGBufferHandle SchedulerStates;
    };

    Simulator::Simulator(
        const GraphicsContext* context,
        const ShaderLoader* shaderLoader,
        const SResourcePoolLimits& limits
    ) : m_Limits(limits),
        m_ParticleStateLayouts(m_Limits.ParticleCapacity),
        m_ResourcePool(m_Limits, m_ParticleStateLayouts),
        m_GraphicsContext(context)
    {
        EE_CORE_ASSERT(context, "Aether Simulator requires a graphics context.")
        EE_CORE_ASSERT(shaderLoader, "Aether Simulator requires a shader loader.")
        EE_CORE_INFO("Initializing Aether Simulator.")

        if (!context || !shaderLoader ||
            m_Limits.ConstantCapacity > UINT32_MAX / sizeof(uint32_t) ||
            m_Limits.ParameterWordCapacity > UINT32_MAX / sizeof(uint32_t))
        {
            EE_CORE_ERROR("Aether requires a graphics context, a shader loader, and value buffers within the 32-bit byte address range.");
            return;
        }

        if (!Init(shaderLoader))
            return;

        CreateBuffers();

        BindShaderParameters();
    }

    void Simulator::BeginFrame(const Timestep& timestep)
    {
        if (!m_ConstantBuffer || !m_ParameterBuffer) return;
        ProcessCompletedRetirements();
        m_ParameterUploads[m_GraphicsContext->GetFrameIndex()].clear();
        m_LastDeltaTimeSeconds = timestep.GetSeconds();
        m_ElapsedTimeSeconds += timestep.GetSeconds();
    }

    Ref<const RenderFrame> Simulator::AddPasses(
        RenderGraphBuilder& graphBuilder,
        const FrameSubmission& submission
    )
    {
        return AddStepPasses(
            graphBuilder,
            submission,
            std::span(&m_LastDeltaTimeSeconds, 1),
            m_ElapsedTimeSeconds - m_LastDeltaTimeSeconds
        );
    }

    Ref<const RenderFrame> Simulator::AddStepPasses(
        RenderGraphBuilder& graphBuilder,
        const FrameSubmission& submission,
        const std::span<const float> steps,
        const float initialTime
    )
    {
        if (!m_ConstantBuffer || !m_ParameterBuffer || steps.empty())
            return nullptr;

        const auto invalidStep = std::ranges::any_of(steps, [](const float step) {
            return !std::isfinite(step) || step < 0;
        });

        if (!std::isfinite(initialTime) || initialTime < 0 || invalidStep)
        {
            EE_CORE_ERROR("Aether simulation requires finite, nonnegative step and initial times.");
            return nullptr;
        }

        const auto serial = ++m_SubmissionSerial;

        m_LastMetrics = {
            .SubmissionSerial = serial,
            .DeltaTimeSeconds = steps.back(),
            .ElapsedTimeSeconds = initialTime,
            .RequestedSystemInstanceCount = submission.GetRenderProxies().size(),
            .TriggerEventCapacityPerEmitter = m_Limits.TriggerEventCapacityPerEmitter,
        };

        const auto instances = ResolveSubmittedInstances(submission);
        auto batches = BuildSimulationBatches(instances);
        const auto batchCount = batches.size();
        const auto extent = m_GraphicsContext->GetRenderTarget()->GetExtent();

        std::vector<SParamsData> parameters;
        parameters.reserve(steps.size());

        float elapsed = initialTime;
        for (const float step : steps)
        {
            elapsed += step;
            parameters.push_back({
                .Time = { step, elapsed, 0, 0 },
                .Viewport = { (float)extent.Width, (float)extent.Height, 0, 0 }
            });
        }

        const auto upload = StagingBuffer::Create(
            m_GraphicsContext,
            parameters.size() * sizeof(SParamsData),
            parameters.data()
        );
        if (!upload || !upload->IsValid())
        {
            EE_CORE_ERROR("Could not allocate the Aether simulation parameter upload.");
            return nullptr;
        }

        m_ParameterUploads[m_GraphicsContext->GetFrameIndex()].push_back(upload);

        if (!batches.empty() &&
            !AddSimulationPasses(graphBuilder, std::move(batches), upload, steps))
            return nullptr;

        m_LastDeltaTimeSeconds = steps.back();
        m_ElapsedTimeSeconds = elapsed;

        m_LastMetrics.DeltaTimeSeconds = m_LastDeltaTimeSeconds;
        m_LastMetrics.ElapsedTimeSeconds = elapsed;
        m_LastMetrics.SimulationBatchCount = batchCount;

        return CreateRef<RenderFrame>(
            BuildRenderResources(),
            m_EmitterBuffer,
            BuildRenderItems(instances),
            serial,
            m_ElapsedTimeSeconds
        );
    }

    bool Simulator::AddSimulationPasses(
        RenderGraphBuilder& graphBuilder,
        std::vector<SSimulationBatch> batches,
        const Ref<StagingBuffer>& upload,
        const std::span<const float> steps
    )
    {
        const auto add = [&graphBuilder](const char* name, const Ref<Buffer>& buffer)
        {
            return graphBuilder.RegisterExternalBuffer(name, buffer);
        };

        const SGraphBuffers buffers{
            .Params = add("Aether Params", m_ParamsBuffer),
            .EmitterStates = add("Aether Emitter States", m_EmitterStateBuffer),
            .SpawnRequests = add("Aether Spawn Requests", m_SpawnRequestBuffer),
            .TriggerEventsA = add("Aether Trigger Events A", m_TriggerEventBuffers[0]),
            .TriggerEventsB = add("Aether Trigger Events B", m_TriggerEventBuffers[1]),
            .TriggerQueues = add("Aether Trigger Queues", m_TriggerQueueStateBuffer),
            .SchedulerStates = add("Aether Scheduler States", m_SystemSchedulerStateBuffer)
        };

        // Every step runs the same batches, so their callbacks share them.
        std::vector<std::pair<SRGBufferHandle, Ref<const SSimulationBatch>>> work;
        for (auto& batch : batches)
        {
            const auto* runtime = FindParticleStateLayoutRuntime(batch.ParticleStateLayout);
            EE_CORE_ASSERT(runtime, "Aether particle state layout runtime is missing.")
            if (!runtime) return false;

            work.emplace_back(
                add("Aether Particles", runtime->ParticleStateBuffer),
                CreateRef<const SSimulationBatch>(std::move(batch))
            );
        }

        for (size_t index = 0; index < steps.size(); ++index)
        {
            const auto pass = graphBuilder.AddPass(
                "Aether Params Upload",
                { .Buffers = {{ buffers.Params, EResourceAccess::TransferDst }} },
                [upload, params = buffers.Params, index](const RenderGraphPassContext& context)
                {
                    const auto buffer = context.GetBuffer(params);
                    if (!buffer) return;

                    SBufferCopy region{
                        .SrcOffset = index * sizeof(SParamsData),
                        .Size = sizeof(SParamsData)
                    };
                    context.GetCommandBuffer()->CopyBuffer(
                        upload,
                        buffer,
                        std::span(&region, 1)
                    );
                }
            );
            if (!pass.IsValid()) return false;

            for (const auto& [particles, batch] : work)
                AddBatchPasses(graphBuilder, buffers, particles, batch, steps[index]);
        }

        // Later frames continue from this state, even when nothing draws it now.
        graphBuilder.MarkOutput(buffers.EmitterStates);
        graphBuilder.MarkOutput(buffers.TriggerEventsA);
        graphBuilder.MarkOutput(buffers.TriggerEventsB);
        graphBuilder.MarkOutput(buffers.TriggerQueues);
        graphBuilder.MarkOutput(buffers.SchedulerStates);

        const auto stepCount = (uint32_t)steps.size();
        for (const auto& [particles, batch] : work)
        {
            graphBuilder.MarkOutput(particles);

            // The draws get the particles from the material scene, not from the graph.
            graphBuilder.UseExternalAccess(
                particles,
                EResourceAccess::VertexBuffer | EResourceAccess::ShaderReadGraphics
            );

            for (const auto& instance : batch->Instances)
            {
                const auto& emitters = instance.Proxy->GetCompiledSystem().Emitters;
                const auto spawnCount = std::ranges::count_if(
                    emitters,
                    [](const auto& emitter) { return emitter.MaxParticles != 0; }
                );

                m_LastMetrics.ScheduledEmitterCount +=
                    instance.Allocation.Emitters.Count * stepCount;
                m_LastMetrics.SpawnDispatchCount += (uint32_t)spawnCount * stepCount;
            }
        }

        return true;
    }

    void Simulator::AddBatchPasses(
        RenderGraphBuilder& graphBuilder,
        const SGraphBuffers& buffers,
        const SRGBufferHandle particles,
        const Ref<const SSimulationBatch>& batch,
        const float deltaSeconds
    )
    {
        graphBuilder.AddPass(
            "Aether Schedule",
            {
                .Buffers = {
                    { buffers.Params, EResourceAccess::ConstantBuffer },
                    { buffers.EmitterStates, EResourceAccess::ShaderWriteCompute },
                    { buffers.SpawnRequests, EResourceAccess::ShaderWriteCompute },
                    { buffers.TriggerEventsA, EResourceAccess::ShaderWriteCompute },
                    { buffers.TriggerEventsB, EResourceAccess::ShaderWriteCompute },
                    { buffers.TriggerQueues, EResourceAccess::ShaderWriteCompute },
                    { buffers.SchedulerStates, EResourceAccess::ShaderWriteCompute }
                }
            },
            [this, batch](const RenderGraphPassContext& context)
            {
                DispatchSchedule(context.GetCommandBuffer(), *batch);
            }
        );

        graphBuilder.AddPass(
            "Aether Spawn",
            {
                .Buffers = {
                    { buffers.Params, EResourceAccess::ConstantBuffer },
                    { buffers.SpawnRequests, EResourceAccess::ShaderReadCompute },
                    { particles, EResourceAccess::ShaderWriteCompute }
                }
            },
            [this, batch](const RenderGraphPassContext& context)
            {
                DispatchSpawn(context.GetCommandBuffer(), *batch);
            }
        );

        graphBuilder.AddPass(
            "Aether Update",
            {
                .Buffers = {
                    { buffers.Params, EResourceAccess::ConstantBuffer },
                    { particles, EResourceAccess::ShaderWriteCompute }
                }
            },
            [this, batch](const RenderGraphPassContext& context)
            {
                DispatchUpdate(context.GetCommandBuffer(), *batch);
            }
        );

        if (!batch->HasConstraints())
            return;

        graphBuilder.AddPass(
            "Aether Constraints",
            { .Buffers = {{ particles, EResourceAccess::ShaderWriteCompute }} },
            [this, batch, deltaSeconds](const RenderGraphPassContext& context)
            {
                DispatchConstraints(context.GetCommandBuffer(), *batch, deltaSeconds);
            }
        );
    }

    void Simulator::Retire(const SSystemInstanceKey& key)
    {
        const auto found = m_InstanceRecords.find(key);
        if (found == m_InstanceRecords.end())
            return;

        QueueRetirement(found->second.Allocation);
        m_InstanceRecords.erase(found);
        m_AllocationFailures.erase(key);
        m_UnsupportedParticleStateLayoutInstances.erase(key);
    }

    bool Simulator::Init(const ShaderLoader* shaderLoader)
    {
        m_SchedulerBeginShader = shaderLoader->LoadShader(
            "./Shaders/Aether/",
            std::array<std::string_view, 1>{ "ParticlesSchedulerBegin" },
            "ParticlesSchedulerBegin",
            EShaderStage::Compute
        );
        if (!m_SchedulerBeginShader)
        {
            EE_CORE_ERROR("Could not load the Aether scheduler begin shader.");
            return false;
        }

        m_SchedulerInitEmittersShader = shaderLoader->LoadShader(
            "./Shaders/Aether/",
            std::array<std::string_view, 1>{ "ParticlesSchedulerInitEmitters" },
            "ParticlesSchedulerInitEmitters",
            EShaderStage::Compute
        );
        if (!m_SchedulerInitEmittersShader)
        {
            EE_CORE_ERROR("Could not load the Aether scheduler emitter initialization shader.");
            return false;
        }

        m_SchedulerScheduleEmittersShader = shaderLoader->LoadShader(
            "./Shaders/Aether/",
            std::array<std::string_view, 1>{ "ParticlesSchedulerScheduleEmitters" },
            "ParticlesSchedulerScheduleEmitters",
            EShaderStage::Compute
        );
        if (!m_SchedulerScheduleEmittersShader)
        {
            EE_CORE_ERROR("Could not load the Aether scheduler emitter scheduling shader.");
            return false;
        }

        m_SchedulerFinalizeShader = shaderLoader->LoadShader(
            "./Shaders/Aether/",
            std::array<std::string_view, 1>{ "ParticlesSchedulerFinalize" },
            "ParticlesSchedulerFinalize",
            EShaderStage::Compute
        );
        if (!m_SchedulerFinalizeShader)
        {
            EE_CORE_ERROR("Could not load the Aether scheduler finalize shader.");
            return false;
        }

        SPipelineCreateInfo pipelineInfo{};
        pipelineInfo.Shader = m_SchedulerBeginShader;
        m_SchedulerBeginPipeline = ComputePipeline::Create(m_GraphicsContext, pipelineInfo);

        pipelineInfo.Shader = m_SchedulerInitEmittersShader;
        m_SchedulerInitEmittersPipeline = ComputePipeline::Create(m_GraphicsContext, pipelineInfo);

        pipelineInfo.Shader = m_SchedulerScheduleEmittersShader;
        m_SchedulerScheduleEmittersPipeline = ComputePipeline::Create(
            m_GraphicsContext,
            pipelineInfo
        );

        pipelineInfo.Shader = m_SchedulerFinalizeShader;
        m_SchedulerFinalizePipeline = ComputePipeline::Create(m_GraphicsContext, pipelineInfo);

        return CreateCoreV1ParticleStateLayoutRuntime(shaderLoader);
    }

    bool Simulator::CreateCoreV1ParticleStateLayoutRuntime(const ShaderLoader* shaderLoader)
    {
        EE_CORE_ASSERT(
            m_ParticleStateLayouts.Find(EParticleStateLayout::CoreV1),
            "Aether requires a CoreV1 particle state layout descriptor."
        )

        EE_CORE_ASSERT(
            !FindParticleStateLayoutRuntime(EParticleStateLayout::CoreV1),
            "Aether cannot create the CoreV1 particle state runtime twice."
        )

        m_ParticleStateLayoutRuntimes.push_back({
            .Key = EParticleStateLayout::CoreV1,
        });

        auto& runtime = m_ParticleStateLayoutRuntimes.back();

        runtime.SpawnShader = shaderLoader->LoadShader(
            "./Shaders/Aether/",
            std::array<std::string_view, 1>{ "ParticlesSpawn" },
            "ParticlesSpawn",
            EShaderStage::Compute
        );
        if (!runtime.SpawnShader)
        {
            EE_CORE_ERROR("Could not load the Aether particle spawn shader.");
            return false;
        }

        runtime.UpdateShader = shaderLoader->LoadShader(
            "./Shaders/Aether/",
            std::array<std::string_view, 1>{ "ParticlesUpdate" },
            "ParticlesUpdate",
            EShaderStage::Compute
        );
        if (!runtime.UpdateShader)
        {
            EE_CORE_ERROR("Could not load the Aether particle update shader.");
            return false;
        }

        SPipelineCreateInfo pipelineInfo{};
        pipelineInfo.Shader = runtime.SpawnShader;
        runtime.SpawnPipeline = ComputePipeline::Create(m_GraphicsContext, pipelineInfo);

        pipelineInfo.Shader = runtime.UpdateShader;
        runtime.UpdatePipeline = ComputePipeline::Create(m_GraphicsContext, pipelineInfo);

        runtime.ConstraintShader = shaderLoader->LoadShader(
            "./Shaders/Aether/",
            std::array<std::string_view, 1>{ "ParticlesConstraints" },
            "ParticlesConstraints",
            EShaderStage::Compute
        );
        if (!runtime.ConstraintShader)
        {
            EE_CORE_ERROR("Could not load the Aether particle constraint shader.");
            return false;
        }

        pipelineInfo.Shader = runtime.ConstraintShader;
        runtime.ConstraintPipeline = ComputePipeline::Create(m_GraphicsContext, pipelineInfo);

        return true;
    }

    void Simulator::CreateBuffers()
    {
        for (const auto& descriptor : m_ParticleStateLayouts.GetDescriptors())
        {
            auto* runtime = FindParticleStateLayoutRuntime(descriptor.Key);

            EE_CORE_ASSERT(runtime, "Particle state layout requires a simulation runtime.")
            if (!runtime) continue;

            auto particleInfo = StorageBuffer::CreateBufferInfo(
                descriptor.ParticleStateStride * descriptor.ParticleCapacity,
                nullptr
            );
            particleInfo.Usage |= EBufferUsage::VertexBuffer;

            runtime->ParticleStateBuffer = StorageBuffer::Create(
                m_GraphicsContext,
                particleInfo
            );
        }

        m_EmitterStateBuffer = StorageBuffer::Create(
            m_GraphicsContext,
            sizeof(SGPUEmitterInstanceState) * m_Limits.EmitterCapacity
        );

        m_SpawnRequestBuffer = StorageBuffer::Create(
            m_GraphicsContext,
            sizeof(SGPUSpawnRequest) * m_Limits.EmitterCapacity
        );

        m_TriggerTargetBuffer = DynamicStorageBuffer::Create(
            m_GraphicsContext,
            sizeof(SGPUTriggerTarget) * m_Limits.TriggerTargetCapacity
        );

        for (auto& buffer : m_TriggerEventBuffers)
        {
            buffer = StorageBuffer::Create(
                m_GraphicsContext,
                sizeof(SGPUTriggerEvent) *
                    m_Limits.EmitterCapacity *
                    m_Limits.TriggerEventCapacityPerEmitter
            );
            buffer->Clear();
        }

        m_TriggerQueueStateBuffer = StorageBuffer::Create(
            m_GraphicsContext,
            sizeof(SGPUTriggerQueueState) * m_Limits.EmitterCapacity * 2
        );

        m_SystemInstanceBuffer = DynamicStorageBuffer::Create(
            m_GraphicsContext,
            sizeof(SGPUSystemInstance) * m_Limits.MaxSystemInstances
        );

        m_SystemSchedulerStateBuffer = StorageBuffer::Create(
            m_GraphicsContext,
            sizeof(SGPUSystemSchedulerState) * m_Limits.MaxSystemInstances
        );

        m_EmitterBuffer = DynamicStorageBuffer::Create(
            m_GraphicsContext,
            sizeof(SGPUEmitter) * m_Limits.EmitterCapacity
        );

        m_OperationBuffer = DynamicStorageBuffer::Create(
            m_GraphicsContext,
            sizeof(SGPUOperation) * m_Limits.OperationCapacity
        );

        m_OperandBuffer = DynamicStorageBuffer::Create(
            m_GraphicsContext,
            sizeof(uint32_t) * m_Limits.OperandCapacity
        );

        m_ConstantBuffer = DynamicStorageBuffer::Create(
            m_GraphicsContext,
            sizeof(uint32_t) * std::max<std::size_t>(1, m_Limits.ConstantCapacity)
        );

        m_ParameterBuffer = DynamicStorageBuffer::Create(
            m_GraphicsContext,
            sizeof(uint32_t) * std::max<std::size_t>(1, m_Limits.ParameterWordCapacity)
        );

        m_ParamsBuffer = UniformBuffer::Create(
            m_GraphicsContext,
            sizeof(SParamsData)
        );

        m_EmitterStateBuffer->Clear();
        m_SpawnRequestBuffer->Clear();
        m_TriggerQueueStateBuffer->Clear();
        m_SystemSchedulerStateBuffer->Clear();
    }

    void Simulator::BindShaderParameters()
    {
        constexpr SSchedulePushConstants schedulePushConstants{};

        m_SchedulerBeginShader->SetPushConstant(
            "pc",
            (void*)&schedulePushConstants,
            sizeof(schedulePushConstants)
        );

        m_SchedulerBeginShader->BindStorageBuffer("instances", m_SystemInstanceBuffer);
        m_SchedulerBeginShader->BindStorageBuffer("schedulerStates", m_SystemSchedulerStateBuffer);

        m_SchedulerInitEmittersShader->SetPushConstant(
            "pc",
            (void*)&schedulePushConstants,
            sizeof(schedulePushConstants)
        );

        m_SchedulerInitEmittersShader->BindStorageBuffer("emitters", m_EmitterBuffer);
        m_SchedulerInitEmittersShader->BindStorageBuffer(
            "instances",
            m_SystemInstanceBuffer
        );
        m_SchedulerInitEmittersShader->BindStorageBuffer(
            "emitterStates",
            m_EmitterStateBuffer
        );
        m_SchedulerInitEmittersShader->BindStorageBuffer(
            "triggerQueueStates",
            m_TriggerQueueStateBuffer
        );
        m_SchedulerInitEmittersShader->BindStorageBuffer(
            "schedulerStates",
            m_SystemSchedulerStateBuffer
        );

        m_SchedulerScheduleEmittersShader->SetPushConstant(
            "pc",
            (void*)&schedulePushConstants,
            sizeof(schedulePushConstants)
        );

        m_SchedulerScheduleEmittersShader->BindStorageBuffer(
            "instances",
            m_SystemInstanceBuffer
        );
        m_SchedulerScheduleEmittersShader->BindStorageBuffer(
            "emitters",
            m_EmitterBuffer
        );
        m_SchedulerScheduleEmittersShader->BindStorageBuffer(
            "emitterStates",
            m_EmitterStateBuffer
        );
        m_SchedulerScheduleEmittersShader->BindStorageBuffer(
            "spawnRequests",
            m_SpawnRequestBuffer
        );
        m_SchedulerScheduleEmittersShader->BindStorageBuffer(
            "triggerTargets",
            m_TriggerTargetBuffer
        );
        m_SchedulerScheduleEmittersShader->BindStorageBuffer(
            "triggerEventsA",
            m_TriggerEventBuffers[0]
        );
        m_SchedulerScheduleEmittersShader->BindStorageBuffer(
            "triggerEventsB",
            m_TriggerEventBuffers[1]
        );
        m_SchedulerScheduleEmittersShader->BindStorageBuffer(
            "triggerQueueStates",
            m_TriggerQueueStateBuffer
        );
        m_SchedulerScheduleEmittersShader->BindStorageBuffer(
            "schedulerStates",
            m_SystemSchedulerStateBuffer
        );
        m_SchedulerScheduleEmittersShader->BindConstantBuffer(
            "cbParams",
            m_ParamsBuffer
        );

        m_SchedulerFinalizeShader->SetPushConstant(
            "pc",
            (void*)&schedulePushConstants,
            sizeof(schedulePushConstants)
        );

        m_SchedulerFinalizeShader->BindStorageBuffer("instances", m_SystemInstanceBuffer);
        m_SchedulerFinalizeShader->BindStorageBuffer("schedulerStates", m_SystemSchedulerStateBuffer);

        for (const auto& runtime : m_ParticleStateLayoutRuntimes)
            BindParticleStateLayoutShaderParameters(runtime);
    }

    void Simulator::BindParticleStateLayoutShaderParameters(
        const SParticleStateLayoutRuntime& runtime
    ) const
    {
        EE_CORE_ASSERT(
            runtime.ParticleStateBuffer,
            "Aether cannot bind and uninitialized particle state layout runtime."
        )
        if (!runtime.ParticleStateBuffer) return;

        if (runtime.ConstraintShader)
        {
            constexpr SConstraintPushConstants constraintConstants{};
            runtime.ConstraintShader->SetPushConstant(
                "pc",
                (void*)&constraintConstants,
                sizeof(constraintConstants)
            );
            runtime.ConstraintShader->BindStorageBuffer(
                "particles",
                runtime.ParticleStateBuffer
            );
        }

        constexpr SSpawnPushConstants spawnPushConstants{};

        runtime.SpawnShader->SetPushConstant(
            "pc",
            (void*)&spawnPushConstants,
            sizeof(spawnPushConstants)
        );

        runtime.SpawnShader->BindStorageBuffer("particles", runtime.ParticleStateBuffer);
        runtime.SpawnShader->BindStorageBuffer("instances", m_SystemInstanceBuffer);
        runtime.SpawnShader->BindStorageBuffer("emitters", m_EmitterBuffer);
        runtime.SpawnShader->BindStorageBuffer("spawnRequests", m_SpawnRequestBuffer);
        runtime.SpawnShader->BindStorageBuffer("operations", m_OperationBuffer);
        runtime.SpawnShader->BindStorageBuffer("operands", m_OperandBuffer);
        runtime.SpawnShader->BindStorageBuffer("constants", m_ConstantBuffer);
        runtime.SpawnShader->BindStorageBuffer("parameters", m_ParameterBuffer);
        runtime.SpawnShader->BindConstantBuffer("cbParams", m_ParamsBuffer);

        constexpr SUpdatePushConstants updatePushConstants{};
        runtime.UpdateShader->SetPushConstant(
            "pc",
            (void*)&updatePushConstants,
            sizeof(updatePushConstants)
        );

        runtime.UpdateShader->BindStorageBuffer("particles", runtime.ParticleStateBuffer);
        runtime.UpdateShader->BindStorageBuffer("instances", m_SystemInstanceBuffer);
        runtime.UpdateShader->BindStorageBuffer("emitters", m_EmitterBuffer);
        runtime.UpdateShader->BindStorageBuffer("operations", m_OperationBuffer);
        runtime.UpdateShader->BindStorageBuffer("operands", m_OperandBuffer);
        runtime.UpdateShader->BindStorageBuffer("constants", m_ConstantBuffer);
        runtime.UpdateShader->BindStorageBuffer("parameters", m_ParameterBuffer);
        runtime.UpdateShader->BindConstantBuffer("cbParams", m_ParamsBuffer);
    }

    Simulator::SInstanceRecord* Simulator::ResolveInstanceRecord(
        const SystemInstanceRenderProxy& proxy
    )
    {
        const auto found = m_InstanceRecords.find(proxy.GetKey());

        if (found != m_InstanceRecords.end() &&
            found->second.SystemInstanceRevision == proxy.GetRevision())
        {
            return &found->second;
        }

        const auto& system = proxy.GetCompiledSystem();

        const auto allocation = m_ResourcePool.Allocate(system);
        if (!allocation)
        {
            // A replacement can fail to fit beside its previous allocation even
            // when it fits by itself. Retire the stale allocation so a later
            // frame can retry after this frame slot's fence completes.
            if (found != m_InstanceRecords.end())
            {
                QueueRetirement(found->second.Allocation);
                m_InstanceRecords.erase(found);
            }

            if (m_AllocationFailures.insert(proxy.GetKey()).second)
            {
                EE_CORE_ERROR(
                    "Aether GPU resource pool exhausted for system '{}'.",
                    system.SourceId
                )
            }
            return nullptr;
        }

        ClearParticleAllocation(*allocation);
        UploadCompiledSystem(proxy, *allocation);

        const SInstanceRecord replacement{
            .SystemInstanceKey = proxy.GetKey(),
            .SystemInstanceRevision = proxy.GetRevision(),
            .CompiledSystemId = system.SourceId,
            .CompilationRevision = system.CompilationRevision,
            .ParameterRevision = proxy.GetParameterRevision(),
            .Allocation = *allocation,
        };

        if (found == m_InstanceRecords.end())
        {
            const auto [it, inserted] = m_InstanceRecords.emplace(proxy.GetKey(), replacement);

            EE_CORE_ASSERT(inserted, "Aether system instance registry insertion failed.")
            m_AllocationFailures.erase(proxy.GetKey());
            return &it->second;
        }

        // The replacement is fully allocated and uploaded before retiring the
        // previous record.
        QueueRetirement(found->second.Allocation);
        found->second = replacement;
        m_AllocationFailures.erase(proxy.GetKey());
        return &found->second;
    }

    void Simulator::UploadInstanceData(
        const SystemInstanceRenderProxy& proxy,
        SInstanceRecord& record
    )
    {
        if (record.ParameterRevision != proxy.GetParameterRevision())
        {
            UploadInstanceParameters(proxy, record.Allocation);
            record.ParameterRevision = proxy.GetParameterRevision();
        }

        const auto& system = proxy.GetCompiledSystem();
        const auto& allocation = record.Allocation;

        const SGPUSystemInstance data
        {
            .ParticleBaseOffset = allocation.Particles.Offset,
            .EmitterBaseOffset = allocation.Emitters.Offset,
            .OperationBaseOffset = allocation.Operations.Offset,
            .OperandBaseOffset = allocation.Operands.Offset,
            .ConstantBaseOffset = allocation.Constants.Offset,
            .ParameterBaseOffset = allocation.Parameters.Offset,
            .EmitterStateBaseOffset = allocation.EmitterStates.Offset,
            .SpawnRequestBaseOffset = allocation.SpawnRequests.Offset,
            .TriggerEventBaseOffset = allocation.TriggerEvents.Offset,
            .TriggerQueueStateBaseOffset = allocation.TriggerQueueStates.Offset,
            .ParticleCount = allocation.Particles.Count,
            .EmitterCount = allocation.Emitters.Count,
            .TriggerEventCapacityPerEmitter = m_Limits.TriggerEventCapacityPerEmitter,
            .Generation = allocation.Generation,
            .ParticleStateLayoutIndex = (uint32_t)system.ParticleStateLayout,
        };

        m_SystemInstanceBuffer->UpdateData(
            &data,
            sizeof(data),
            allocation.InstanceIndex * sizeof(data)
        );
    }

    void Simulator::UploadCompiledSystem(
        const SystemInstanceRenderProxy& proxy,
        const SSystemInstanceAllocation& allocation
    ) const
    {
        const auto& system = proxy.GetCompiledSystem();

        auto* emitters = (SGPUEmitter*)m_EmitterBuffer->Map();
        for (uint32_t i = 0; i < allocation.Emitters.Count; ++i)
        {
            emitters[allocation.Emitters.Offset + i] = ToEmitterData(
                system.Emitters[i],
                allocation.Operations.Offset,
                allocation.TriggerTargets.Offset
            );
        }

        // Shared references remain relative to the compiled program and the instance.
        if (allocation.UploadProgram)
        {
            if (allocation.Operations.Count)
                m_OperationBuffer->UpdateData(
                    system.ModuleData.Operations.data(),
                    allocation.Operations.Count * sizeof(SGPUOperation),
                    allocation.Operations.Offset * sizeof(SGPUOperation)
                );
            if (allocation.Operands.Count)
                m_OperandBuffer->UpdateData(
                    system.ModuleData.Operands.data(),
                    allocation.Operands.Count * sizeof(uint32_t),
                    allocation.Operands.Offset * sizeof(uint32_t)
                );
            if (allocation.Constants.Count)
                m_ConstantBuffer->UpdateData(
                    system.ModuleData.Constants.data(),
                    allocation.Constants.Count * sizeof(uint32_t),
                    allocation.Constants.Offset * sizeof(uint32_t)
                );
        }

        UploadInstanceParameters(proxy, allocation);

        auto* targets = (SGPUTriggerTarget*)m_TriggerTargetBuffer->Map();
        for (uint32_t i = 0; i < allocation.TriggerTargets.Count; ++i)
            targets[allocation.TriggerTargets.Offset + i] =
                ToTriggerTargetData(system.TriggerTargets[i]);
    }

    void Simulator::UploadInstanceParameters(
        const SystemInstanceRenderProxy& proxy,
        const SSystemInstanceAllocation& allocation
    ) const
    {
        const auto words = proxy.GetParameterWords();

        EE_CORE_ASSERT(
            words.size() == allocation.Parameters.Count,
            "Aether parameter upload does not match its allocation."
        )
        if (words.size() != allocation.Parameters.Count || words.empty())
            return;

        m_ParameterBuffer->UpdateData(
            words.data(),
            words.size_bytes(),
            std::size_t(allocation.Parameters.Offset) * sizeof(uint32_t)
        );
    }

    Simulator::SParticleStateLayoutRuntime* Simulator::FindParticleStateLayoutRuntime(
        const EParticleStateLayout layout
    )
    {
        for (auto& runtime : m_ParticleStateLayoutRuntimes)
            if (runtime.Key == layout) return &runtime;
        return nullptr;
    }

    const Simulator::SParticleStateLayoutRuntime* Simulator::FindParticleStateLayoutRuntime(
        const EParticleStateLayout layout
    ) const
    {
        for (const auto& runtime : m_ParticleStateLayoutRuntimes)
            if (runtime.Key == layout) return &runtime;
        return nullptr;
    }

    bool Simulator::IsParticleStateLayoutSupported(const EParticleStateLayout layout) const
    {
        const auto* runtime = FindParticleStateLayoutRuntime(layout);
        return runtime && runtime->IsReady();
    }

    std::vector<Simulator::SSubmittedSystemInstance> Simulator::ResolveSubmittedInstances(
        const FrameSubmission& submission
    )
    {
        std::vector<SSubmittedSystemInstance> instances;
        instances.reserve(submission.GetRenderProxies().size());

        for (const auto& proxy : submission.GetRenderProxies())
        {
            const auto& system = proxy->GetCompiledSystem();
            m_LastMetrics.RequestedEmitterCount += system.Emitters.size();
            m_LastMetrics.RequestedParticleCapacity += system.TotalMaxParticles;

            if (!IsParticleStateLayoutSupported(system.ParticleStateLayout))
            {
                if (m_UnsupportedParticleStateLayoutInstances.insert(proxy->GetKey()).second)
                {
                    EE_CORE_ERROR(
                        "Aether particle state layout '{}' is unsupported for system '{}'.",
                        (uint32_t)system.ParticleStateLayout,
                        system.SourceId
                    )
                }
                continue;
            }

            m_UnsupportedParticleStateLayoutInstances.erase(proxy->GetKey());

            auto* record = ResolveInstanceRecord(*proxy);
            if (!record) continue;

            UploadInstanceData(*proxy, *record);

            ++m_LastMetrics.SubmittedSystemInstanceCount;
            m_LastMetrics.SubmittedEmitterCount += record->Allocation.Emitters.Count;
            m_LastMetrics.SubmittedParticleCapacity += record->Allocation.Particles.Count;

            instances.push_back({
                .Proxy = proxy,
                .Allocation = record->Allocation,
                .ParticleStateLayout = system.ParticleStateLayout,
            });
        }

        return instances;
    }

    std::vector<Simulator::SSimulationBatch> Simulator::BuildSimulationBatches(
        const std::vector<SSubmittedSystemInstance>& instances
    )
    {
        std::vector<SSimulationBatch> batches;

        for (const auto& instance : instances)
        {
            auto found = std::ranges::find_if(batches, [&instance](const auto& batch)
            {
                return batch.ParticleStateLayout == instance.ParticleStateLayout;
            });

            if (found == batches.end())
            {
                batches.push_back({
                    .ParticleStateLayout = instance.ParticleStateLayout,
                });
                found = std::prev(batches.end());
            }

            found->Instances.push_back(instance);
        }

        return batches;
    }

    std::vector<SParticleStateRenderResource> Simulator::BuildRenderResources() const
    {
        std::vector<SParticleStateRenderResource> resources;
        resources.reserve(m_ParticleStateLayoutRuntimes.size());

        for (const auto& runtime : m_ParticleStateLayoutRuntimes)
        {
            resources.push_back({
                .Layout = runtime.Key,
                .ParticleStateBuffer = runtime.ParticleStateBuffer,
            });
        }

        return resources;
    }

    std::vector<SRenderItem> Simulator::BuildRenderItems(
        const std::vector<SSubmittedSystemInstance>& instances
    )
    {
        std::vector<SRenderItem> items;

        for (const auto& instance : instances)
        {
            const auto& system = instance.Proxy->GetCompiledSystem();
            const auto& emitters = system.Emitters;

            for (uint32_t emitterIndex = 0; emitterIndex < emitters.size(); ++emitterIndex)
            {
                const auto& emitter = emitters[emitterIndex];
                if (emitter.MaxParticles == 0) continue;

                SRenderItem item{
                    .Allocation = instance.Allocation,
                    .ParticleStateLayout = instance.ParticleStateLayout,
                    .RenderMode = emitter.RenderMode,
                    .Material = emitter.Material,
                    .WorldTransform = GetParticleRenderTransform(emitter, *instance.Proxy),
                    .EmitterIndex = emitterIndex,
                    .LocalParticleOffset = emitter.LocalParticleOffset,
                    .ParticleCount = emitter.MaxParticles,
                    .RenderConfig = emitter.RenderConfig,
                };
                items.push_back(std::move(item));
            }
        }

        return items;
    }

    void Simulator::DispatchSchedule(
        const Ref<CommandBuffer>& cmd,
        const SSimulationBatch& batch
    ) const
    {
        // Scheduling: begin

        m_SchedulerBeginPipeline->Bind(cmd);

        for (const auto& instance : batch.Instances)
        {
            const SSchedulePushConstants pc{
                .InstanceIndex = instance.Allocation.InstanceIndex,
            };

            m_SchedulerBeginShader->SetPushConstant(cmd, "pc", (void*)&pc, sizeof(pc));
            cmd->Dispatch(1);
        }

        BarrierSchedulingBuffers(cmd);

        // Scheduling: init emitters

        m_SchedulerInitEmittersPipeline->Bind(cmd);

        for (const auto& instance : batch.Instances)
        {
            const SSchedulePushConstants pc{
                .InstanceIndex = instance.Allocation.InstanceIndex,
            };

            m_SchedulerInitEmittersShader->SetPushConstant(cmd, "pc", (void*)&pc, sizeof(pc));

            const auto emitterCount = instance.Allocation.Emitters.Count;
            cmd->Dispatch((emitterCount + COMPUTE_GROUP_SIZE - 1) / COMPUTE_GROUP_SIZE);
        }

        BarrierSchedulingBuffers(cmd);

        // Scheduling: generate spawn requests

        m_SchedulerScheduleEmittersPipeline->Bind(cmd);

        for (const auto& instance : batch.Instances)
        {
            const SSchedulePushConstants pc{
                .InstanceIndex = instance.Allocation.InstanceIndex,
            };

            m_SchedulerScheduleEmittersShader->SetPushConstant(cmd, "pc", (void*)&pc, sizeof(pc));

            const auto emitterCount = instance.Allocation.Emitters.Count;
            cmd->Dispatch((emitterCount + COMPUTE_GROUP_SIZE - 1) / COMPUTE_GROUP_SIZE);
        }

        BarrierSchedulingBuffers(cmd);

        // Scheduling: release trigger events

        m_SchedulerFinalizePipeline->Bind(cmd);

        for (const auto& instance : batch.Instances)
        {
            const SSchedulePushConstants pc{
                .InstanceIndex = instance.Allocation.InstanceIndex,
            };

            m_SchedulerFinalizeShader->SetPushConstant(cmd, "pc", (void*)&pc, sizeof(pc));
            cmd->Dispatch(1);
        }
    }

    void Simulator::DispatchSpawn(
        const Ref<CommandBuffer>& cmd,
        const SSimulationBatch& batch
    ) const
    {
        const auto* runtime = FindParticleStateLayoutRuntime(batch.ParticleStateLayout);
        EE_CORE_ASSERT(runtime, "Aether particle state layout runtime is missing.")
        if (!runtime) return;

        // Each dispatch writes only the particles of its emitter, so they can overlap. The
        // synchronization validation checks whole buffers and can report a false hazard.
        runtime->SpawnPipeline->Bind(cmd);

        for (const auto& instance : batch.Instances)
        {
            const auto& system = instance.Proxy->GetCompiledSystem();
            const auto emitterCount = instance.Allocation.Emitters.Count;

            for (uint32_t i = 0; i < emitterCount; ++i)
            {
                const auto maxParticles = system.Emitters[i].MaxParticles;
                if (maxParticles == 0) continue;

                const SSpawnPushConstants pc
                {
                    .InstanceIndex = instance.Allocation.InstanceIndex,
                    .EmitterIndex = i,
                };

                runtime->SpawnShader->SetPushConstant(cmd, "pc", (void*)&pc, sizeof(pc));
                cmd->Dispatch((maxParticles + SPAWN_GROUP_SIZE - 1) / SPAWN_GROUP_SIZE);
            }
        }
    }

    void Simulator::DispatchUpdate(
        const Ref<CommandBuffer>& cmd,
        const SSimulationBatch& batch
    ) const
    {
        const auto* runtime = FindParticleStateLayoutRuntime(batch.ParticleStateLayout);
        EE_CORE_ASSERT(runtime, "Aether particle state layout runtime is missing.")
        if (!runtime) return;

        runtime->UpdatePipeline->Bind(cmd);

        for (const auto& instance : batch.Instances)
        {
            const SUpdatePushConstants pc
            {
                .InstanceIndex = instance.Allocation.InstanceIndex,
            };

            runtime->UpdateShader->SetPushConstant(cmd, "pc", (void*)&pc, sizeof(pc));

            const auto particleCount = instance.Allocation.Particles.Count;
            cmd->Dispatch((particleCount + UPDATE_GROUP_SIZE - 1) / UPDATE_GROUP_SIZE);
        }
    }

    void Simulator::DispatchConstraints(
        const Ref<CommandBuffer>& cmd,
        const SSimulationBatch& batch,
        const float deltaSeconds
    ) const
    {
        const auto* runtime = FindParticleStateLayoutRuntime(batch.ParticleStateLayout);
        EE_CORE_ASSERT(runtime, "Aether particle state layout runtime is missing.")
        if (!runtime) return;

        // Each iteration continues from the previous one. The graph orders only the first.
        const SBarrier barrier{
            .Resource = runtime->ParticleStateBuffer.get(),
            .Before = EResourceAccess::ShaderWriteCompute,
            .After = EResourceAccess::ShaderWriteCompute
        };
        auto needsBarrier = false;

        runtime->ConstraintPipeline->Bind(cmd);

        for (const auto& instance : batch.Instances)
        {
            for (const auto& emitter : instance.Proxy->GetCompiledSystem().Emitters)
            {
                if (emitter.ConstraintCount == 0 || emitter.MaxParticles == 0)
                    continue;

                const auto& program = instance.Proxy->GetCompiledSystem().ModuleData;
                const auto& constraints = program.Constraints;

                // A single module can fuse its iterations into one GPU dispatch.
                const uint32_t passes = emitter.ConstraintCount == 1
                    ? 1
                    : emitter.Solver.Iterations;

                for (uint32_t pass = 0; pass < passes; ++pass)
                {
                    for (uint32_t index = 0; index < emitter.ConstraintCount; ++index)
                    {
                        const auto& config = constraints[emitter.ConstraintOffset + index];
                        const SConstraintPushConstants pc{
                            .ParticleOffset = instance.Allocation.Particles.Offset +
                                emitter.LocalParticleOffset,
                            .ParticleCount = emitter.MaxParticles,
                            .MaxPoints = config.MaxPoints,
                            .OrderStep = config.OrderStep,
                            .SegmentLength = config.SegmentLength,
                            .Stiffness = config.Stiffness,
                            .SolverIterations = passes == 1 ? emitter.Solver.Iterations : 1u,
                            .PinFirstParticle = config.PinFirstParticle ? 1u : 0u,
                            .DeltaSeconds = deltaSeconds,
                        };

                        if (needsBarrier)
                            cmd->Barrier(std::span(&barrier, 1));

                        needsBarrier = true;

                        runtime->ConstraintShader->SetPushConstant(
                            cmd,
                            "pc",
                            (void*)&pc,
                            sizeof(pc)
                        );

                        cmd->Dispatch((emitter.MaxParticles + UPDATE_GROUP_SIZE - 1) / UPDATE_GROUP_SIZE);
                    }
                }
            }
        }
    }

    void Simulator::QueueRetirement(SSystemInstanceAllocation allocation)
    {
        const auto frameIndex = m_GraphicsContext->GetFrameIndex();
        m_DeferredRetirements[frameIndex].push_back(std::move(allocation));
    }

    void Simulator::ProcessCompletedRetirements()
    {
        // Update() runs after GraphicsContext::Prepare() waited for this frame slot's fence.
        // All GPU work that used these allocations has therefore completed.
        const auto frameIndex = m_GraphicsContext->GetFrameIndex();
        auto& retirements = m_DeferredRetirements[frameIndex];

        for (const auto& allocation : retirements)
            m_ResourcePool.Release(allocation);

        retirements.clear();
    }

    void Simulator::BarrierSchedulingBuffers(const Ref<CommandBuffer>& cmd) const
    {
        constexpr auto access = EResourceAccess::ShaderWriteCompute;

        const std::array<SBarrier, 6> barriers{{
            { m_EmitterStateBuffer.get(), access, access },
            { m_SpawnRequestBuffer.get(), access, access },
            { m_TriggerEventBuffers[0].get(), access, access },
            { m_TriggerEventBuffers[1].get(), access, access },
            { m_TriggerQueueStateBuffer.get(), access, access },
            { m_SystemSchedulerStateBuffer.get(), access, access }
        }};

        cmd->Barrier(barriers);
    }

    void Simulator::ClearParticleAllocation(const SSystemInstanceAllocation& allocation)
    {
        const auto* layout = m_ParticleStateLayouts.Find(allocation.ParticleStateLayout);
        const auto* runtime = FindParticleStateLayoutRuntime(allocation.ParticleStateLayout);
        if (!layout || !runtime) return;

        runtime->ParticleStateBuffer->Fill(
            0,
            size_t(allocation.Particles.Offset) * layout->ParticleStateStride,
            allocation.Particles.Count * layout->ParticleStateStride
        );
    }

    bool Simulator::SSimulationBatch::HasConstraints() const
    {
        const auto isConstrained = [](const SCompiledEmitter& emitter)
        {
            return emitter.ConstraintCount != 0 && emitter.MaxParticles != 0;
        };

        for (const auto& instance : Instances)
        {
            const auto& emitters = instance.Proxy->GetCompiledSystem().Emitters;
            const auto found = std::ranges::any_of(emitters, isConstrained);
            if (found) return true;
        }

        return false;
    }
}
