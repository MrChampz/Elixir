#include "NedoPanel.h"

#include <Engine/GUI/Button.h>
#include <Engine/GUI/Renderer/RenderBatch.h>
#include <Engine/Graphics/Pipeline/PipelineBuilder.h>
#include <Engine/Input/InputManager.h>
#include <cstdlib>

namespace
{
    constexpr uint32_t ClothSide = 97;
    constexpr uint32_t SurfaceSide = (ClothSide - 1) * 2 + 1;
    /** Displays the isolated cloth render target. */
    class ClothPreview final : public GUI::Widget
    {
      public:
        /**
         * @brief Changes the image displayed by this viewport.
         * @param image Preview render target.
         */
        void SetSource(const Ref<Image>& image)
        {
            m_Image = image;
            MarkRenderDirty();
        }

      protected:
        /**
         * @brief Fills the available viewport area.
         * @param available Available dimensions in logical pixels.
         */
        glm::vec2 ComputeDesiredSize(const glm::vec2& available) override { return available; }
        /**
         * @brief Adds the rendered preview to the UI batch.
         * @param batch Destination UI draw batch.
         * @param zOrder Viewport layer.
         */
        void BuildDrawCommands(GUI::RenderBatch& batch, int zOrder) override
        {
            if (!m_Image)
                return;
            batch.AddImage(m_Image, GetGeometry(), {1, 1, 1, 1}, zOrder);
            batch.Clip(GetGeometry());
        }

      private:
        Ref<Image> m_Image;
    };
}

NedoPanel::NedoPanel(
    GraphicsContext& context,
    ShaderLoader& loader,
    std::filesystem::path weights
)
    : m_Context(context), m_Loader(loader), m_Weights(std::move(weights))
{
    m_Benchmark = std::getenv("ELIXIR_NEDO_BENCHMARK") != nullptr;
    m_Mesh = Nedo::ClothMesh::Grid(ClothSide, 2, 2.2f);
    m_Settings.Substeps = 2;
    m_Settings.Iterations = 2;
    m_Settings.StretchIterations = 32;
    m_Settings.MaximumStretch = 1.05f;
    m_Camera.SetTarget({0, 1.2f, 0});
    m_Camera.SetDistance(4.8f);
    m_Camera.SetOrbitAngles(30, 25);
}

Ref<GUI::Widget> NedoPanel::Build()
{
    auto root = CreateRef<GUI::Canvas>();
    root->SetStyle(EditorStyle::Get().Transparent);
    m_Preview = CreateRef<ClothPreview>();
    root->AddChild(m_Preview).SetAnchors(GUI::SAnchors::StretchAll());
    auto toolbar = CreateRef<GUI::HorizontalBox>();
    toolbar->SetStyle(EditorStyle::Get().Toolbar);
    toolbar->SetPadding({10, 4});
    const auto add = [&](const std::string& text, std::function<void()> action)
    {
        auto button = CreateRef<GUI::Button>();
        button->SetStyle(EditorStyle::Get().PanelHeaderButton);
        button->SetPadding({10, 4});
        auto label = CreateRef<GUI::TextBlock>(text);
        label->SetText(text);
        label->SetFontSize(13);
        button->SetContent(label);
        button->OnClick(std::move(action));
        toolbar->AddChild(button).SetMargin({0, 0, 8, 0});
    };
    add(
        "Pause / Play",
        [this]
        {
            m_Paused = !m_Paused;
        }
    );
    add(
        "Reset cloth",
        [this]
        {
            m_ResetRequested = true;
        }
    );
    add(
        "Wind on / off",
        [this]
        {
            m_Wind = !m_Wind;
        }
    );
    root->AddChild(toolbar).SetPosition({12, 12}).SetSize({400, 40});
    RegisterOverlay(toolbar);
    m_Status = CreateRef<GUI::TextBlock>("");
    constexpr uint32_t triangles = (SurfaceSide - 1) * (SurfaceSide - 1) * 2;
    m_Status->SetText(
        "Tiny-NeDO v3 | " + std::to_string(triangles) +
        " surface triangles | Drag to orbit, wheel to zoom"
    );
    m_Status->SetFontSize(13);
    m_Status->SetVisibility(GUI::EVisibility::HitTestInvisible);
    root->AddChild(m_Status).SetPosition({20, 60}).SetSize({600, 25});
    return root;
}

