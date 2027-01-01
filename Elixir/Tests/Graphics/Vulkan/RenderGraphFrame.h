#pragma once

#include <gtest/gtest.h>

#include <Engine/Graphics/CommandBuffer.h>
#include <Engine/Renderer/Pools/ResourcePools.h>
#include <Engine/Renderer/RenderGraph/RenderGraphBuilder.h>
#include <Graphics/Vulkan/VulkanGraphicsContext.h>

/**
 * @brief Builds and records one render graph, as the application does in every frame.
 * @param context Graphics context that is recording a frame.
 * @param output Image that the graph must produce.
 * @param addPasses Callback that adds the passes of the frame. It receives the handle of output.
 */
inline void RecordRenderGraph(
    const Elixir::Vulkan::VulkanGraphicsContext* context,
    const Elixir::Ref<Elixir::Image>& output,
    const std::function<void(
        Elixir::Renderer::RenderGraphBuilder&,
        Elixir::Renderer::SRGImageHandle
    )>& addPasses
)
{
    Elixir::Renderer::ResourcePools::BeginFrame();

    Elixir::Renderer::RenderGraphBuilder graphBuilder(*context);
    const auto handle = graphBuilder.RegisterExternalImage("Test Output", output);
    addPasses(graphBuilder, handle);
    graphBuilder.MarkOutput(handle);

    const auto graph = std::move(graphBuilder).Build();
    ASSERT_TRUE(graph);

    const auto cmd = context->GetFrameCommandBuffer();
    ASSERT_TRUE(cmd);
    graph->Execute(cmd);
}
