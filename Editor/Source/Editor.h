#pragma once

#include <Engine.h>

#include "UI/EditorUI.h"
#include "VFX/EditorVFXManager.h"
#include <Engine/Renderer/PostProcessor.h>
#include <Engine/Materials/MaterialSystem.h>
#include <Engine/Camera/ArcBallCameraController.h>
#include <Engine/Mesh/StaticMeshRenderer.h>

class VFXPanel;
class MeshPanel;
class ViewportPanel;
class StrandsPanel;

/** @brief Hosts scene tools and tabbed VFX and mesh asset viewers. */
class Editor final : public Elixir::Application
{
public:
    /** @brief Builds the Editor UI and its preview panels. */
    Editor(std::filesystem::path asset = {}, bool openStrands = false);
    /** @brief Releases editor panels while the engine services are still available. */
    ~Editor() override;

    /** @brief Updates the active editor panel. */
    void OnGUI(Timestep frameTime) override;
    /**
     * @brief Fit the camera of the default scene to the window.
     * @param frameTime Elapsed application frame time.
     */
    void Prepare(Timestep frameTime) override;
    /**
     * @brief Render the default scene and the previews, each with its own view.
     * @param frameTime Elapsed application frame time.
     * @param graphBuilder Builder of the frame graph that receives the passes.
     * @param output Image shown in the window.
     */
    void Render(
        Timestep frameTime,
        Elixir::Renderer::RenderGraphBuilder& graphBuilder,
        Elixir::Renderer::SRGImageHandle output
    ) override;

    /** @brief Routes application events and VFX camera input. */
    void OnEvent(Event& event) override;

private:
    // Creates the persistent strand playground and its scene resources.
    void LoadStrandScene();
    /** @brief Initializes shared preview lighting and loads Sponza with its camera. */
    void LoadDefaultScene();
    // Routes orbit, pan and zoom input outside scene controls.
    void ProcessSceneCameraEvent(Event& event, bool inputBlocked);
    Ref<StaticMesh> m_SceneMesh;
    Scope<StaticMeshRenderer> m_SceneRenderer;
    Scope<ArcBallCameraController> m_SceneCamera;
    ViewportPanel* m_ScenePanel = nullptr;
    bool m_SceneOrbitDragging = false, m_ScenePanDragging = false;
    SMeshLighting m_SceneLighting;
    bool m_SceneLightingReady = false;
    Scope<EditorUI> m_EditorUI;
    // Chooses a document viewer from the asset format.
    void OpenAsset(const std::filesystem::path& asset);
    // Opens or focuses a mesh document with isolated preview resources.
    void OpenMeshAsset(const std::filesystem::path& asset);
    // Returns whether no asset document tab is active.
    bool IsSceneActive() const;
    // Opens or focuses a VFX document without replacing other tab sessions.
    void OpenVFXAsset(const std::filesystem::path& asset);
    struct SPreview
    {
        Ref<Image> DisplayTarget;
        Scope<Materials::MaterialSystem> Materials;
        Scope<PostProcessor> PostProcess;
    };
    struct SDocument : SPreview
    {
        std::filesystem::path Path;
        Scope<EditorVFXManager> Manager;
        VFXPanel* Panel;
        int Tab;
    };
    // Recreates the display target of a preview when the viewport dimensions change.
    bool ResizePreview(SPreview& document, const Extent3D& extent);
    /**
     * @brief Adds the passes that draw the submitted scenes of a preview and display them.
     * @param graphBuilder Builder of the frame graph that receives the passes.
     * @param preview Preview whose material frame has begun.
     * @param view View that the preview is rendered from.
     */
    void AddPreviewPasses(
        Elixir::Renderer::RenderGraphBuilder& graphBuilder,
        const SPreview& preview,
        const Elixir::Renderer::SSceneView& view
    ) const;
    struct SMeshDocument : SPreview
    {
        std::filesystem::path Path;
        Ref<StaticMesh> Mesh;
        Scope<StaticMeshRenderer> Renderer;
        MeshPanel* Panel = nullptr;
        int Tab = -1;
    };
    struct SStrandScene : SPreview
    {
        Scope<Aether::Manager> Manager;
        Ref<StaticMesh> Mesh;
        Scope<StaticMeshRenderer> Renderer;
        StrandsPanel* Panel = nullptr;
    };
    /**
     * @brief Advances the strand scene and renders it when its tab is active.
     * @param frameTime Elapsed application frame time.
     * @param graphBuilder Builder of the frame graph that receives the passes.
     */
    void RenderStrandScene(
        Timestep frameTime,
        Elixir::Renderer::RenderGraphBuilder& graphBuilder
    );
    /**
     * @brief Advances a VFX document and renders it when its tab is active.
     * @param document Document to render.
     * @param frameTime Elapsed application frame time.
     * @param graphBuilder Builder of the frame graph that receives the passes.
     */
    void RenderVFXDocument(
        const SDocument& document,
        Timestep frameTime,
        Elixir::Renderer::RenderGraphBuilder& graphBuilder
    );
    /**
     * @brief Renders a mesh document.
     * @param document Active document to render.
     * @param graphBuilder Builder of the frame graph that receives the passes.
     */
    void RenderMeshDocument(
        const SMeshDocument& document,
        Elixir::Renderer::RenderGraphBuilder& graphBuilder
    );
    SStrandScene m_StrandScene;
    std::vector<SMeshDocument> m_MeshDocuments;
    std::vector<SDocument> m_Documents;
    std::vector<std::filesystem::path> m_OpenRequests;
    std::vector<int> m_CloseRequests;
};
