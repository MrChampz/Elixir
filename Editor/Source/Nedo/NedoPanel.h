#pragma once

#include "../UI/EditorPanel.h"
#include <Engine/Nedo/Solver.h>
#include <Engine/Camera/ArcBallCameraController.h>
#include <chrono>

/** Hosts a GPU cloth simulation with a preview, camera, pause, reset, and wind controls. */
class NedoPanel final : public EditorPanel
{
  public:
    /**
     * @brief Prepares an independent cloth playground.
     * @param context Graphics context that outlives this panel.
     * @param loader Shader loader belonging to the same context.
     * @param weights Path to the bundled Tiny-NeDO v3 checkpoint.
     */
    NedoPanel(GraphicsContext& context, ShaderLoader& loader, std::filesystem::path weights);
    /** @brief Returns the title displayed in the Editor. */
    const char* GetName() const override { return "NeDO Cloth"; }
    /** @brief Builds the viewport and playback controls. */
    Ref<GUI::Widget> Build() override;
    /**
     * @brief Updates the panel activation state.
     * @param active Whether the panel is selected.
     */
    void OnActivated(bool active) override { m_Active = active; }
    /**
     * @brief Advances cloth and draws the preview on the rendering thread.
     * @param frameTime Elapsed frame time for the fixed-step accumulator.
     * @param color HDR preview target.
     * @param depth Preview depth target.
     */
    void Render(Timestep frameTime, const Ref<Image>& color, const Ref<Image>& depth);
    /**
     * @brief Assigns the tone-mapped image displayed by the viewport.
     * @param image Preview display target.
     */
    void SetPreviewImage(const Ref<Image>& image);
    /** @brief Returns the desired viewport dimensions in physical pixels. */
    Extent3D GetPreviewExtent() const;
    /** @brief Reports whether this panel is selected. */
    bool IsActive() const { return m_Active; }
    /**
     * @brief Routes camera gestures within the viewport.
     * @param event Input event.
     * @param blocked Whether menus or other Editor controls capture input.
     */
    void ProcessEvent(Event& event, bool blocked);

  private:
    /**
     * @brief Initializes the solver and drawing resources.
     * @param color Preview color format source.
     * @param depth Preview depth format source.
     */
    bool Initialize(const Ref<Image>& color, const Ref<Image>& depth);
    GraphicsContext& m_Context;
    ShaderLoader& m_Loader;
    std::filesystem::path m_Weights;
    std::optional<Nedo::ClothMesh> m_Mesh;
    Scope<Nedo::Solver> m_Solver;
    Ref<GraphicsPipeline> m_Pipeline;
    Ref<ComputePipeline> m_SurfacePipeline;
    /** Interleaved position and normal float4 values for the render-only grid. */
    Ref<StorageBuffer> m_Surface;
    Ref<IndexBuffer> m_Indices;
    uint32_t m_SurfaceIndexCount = 0;
    Ref<GUI::Widget> m_Preview;
    Ref<GUI::TextBlock> m_Status;
    ArcBallCameraController m_Camera{55, 1};
    Nedo::SSettings m_Settings;
    float m_Accumulator = 0;
    bool m_Active = false;
    bool m_Paused = false;
    bool m_ResetRequested = false;
    bool m_Wind = true;
    bool m_Failed = false;
    /** Optional frame measurements enabled by ELIXIR_NEDO_BENCHMARK. */
    bool m_Benchmark = false;
    uint32_t m_BenchmarkSteps = 0;
    std::chrono::steady_clock::time_point m_BenchmarkStart{}, m_PreviousFrame{};
    std::vector<double> m_FrameMilliseconds;
};
