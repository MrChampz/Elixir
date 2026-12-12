#pragma once

#include "../UI/EditorPanel.h"
#include <Engine/Nedo/ExampleSolver.h>
#include <Engine/Nedo/SmokeSolver.h>
#include <Engine/Camera/ArcBallCameraController.h>
#include <atomic>
#include <mutex>
#include <chrono>

/** Hosts the complete tinyNeDO example catalog and its interactive preview. */
class NedoExamplesPanel final : public EditorPanel
{
  public:
    /**
     * @brief Prepares a lazily loaded examples playground.
     * @param context Graphics context that outlives the panel.
     * @param loader Shader loader belonging to the context.
     * @param assets Directory containing the NeDO weights and Examples folder.
     * @param initial Initial preset identifier, or empty for sphere3.
     */
    NedoExamplesPanel(
        GraphicsContext& context,
        ShaderLoader& loader,
        std::filesystem::path assets,
        const std::string& initial
    );
    /** @brief Returns the title shown in the Editor. */
    const char* GetName() const override { return "NeDO Examples"; }
    /** @brief Builds the viewport and preset controls. */
    Ref<GUI::Widget> Build() override;
    /**
     * @brief Updates panel activation.
     * @param active Whether the tab is selected.
     */
    void OnActivated(bool active) override { m_Active = active; }
    /**
     * @brief Updates status text on the UI thread.
     * @param frameTime Elapsed application time.
     */
    void OnUpdate(Timestep frameTime) override;
    /**
     * @brief Advances and renders the selected example on the rendering thread.
     * @param frameTime Elapsed frame time.
     * @param color HDR preview target.
     * @param depth Preview depth target.
     */
    void Render(Timestep frameTime, const Ref<Image>& color, const Ref<Image>& depth);
    /**
     * @brief Assigns the tone-mapped viewport image.
     * @param image Display image.
     */
    void SetPreviewImage(const Ref<Image>& image);
    /** @brief Returns the desired preview size in physical pixels. */
    Extent3D GetPreviewExtent() const;
    /** @brief Reports whether the tab is selected. */
    bool IsActive() const { return m_Active; }
    /**
     * @brief Routes viewport orbit and pinch-pull gestures.
     * @param event Input event.
     * @param blocked Whether Editor menus capture input.
     */
    void ProcessEvent(Event& event, bool blocked);

  private:
    /**
     * @brief Loads one preset and its rendering pipeline.
     * @param index Catalog index.
     * @param color Color format source.
     * @param depth Depth format source.
     */
    bool Load(uint32_t index, const Ref<Image>& color, const Ref<Image>& depth);
    GraphicsContext& m_Context;
    ShaderLoader& m_Loader;
    std::filesystem::path m_Assets;
    Scope<Nedo::ExampleSolver> m_Solver;
    Scope<Nedo::SmokeSolver> m_Smoke;
    Ref<GraphicsPipeline> m_Pipeline;
    Ref<GUI::Widget> m_Preview;
    Ref<GUI::TextBlock> m_Status;
    std::vector<Ref<GUI::Widget>> m_Controls;
    ArcBallCameraController m_Camera{55, 1};
    std::atomic<uint32_t> m_Requested{0}, m_Loaded{UINT32_MAX}, m_Vertices{0};
    std::atomic<bool> m_Active{false}, m_Paused{false}, m_Wind{true}, m_Reset{false};
    std::atomic<bool> m_Failed{false};
    /** Protects camera state and the queued ray shared by UI and rendering threads. */
    mutable std::mutex m_ViewMutex;
    bool m_Pulling = false, m_PickRequested = false;
    glm::vec3 m_RayOrigin{}, m_RayDirection{0, 0, -1};
    uint32_t m_PulledVertex = UINT32_MAX;
    float m_PullDistance = 0, m_Accumulator = 0;
    bool m_Benchmark = false, m_Sweep = false;
    uint32_t m_FrameCount = 0, m_StepCount = 0;
    std::atomic<uint32_t> m_FPS{0}, m_Tool{0};
    glm::vec2 m_PointerUV{};
    glm::vec3 m_PreviousDrag{}, m_DragVelocity{};
    bool m_ColliderDrag = false, m_SmokeObstacleDrag = false;
    Nedo::EExampleCollider m_Collider = Nedo::EExampleCollider::Sphere;
    std::chrono::steady_clock::time_point m_PreviousFrame{}, m_MeasurementStart{};
    std::vector<double> m_FrameTimes;
};
