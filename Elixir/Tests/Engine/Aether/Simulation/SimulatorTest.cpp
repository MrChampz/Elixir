#include <gtest/gtest.h>

#include <concepts>
#include <type_traits>
#include <utility>

#include <Engine/Aether/Rendering/FrameSubmission.h>
#include <Engine/Aether/Manager.h>
#include <Engine/Aether/Simulation/Simulator.h>
#include <Engine/Aether/Core/Operation.h>
#include <Engine/Renderer/RenderGraph/RenderGraphBuilder.h>

namespace Elixir::Materials { class MaterialSystem; }

using namespace Elixir;
using namespace Elixir::Aether::Core;
using namespace Elixir::Aether::Rendering;
using namespace Elixir::Aether::Simulation;

using TSimulatorResult = decltype(
    std::declval<Simulator&>().AddPasses(
        std::declval<Elixir::Renderer::RenderGraphBuilder&>(),
        std::declval<const FrameSubmission&>()
    )
);

static_assert(std::same_as<TSimulatorResult, Ref<const RenderFrame>>);
static_assert(std::is_constructible_v<
    Simulator,
    const GraphicsContext*,
    const ShaderLoader*,
    const SResourcePoolLimits&
>);
static_assert(!std::is_constructible_v<
    Simulator,
    const GraphicsContext*,
    Materials::MaterialSystem&
>);

TEST(SimulatorTest, MetricsContainOnlySimulationResults)
{
    const SSimulationMetrics metrics{
        .SubmissionSerial = 12u,
        .SubmittedSystemInstanceCount = 3u,
        .SimulationBatchCount = 2u,
    };

    EXPECT_EQ(metrics.SubmissionSerial, 12u);
    EXPECT_EQ(metrics.SubmittedSystemInstanceCount, 3u);
    EXPECT_EQ(metrics.SimulationBatchCount, 2u);
}

namespace
{
    template <typename T>
    concept HasReplay = requires(
        T& manager,
        Elixir::Renderer::RenderGraphBuilder& graphBuilder,
        const Elixir::Renderer::SSceneView& view
    )
    {
        manager.Replay(graphBuilder, view, 1.0f);
    };

    template <typename T>
    concept HasSimulatorReplay = requires(
        T& simulator,
        Elixir::Renderer::RenderGraphBuilder& graphBuilder,
        const FrameSubmission& submission
    )
    {
        simulator.Replay(graphBuilder, submission, 1.0f);
    };

    template <typename T>
    concept HasPublicStepPasses = requires(
        T& manager,
        Elixir::Renderer::RenderGraphBuilder& graphBuilder,
        const Elixir::Renderer::SSceneView& view
    )
    {
        manager.AddStepPasses(graphBuilder, view, std::span<const float>{}, 0.0f);
    };

    class ExtendedManager final : public Aether::Manager
    {
    public:
        using Manager::AddStepPasses;
    };
}

static_assert(!std::is_final_v<Aether::Manager>);
static_assert(std::has_virtual_destructor_v<Aether::Manager>);
static_assert(!HasReplay<Aether::Manager>);
static_assert(!HasSimulatorReplay<Simulator>);
static_assert(!HasPublicStepPasses<Aether::Manager>);
static_assert(HasPublicStepPasses<ExtendedManager>);

TEST(ManagerTest, ProtectedSimulationExtensionLinksOutsideTheEngine)
{
    // Referencing the protected method checks its DLL export when tests link on Windows.
    const auto addStepPasses = &ExtendedManager::AddStepPasses;
    EXPECT_NE(addStepPasses, nullptr);
}
