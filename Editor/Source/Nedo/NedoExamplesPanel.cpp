#include "NedoExamplesPanel.h"
#include <Engine/GUI/Button.h>
#include <Engine/GUI/Renderer/RenderBatch.h>
#include <Engine/Graphics/Pipeline/PipelineBuilder.h>
#include <Engine/Input/InputManager.h>
#include <glm/gtc/matrix_transform.hpp>
#include <cstdlib>

namespace
{
    /** Displays the isolated examples render target. */
    class ExamplesPreview final : public GUI::Widget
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

NedoExamplesPanel::NedoExamplesPanel(
    GraphicsContext& context,
    ShaderLoader& loader,
    std::filesystem::path assets,
    const std::string& initial
)
    : m_Context(context), m_Loader(loader), m_Assets(std::move(assets))
{
    m_Benchmark = std::getenv("ELIXIR_NEDO_BENCHMARK") != nullptr;
    m_Sweep = std::getenv("ELIXIR_NEDO_EXAMPLE_SWEEP") != nullptr;
    const auto catalog = Nedo::GetExampleCatalog();
    for (uint32_t i = 0; i < catalog.size(); ++i)
        if (initial == catalog[i].Id)
            m_Requested = i;
    m_Camera.SetTarget({0, .34f, 0});
    m_Camera.SetDistance(1.65f);
    m_Camera.SetOrbitAngles(35.5f, 24);
    m_Camera.SetZoomSensitivity(.12f);
}

Ref<GUI::Widget> NedoExamplesPanel::Build()
{
    auto root = CreateRef<GUI::Canvas>();
    root->SetStyle(EditorStyle::Get().Transparent);
    m_Preview = CreateRef<ExamplesPreview>();
    root->AddChild(m_Preview).SetAnchors(GUI::SAnchors::StretchAll());
    auto selector = CreateRef<GUI::VerticalBox>();
    selector->SetStyle(EditorStyle::Get().Toolbar);
    selector->SetPadding({6, 6});
    const auto add =
        [](const auto& parent, const std::string& text, std::function<void()> action)
    {
        auto button = CreateRef<GUI::Button>();
        button->SetStyle(EditorStyle::Get().PanelHeaderButton);
        button->SetPadding({8, 5});
        auto label = CreateRef<GUI::TextBlock>(text);
        label->SetText(text);
        label->SetFontSize(13);
        button->SetContent(label);
        button->OnClick(std::move(action));
        parent->AddChild(button);
    };
    const auto catalog = Nedo::GetExampleCatalog();
    for (uint32_t i = 0; i < catalog.size(); ++i)
        add(selector,
            catalog[i].Title,
            [this, i]
            {
                m_Requested = i;
            });
    root->AddChild(selector).SetPosition({12, 12}).SetSize({190, 530});
    m_Controls.push_back(selector);
    RegisterOverlay(selector);
    auto toolbar = CreateRef<GUI::HorizontalBox>();
    toolbar->SetStyle(EditorStyle::Get().Toolbar);
    toolbar->SetPadding({6, 4});
    add(toolbar,
        "Pause / Play",
        [this]
        {
            m_Paused = !m_Paused;
        });
    add(toolbar,
        "Reset",
        [this]
        {
            m_Reset = true;
        });
    add(toolbar,
        "Wind",
        [this]
        {
            m_Wind = !m_Wind;
        });
    add(toolbar,
        "Change tool",
        [this]
        {
            m_Tool = (m_Tool + 1) % 3;
        });
    root->AddChild(toolbar).SetPosition({214, 12}).SetSize({420, 38});
    m_Controls.push_back(toolbar);
    RegisterOverlay(toolbar);
    m_Status = CreateRef<GUI::TextBlock>("");
    m_Status->SetFontSize(13);
    m_Status->SetVisibility(GUI::EVisibility::HitTestInvisible);
    root->AddChild(m_Status).SetPosition({220, 58}).SetSize({850, 28});
    return root;
}

void NedoExamplesPanel::OnUpdate(Timestep)
{
    const auto catalog = Nedo::GetExampleCatalog();
    const auto index = m_Requested.load();
    std::string status = catalog[index].Title;
    if (m_Failed)
        status += " | Could not load; see log";
    else if (m_Loaded != index)
        status += " | Loading...";
    else
        status += " | " + std::to_string(m_Vertices.load()) +
            (catalog[index].Fluid ? " cells" : " vertices");
    const auto fps = m_FPS.load();
    status += fps == 0 ? " | Measuring FPS" : " | " + std::to_string(fps) + " FPS";
    status += m_Paused ? " | Paused" : " | Playing";
    status += m_Wind ? " | Wind on" : " | Wind off";
    status += catalog[index].Fluid ? " | Shift + drag: inject smoke" : " | Shift + drag: pull";
    static const char* tools[]{"Orbit", "Pull / Smoke", "Drag collider"};
    status += " | Tool: " + std::string(tools[m_Tool]);
    m_Status->SetText(status);
}

void NedoExamplesPanel::SetPreviewImage(const Ref<Image>& image)
{
    std::static_pointer_cast<ExamplesPreview>(m_Preview)->SetSource(image);
}

Extent3D NedoExamplesPanel::GetPreviewExtent() const
{
    if (!m_Preview)
        return {960, 540, 1};
    auto size = m_Preview->GetGeometry().Size * m_Context.GetDPIScale();
    // Volume ray marching needs fewer screen samples than the surrounding Editor UI.
    const float limit = Nedo::GetExampleCatalog()[m_Requested].Volume ? 1536.0f : 2048.0f;
    size *= std::min(1.0f, limit / std::max({size.x, size.y, 1.0f}));
    return {uint32_t(std::max(size.x, 1.0f)), uint32_t(std::max(size.y, 1.0f)), 1};
}

void NedoExamplesPanel::ProcessEvent(Event& event, bool blocked)
{
    if (!m_Active || !m_Preview)
        return;
    std::scoped_lock lock(m_ViewMutex);
    if (event.GetEventType() == EventType::MouseButtonReleased)
        m_Camera.ProcessEvent(event);
    const auto [x, y] = InputManager::GetMousePosition();
    const auto geometry = m_Preview->GetGeometry();
    bool overControl = blocked;
    for (const auto& control : m_Controls)
        overControl |= control->GetGeometry().Contains({x, y});
    const bool down = InputManager::IsMouseButtonPressed(0);
    // GLFW key codes are shared by the engine's input backends.
    const bool shift = InputManager::IsKeyPressed(340) || InputManager::IsKeyPressed(344);
    if (m_Pulling && !down)
        m_Pulling = false;
    m_PointerUV = (glm::vec2(x, y) - geometry.Position) / geometry.Size;
    if (!overControl && geometry.Contains({x, y}) && down && (shift || m_Tool != 0))
    {
        if (!m_Pulling)
            m_PickRequested = true;
        m_Pulling = true;
        const auto inv = glm::inverse(m_Camera.GetCamera().GetViewProjectionMatrix());
        const glm::vec2 uv = (glm::vec2(x, y) - geometry.Position) / geometry.Size;
        auto nearPoint = inv * glm::vec4(uv * 2.0f - 1.0f, 0, 1);
        auto farPoint = inv * glm::vec4(uv * 2.0f - 1.0f, 1, 1);
        nearPoint /= nearPoint.w;
        farPoint /= farPoint.w;
        m_RayOrigin = glm::vec3(nearPoint);
        m_RayDirection = glm::normalize(glm::vec3(farPoint - nearPoint));
        event.Handled = true;
    }
    else if (!overControl && geometry.Contains({x, y}) && !m_Pulling)
        m_Camera.ProcessEvent(event);
}

bool NedoExamplesPanel::Load(uint32_t index, const Ref<Image>& color, const Ref<Image>& depth)
{
    m_Solver.reset();
    m_Smoke.reset();
    m_Pipeline.reset();
    const auto preset = Nedo::GetExampleCatalog()[index];
    Ref<Shader> shader;
    if (preset.Fluid)
    {
        m_Smoke = Nedo::SmokeSolver::Create(
            m_Context,
            m_Loader,
            preset.Volume,
            m_Assets / "tiny_nedo_v3_smoke_joint_w32.f32.bin"
        );
        if (!m_Smoke)
            return false;
        shader = m_Loader.LoadShader("./Shaders/Nedo/Examples", "SmokeView");
        if (!shader)
            return false;
        shader->BindStorageBuffer("fields", m_Smoke->GetFields());
        shader->BindStorageBuffer("velocity", m_Smoke->GetVelocity());
    }
    else
    {
        m_Solver = Nedo::ExampleSolver::Create(
            m_Context,
            m_Loader,
            m_Assets / "Examples" / (std::string(preset.Id) + ".nedoscene"),
            m_Assets / "tiny_nedo_v3_w32.f32.bin"
        );
        if (!m_Solver)
            return false;
        shader = m_Loader.LoadShader("./Shaders/Nedo/Examples", "Example");
        if (!shader)
            return false;
        const auto& surface = m_Solver->GetSurface();
        shader->BindStorageBuffer("triangles", surface.TriangleVertices);
        shader->BindStorageBuffer("positions", surface.Positions);
        shader->BindStorageBuffer("normals", surface.Normals);
        shader->BindStorageBuffer("colors", surface.Colors);
        shader->BindStorageBuffer("faceAreas", surface.FaceAreas);
        shader->BindStorageBuffer("bodies", surface.RigidBodies);
        shader->BindStorageBuffer("obstacle", surface.ObstacleVertices);
    }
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
    const auto dims = m_Smoke ? m_Smoke->GetDimensions() : glm::uvec3(1);
    m_Vertices = m_Smoke ? dims.x * dims.y * dims.z : m_Solver->GetAsset().GetVertexCount();
    m_FrameCount = m_StepCount = 0;
    m_FPS = 0;
    m_PreviousFrame = m_MeasurementStart = std::chrono::steady_clock::now();
    m_FrameTimes.clear();
    m_Accumulator = 0;
    m_PulledVertex = UINT32_MAX;
    std::scoped_lock lock(m_ViewMutex);
    m_Pulling = m_PickRequested = m_ColliderDrag = m_SmokeObstacleDrag = false;
    m_Camera.SetTarget({0, .34f, 0});
    m_Camera.SetDistance(1.65f);
    if (preset.Fluid)
    {
        m_Camera.SetTarget({0, .5f, 0});
        m_Camera.SetDistance(2.2f);
    }
    if (std::string_view(preset.Id) == "stress")
        m_Camera.SetDistance(1.95f);
    if (std::string_view(preset.Id) == "jelly")
        m_Camera.SetDistance(1.75f);
    if (std::string_view(preset.Id) == "trampoline" ||
        std::string_view(preset.Id) == "hammock2way")
        m_Camera.SetDistance(1.85f);
    if (std::string_view(preset.Id) == "hair_rods")
        m_Camera.SetDistance(1.15f);
    if (std::string_view(preset.Id) == "curtain")
    {
        m_Camera.SetTarget({0, .7f, 0});
        m_Camera.SetDistance(2.35f);
    }
    if (std::string_view(preset.Id) == "cape")
    {
        m_Camera.SetTarget({0, .6f, 0});
        m_Camera.SetDistance(1.95f);
    }
    if (std::string_view(preset.Id) == "rl_fold")
    {
        m_Camera.SetTarget({0, .08f, 0});
        m_Camera.SetDistance(1.35f);
    }
    return bool(m_Pipeline);
}

void NedoExamplesPanel::Render(
    Timestep frameTime,
    const Ref<Image>& color,
    const Ref<Image>& depth
)
{
    if (!m_Active)
        return;
    const auto requested = m_Requested.load();
    if (m_Loaded != requested)
    {
        m_Failed = !Load(requested, color, depth);
        m_Loaded = requested;
    }
    if (m_Failed || (!m_Solver && !m_Smoke))
        return;
    const auto now = std::chrono::steady_clock::now();
    if (m_FrameCount > 0)
        m_FrameTimes.push_back(
            std::chrono::duration<double, std::milli>(now - m_PreviousFrame).count()
        );
    m_PreviousFrame = now;
    ++m_FrameCount;
    if (m_FrameCount >= 180)
    {
        const double seconds = std::chrono::duration<double>(now - m_MeasurementStart).count();
        m_FPS = uint32_t(std::round((m_FrameCount - 1) / std::max(seconds, .001)));
        if (m_Benchmark && !m_FrameTimes.empty())
        {
            std::sort(m_FrameTimes.begin(), m_FrameTimes.end());
            EE_CORE_INFO(
                "NeDO example {}: {} FPS, p50 {:.2f} ms, p95 {:.2f} ms, {:.1f} steps/s.",
                Nedo::GetExampleCatalog()[requested].Id,
                m_FPS.load(),
                m_FrameTimes[m_FrameTimes.size() / 2],
                m_FrameTimes[m_FrameTimes.size() * 95 / 100],
                m_StepCount / std::max(seconds, .001)
            );
        }
        if (m_Sweep)
        {
            if (requested + 1 < Nedo::GetExampleCatalog().size())
                m_Requested = requested + 1;
            else
                m_Sweep = false;
        }
        m_FrameCount = m_StepCount = 0;
        m_FrameTimes.clear();
        m_MeasurementStart = now;
    }
    glm::mat4 view;
    glm::vec3 camera, target;
    {
        std::scoped_lock lock(m_ViewMutex);
        m_Camera.GetPerspectiveCamera().SetAspectRatio(
            float(color->GetExtent().Width) / color->GetExtent().Height
        );
        view = m_Camera.GetCamera().GetViewProjectionMatrix();
        camera = m_Camera.GetCamera().GetPosition();
        target = m_Camera.GetTarget();
        if (m_PickRequested && m_Solver)
        {
            m_ColliderDrag = false;
            m_PulledVertex = UINT32_MAX;
            if (m_Tool == 2)
            {
                const auto& frame = m_Solver->GetFrame();
                for (uint32_t i = 0; i < 2; ++i)
                {
                    const auto center =
                        i == 0 ? glm::vec3(frame.Sphere) : glm::vec3(frame.Box);
                    const float radius = i == 0 ? frame.Sphere.w : glm::length(frame.BoxHalf);
                    if ((i == 0 && radius <= 0) || (i == 1 && frame.Box.w <= 0))
                        continue;
                    const auto delta = center - m_RayOrigin;
                    const float distance = glm::dot(delta, m_RayDirection);
                    if (distance > 0 &&
                        glm::length(delta - distance * m_RayDirection) < radius * 1.45f)
                    {
                        m_ColliderDrag = true;
                        m_Collider = i == 0 ? Nedo::EExampleCollider::Sphere
                                            : Nedo::EExampleCollider::Box;
                        m_PullDistance = distance;
                        m_PreviousDrag = center;
                        m_DragVelocity = {};
                        break;
                    }
                }
            }
            else
            {
                const auto pick = m_Solver->Pick(m_RayOrigin, m_RayDirection);
                m_PulledVertex = pick ? pick->Vertex : UINT32_MAX;
                m_PullDistance = pick ? pick->Distance : 0;
            }
            m_PickRequested = false;
        }
        if (m_ColliderDrag && m_Solver)
        {
            const auto position = m_RayOrigin + m_RayDirection * m_PullDistance;
            if (m_Pulling)
                m_DragVelocity = glm::clamp(
                    (position - m_PreviousDrag) * 42.0f,
                    glm::vec3(-3.5f),
                    glm::vec3(3.5f)
                );
            m_Solver->SetCollider(m_Collider, position, m_DragVelocity, m_Pulling);
            m_PreviousDrag = position;
            if (!m_Pulling)
                m_ColliderDrag = false;
        }
        if (!m_Pulling)
            m_PulledVertex = UINT32_MAX;
        if (m_Solver)
            m_Solver->SetPull(m_PulledVertex, m_RayOrigin + m_RayDirection * m_PullDistance);
        if (m_Smoke)
        {
            glm::vec3 position(.5f);
            const auto planeNormal = glm::normalize(camera - glm::vec3(0, .5f, 0));
            const float denominator = glm::dot(m_RayDirection, planeNormal);
            if (std::abs(denominator) > 1e-5f)
            {
                const float t =
                    glm::dot(glm::vec3(0, .5f, 0) - m_RayOrigin, planeNormal) / denominator;
                position = m_RayOrigin + m_RayDirection * t + glm::vec3(.5f, 0, .5f);
            }
            if (m_Smoke->GetDimensions().z == 1)
            {
                const float aspect =
                    float(color->GetExtent().Width) / color->GetExtent().Height;
                position = {
                    ((m_PointerUV.x * 2 - 1) * aspect / .88f) * .5f + .5f,
                    ((1 - m_PointerUV.y * 2) / .88f) * .5f + .5f,
                    .5f
                };
            }
            if (m_PickRequested)
            {
                m_SmokeObstacleDrag = m_Tool == 2;
                m_PreviousDrag = position;
            }
            const float scale = m_Smoke->GetDimensions().z > 1 ? 28.0f : 55.0f;
            const auto impulse = glm::clamp(
                (position - m_PreviousDrag) * scale + glm::vec3(0, .25f, 0),
                glm::vec3(-3),
                glm::vec3(3)
            );
            if (m_Pulling && m_SmokeObstacleDrag)
                m_Smoke->SetObstacle(position);
            m_Smoke->SetBrush(position, impulse, m_Pulling && !m_SmokeObstacleDrag);
            m_PreviousDrag = position;
            m_PickRequested = false;
        }
    }
    const auto command = m_Context.GetSecondaryCommandBuffer();
    const SRenderingInfo rendering{
        .ColorAttachment = color,
        .DepthStencilAttachment = depth,
        .RenderArea = color->GetExtent()
    };
    command->Begin(rendering);
    if (m_Reset.exchange(false))
    {
        std::scoped_lock lock(m_ViewMutex);
        m_Pulling = m_PickRequested = m_ColliderDrag = m_SmokeObstacleDrag = false;
        m_PulledVertex = UINT32_MAX;
        if (m_Solver)
            m_Solver->RecordReset(command);
        if (m_Smoke)
            m_Smoke->RecordReset(command);
        m_Accumulator = 0;
    }
    constexpr float dt = 1.0f / 60;
    if (!m_Paused)
    {
        m_Accumulator = std::min(m_Accumulator + frameTime.GetSeconds(), .05f);
        if (m_Accumulator >= dt)
        {
            bool stepped = false;
            if (m_Smoke)
            {
                const uint32_t iterations = m_Smoke->GetDimensions().z > 1 ? 4 : 6;
                stepped = m_Smoke->RecordStep(command, m_Wind ? .3f : 0, iterations);
            }
            else
                stepped = m_Solver->RecordStep(command, dt, m_Wind);
            if (!stepped)
                m_Failed = true;
            else
                ++m_StepCount;
            m_Accumulator = std::min(m_Accumulator - dt, dt);
        }
    }
    const bool deriveNormals = m_Solver && !m_Solver->GetSurface().Tearing &&
                               m_Solver->GetSurface().VertexCount >= 1'000'000;
    if (m_Solver)
        m_Solver->RecordSurface(command, camera, !deriveNormals);
    if (m_Smoke)
    {
        m_Smoke->GetFields()
            ->Barrier(command, EPipelineStage::PixelShader, EPipelineAccess::ShaderRead);
        m_Smoke->GetVelocity()
            ->Barrier(command, EPipelineStage::PixelShader, EPipelineAccess::ShaderRead);
    }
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
    if (m_Smoke)
    {
        struct SSmokeParameters
        {
            glm::vec4 Eye, Right, Up, Forward, Obstacle;
            glm::uvec4 Grid;
        };
        const auto forward = glm::normalize(target - camera);
        const auto right = glm::normalize(glm::cross(forward, glm::vec3(0, 1, 0)));
        const auto up = glm::cross(right, forward);
        const auto dims = m_Smoke->GetDimensions();
        SSmokeParameters parameters{
            glm::vec4(camera, float(color->GetExtent().Width) / color->GetExtent().Height),
            glm::vec4(right, std::tan(glm::radians(55.0f) * .5f)),
            glm::vec4(up, 0),
            glm::vec4(forward, 0),
            m_Smoke->GetObstacle(),
            glm::uvec4(dims, dims.z > 1 ? 1 : 0)
        };
        m_Pipeline->GetShader()
            ->SetPushConstant(command, "pc", &parameters, sizeof(parameters));
        command->Draw(3);
        command->EndRendering();
        command->End();
        m_Context.EnqueueSecondaryCommandBuffer(command);
        return;
    }
    struct SParameters
    {
        glm::mat4 ViewProjection;
        glm::vec4 A, B, Color;
        glm::uvec4 Modes;
    };
    SParameters p{view, {}, {}, {.1f, .48f, .78f, 1}, {}};
    const auto shader = m_Pipeline->GetShader();
    const auto& surface = m_Solver->GetSurface();
    const auto& frame = m_Solver->GetFrame();
    p.Modes.z = surface.Tearing ? 1 : 0;
    p.Modes.w = surface.Tearing ? 0 : 1;
    if (deriveNormals)
        p.Modes.w |= 2;
    shader->SetPushConstant(command, "pc", &p, sizeof(p));
    if (surface.Tearing)
        command->Draw(surface.IndexCount);
    else
    {
        command->BindIndexBuffer(surface.Indices.get());
        command->DrawIndexed(surface.IndexCount);
    }
    p.Modes.w = 0;
    const auto draw = [&](uint32_t mode, uint32_t count)
    {
        p.Modes.x = mode;
        shader->SetPushConstant(command, "pc", &p, sizeof(p));
        command->Draw(count);
    };
    p.Color = {.8f, .32f, .12f, 1};
    p.A = frame.Sphere;
    p.B.w = frame.Seconds * 2.6f;
    p.Modes.w = m_Solver->GetAsset().HasFeature(Nedo::EExampleFeature::SpinningSphere) ? 1 : 0;
    if (frame.Sphere.w > 0)
        draw(1, 64 * 32 * 6);
    p.Modes.w = 0;
    p.A.x = frame.Floor;
    draw(2, 6);
    for (size_t i = 0; i + 1 < frame.CapsuleEndpoints.size(); i += 2)
    {
        p.A = frame.CapsuleEndpoints[i];
        p.B = frame.CapsuleEndpoints[i + 1];
        draw(5, 64 * 33 * 6);
    }
    if (frame.Box.w > 0)
    {
        p.ViewProjection = view * glm::translate(glm::mat4(1), glm::vec3(frame.Box)) *
                           glm::mat4(frame.BoxRotation);
        p.B = glm::vec4(frame.BoxHalf, 0);
        draw(3, 36);
        p.ViewProjection = view;
    }
    for (uint32_t i = 0; i < surface.RigidBodyCount; ++i)
    {
        p.Modes.y = i;
        draw(4, 64 * 32 * 6);
    }
    if (surface.ObstacleVertexCount)
        draw(6, surface.ObstacleVertexCount);
    if (m_Solver->GetAsset().HasFeature(Nedo::EExampleFeature::FoldingPolicy))
        for (const auto& grip : frame.Grippers)
        {
            p.A = glm::vec4(grip, .018f);
            p.Color = {.9f, .7f, .1f, 1};
            draw(1, 64 * 32 * 6);
        }
    command->EndRendering();
    command->End();
    m_Context.EnqueueSecondaryCommandBuffer(command);
}
