#pragma once

#include <Engine/Graphics/GraphicsContext.h>

namespace Elixir
{
    /** @brief Provides a graphics context that needs no GPU and runs render tasks at once. */
    class TestGraphicsContext : public GraphicsContext
    {
    public:
        TestGraphicsContext() : GraphicsContext(EGraphicsAPI::Vulkan, nullptr) {}

        void Init() override {}
        void Shutdown() override {}
        void ProcessEvent(Event&) override {}
        void RenderFrame(std::function<void()>) override {}
        void DrainRenderQueue() override {}
        bool EnqueueRenderTask(std::function<void()> task) const override
        {
            task();
            return true;
        }
        bool RunRenderTaskAndWait(std::function<void()> task) const override
        {
            task();
            return true;
        }
        bool Upload(std::function<void(const Ref<CommandBuffer>&)>) const override
        {
            return false;
        }
        SSyncPoint Upload(const SBufferUpload&) const override { return {}; }
        SSyncPoint Upload(const SBufferFill&) const override { return {}; }
        SSyncPoint Upload(const SImageUpload&) const override { return {}; }
        bool IsComplete(SSyncPoint) const override { return false; }
        bool Wait(SSyncPoint) const override { return false; }
        bool IsRenderThread() const override { return true; }
        bool IsFrameRecording() const override { return false; }
        void WaitForSubmittedFrames() const override {}
        void SetClearColor(const glm::vec4&) override {}
        void Resize(Extent2D) override {}
        Ref<CommandBuffer> GetSecondaryCommandBuffer(std::string_view) const override
        {
            return nullptr;
        }
        void EnqueueSecondaryCommandBuffer(const Ref<CommandBuffer>&) const override {}
        void ExecuteSecondaryCommandBuffers() const override {}
        Ref<CommandBuffer> GetFrameCommandBuffer() const override { return nullptr; }
        Extent3D GetSwapchainExtent() const override { return {}; }
        uint64_t GetMaxStorageBufferRange() const override { return 0; }
        glm::uvec3 GetMaxComputeWorkGroupCount() const override { return {0, 0, 0}; }

    private:
        void ClearImage(const Ref<Image>&) override {}
        void CreateRenderTargets() override {}
    };
}