bool NedoPanel::Initialize(const Ref<Image>& color, const Ref<Image>& depth)
{
    if (!m_Mesh)
        return false;
    m_Solver = Nedo::Solver::Create(m_Context, m_Loader, *m_Mesh, m_Weights);
    if (!m_Solver)
        return false;
    std::vector<uint32_t> indices;
    indices.reserve(size_t(SurfaceSide - 1) * (SurfaceSide - 1) * 6);
    for (uint32_t z = 0; z + 1 < SurfaceSide; ++z)
        for (uint32_t x = 0; x + 1 < SurfaceSide; ++x)
        {
            const auto a = z * SurfaceSide + x, b = a + 1;
            const auto c = a + SurfaceSide, d = c + 1;
            indices.insert(indices.end(), {a, c, b, b, c, d});
        }
    m_SurfaceIndexCount = uint32_t(indices.size());
    m_Indices = IndexBuffer::Create(
        &m_Context,
        indices.size() * sizeof(uint32_t),
        indices.data()
    );
    const auto shader = m_Loader.LoadShader("./Shaders/Nedo", "Cloth");
    if (!shader || !m_Indices || !m_Indices->IsValid())
        return false;
    m_Surface = StorageBuffer::Create(
        &m_Context,
        size_t(SurfaceSide) * SurfaceSide * 2 * sizeof(glm::vec4)
    );
    const auto surfaceShader = m_Loader.LoadShader(
        "./Shaders/Nedo",
        "ClothSurface",
        EShaderStage::Compute
    );
    if (!surfaceShader || !m_Surface || !m_Surface->IsValid())
        return false;
    surfaceShader->BindStorageBuffer("positions", m_Solver->GetPositions());
    surfaceShader->BindStorageBuffer("surface", m_Surface);
    m_SurfacePipeline = ComputePipeline::Create(&m_Context, {.Shader = surfaceShader});
    if (!m_SurfacePipeline)
        return false;
    shader->BindStorageBuffer("surface", m_Surface);
    PipelineBuilder builder;
    builder.SetShader(shader);
    builder.SetInputTopology(EPrimitiveTopology::TriangleList);
    builder.SetPolygonMode(EPolygonMode::Fill);
    builder.SetCullMode(ECullMode::None, EFrontFace::CounterClockwise);
    builder.SetMultisamplingNone();
    builder.DisableBlending();
    builder.SetColorAttachmentFormat(color->GetFormat());
    builder.SetDepthAttachmentFormat(
        static_cast<EDepthStencilImageFormat>(depth->GetFormat())
    );
    auto info = builder.GetCreateInfo();
    info.DepthStencil.DepthTestEnable = true;
    info.DepthStencil.DepthWriteEnable = true;
    info.DepthStencil.DepthCompareOp = ECompareOp::LessOrEqual;
    m_Pipeline = GraphicsPipeline::Create(&m_Context, info);
    return bool(m_Pipeline);
}

void NedoPanel::SetPreviewImage(const Ref<Image>& image)
{
    std::static_pointer_cast<ClothPreview>(m_Preview)->SetSource(image);
}

Extent3D NedoPanel::GetPreviewExtent() const
{
    if (!m_Preview)
        return {960, 540, 1};
    auto size = m_Preview->GetGeometry().Size * m_Context.GetDPIScale();
    const float longestSide = std::max({size.x, size.y, 1.0f});
    size *= std::min(1.0f, 2048.0f / longestSide);
    return {
        uint32_t(std::clamp(size.x, 1.0f, 2048.0f)),
        uint32_t(std::clamp(size.y, 1.0f, 2048.0f)),
        1
    };
}

void NedoPanel::ProcessEvent(Event& event, bool blocked)
{
    if (!m_Active || blocked || !m_Preview)
        return;
    const auto [x, y] = InputManager::GetMousePosition();
    if (m_Preview->GetGeometry().Contains({x, y}))
        m_Camera.ProcessEvent(event);
}

void NedoPanel::Render(Timestep frameTime, const Ref<Image>& color, const Ref<Image>& depth)
{
    if (!m_Active || m_Failed)
        return;
    if (!m_Solver)
    {
        const bool initialized = Initialize(color, depth);
        if (!initialized)
        {
            m_Failed = true;
            m_Status->SetText("Could not initialize NeDO. See the log.");
            return;
        }
    }
    if (m_ResetRequested)
    {
        m_Solver->Reset();
        m_ResetRequested = false;
        m_Accumulator = 0;
    }
    const auto command = m_Context.GetSecondaryCommandBuffer();
    const SRenderingInfo rendering{
        .ColorAttachment = color,
        .DepthStencilAttachment = depth,
        .RenderArea = color->GetExtent()
    };
    command->Begin(rendering);
    m_Settings.Wind.w = m_Wind ? 0.02f : 0;
    if (!m_Paused)
    {
        constexpr float stepSeconds = 1.0f / 60;
        // Bound catch-up work so one delayed frame cannot lock presentation at 30 Hz.
        m_Accumulator = std::min(m_Accumulator + frameTime.GetSeconds(), 0.05f);
        if (m_Accumulator >= stepSeconds)
        {
            if (!m_Solver->RecordStep(command, stepSeconds, m_Settings))
            {
                m_Failed = true;
                command->End();
                return;
            }
            m_Accumulator = std::min(m_Accumulator - stepSeconds, stepSeconds);
            if (m_Benchmark)
                ++m_BenchmarkSteps;
        }
    }
    m_Camera.GetPerspectiveCamera().SetAspectRatio(
        float(color->GetExtent().Width) / color->GetExtent().Height
    );
    struct SViewParameters
    {
        glm::mat4 ViewProjection;
        glm::vec4 Sphere;
        glm::vec4 Options;
    };
    SViewParameters parameters{
        m_Camera.GetCamera().GetViewProjectionMatrix(),
        m_Settings.Sphere,
        {m_Settings.Floor, 0, float(ClothSide), float(SurfaceSide)}
    };
    m_Solver->GetPositions()
        ->Barrier(command, EPipelineStage::ComputeShader, EPipelineAccess::ShaderRead);
    m_Surface->Barrier(command, EPipelineStage::ComputeShader, EPipelineAccess::ShaderWrite);
    m_SurfacePipeline->Bind(command);
    glm::uvec4 dimensions{ClothSide, SurfaceSide, 0, 0};
    m_SurfacePipeline->GetShader()->SetPushConstant(
        command,
        "surfaceParameters",
        &dimensions,
        sizeof(dimensions)
    );
    command->Dispatch((SurfaceSide * SurfaceSide + 63) / 64);
    m_Surface->Barrier(command, EPipelineStage::VertexShader, EPipelineAccess::ShaderRead);
    color->Barrier(command.get());
    depth->Barrier(command.get());
    command->BeginRendering(rendering);
    command->SetViewports(
        {{.Width = float(color->GetExtent().Width),
          .Height = float(color->GetExtent().Height),
          .MinDepth = 0,
          .MaxDepth = 1}}
    );
    command->SetScissors({{{0, 0}, {color->GetExtent().Width, color->GetExtent().Height}}});
    m_Pipeline->Bind(command);
    const auto shader = m_Pipeline->GetShader();
    shader->SetPushConstant(command, "pc", &parameters, sizeof(parameters));
    command->BindIndexBuffer(m_Indices.get());
    command->DrawIndexed(m_SurfaceIndexCount);
    parameters.Options.y = 1;
    shader->SetPushConstant(command, "pc", &parameters, sizeof(parameters));
    command->Draw(32 * 16 * 6);
    parameters.Options.y = 2;
    shader->SetPushConstant(command, "pc", &parameters, sizeof(parameters));
    command->Draw(6);
    command->EndRendering();
    command->End();
    m_Context.EnqueueSecondaryCommandBuffer(command);
    if (m_Benchmark)
    {
        const auto now = std::chrono::steady_clock::now();
        if (m_PreviousFrame.time_since_epoch().count() == 0)
        {
            m_BenchmarkStart = now;
            m_BenchmarkSteps = 0;
        }
        else
            m_FrameMilliseconds.push_back(
                std::chrono::duration<double, std::milli>(now - m_PreviousFrame).count()
            );
        m_PreviousFrame = now;
        const double seconds = std::chrono::duration<double>(now - m_BenchmarkStart).count();
        if (seconds >= 5 && !m_FrameMilliseconds.empty())
        {
            std::sort(m_FrameMilliseconds.begin(), m_FrameMilliseconds.end());
            const auto count = m_FrameMilliseconds.size();
            EE_CORE_INFO(
                "NeDO frame benchmark: {:.1f} FPS, p50 {:.2f} ms, p95 {:.2f} ms, "
                "{:.1f} simulation steps/s ({} vertices).",
                count / seconds,
                m_FrameMilliseconds[count / 2],
                m_FrameMilliseconds[count * 95 / 100],
                m_BenchmarkSteps / seconds,
                m_Mesh->GetPositions().size()
            );
            m_FrameMilliseconds.clear();
            m_BenchmarkStart = now;
            m_BenchmarkSteps = 0;
        }
    }
}
