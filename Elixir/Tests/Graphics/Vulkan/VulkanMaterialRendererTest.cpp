#include <gtest/gtest.h>
using namespace testing;

#include <Engine/Camera/Camera.h>
#include <Engine/Camera/OrthographicCamera.h>
#include <Engine/Graphics/CommandBuffer.h>
#include <Engine/Graphics/Shader/ShaderLoader.h>
#include <Engine/Materials/MaterialSystem.h>
#include <Engine/Materials/Nodes/Constant.h>
#include <Engine/Mesh/GeometryPool.h>
#include <Engine/Mesh/SkeletalMeshRenderer.h>
#include <Engine/Mesh/StaticMeshRenderer.h>
#include <Engine/Renderer/Scene.h>
#include <Engine/Renderer/SceneRenderer.h>
#include <Engine/Renderer/SceneView.h>
#include <Graphics/Vulkan/VulkanBuffer.h>
#include <Graphics/Vulkan/VulkanCommandBuffer.h>
#include <Graphics/Vulkan/VulkanImage.h>

#include "HostReadback.h"
#include "ValidationErrors.h"
#include "RenderGraphFrame.h"
#include "VulkanTestContext.h"

using namespace Elixir::Vulkan;
using Elixir::Renderer::CreateSceneView;
using Elixir::Renderer::ERGInitialContents;
using Elixir::Renderer::RenderGraphBuilder;
using Elixir::Renderer::Scene;
using Elixir::Renderer::SceneRenderer;
using Elixir::Renderer::SRGBufferHandle;
using Elixir::Renderer::SRGImageHandle;
using Elixir::Renderer::SSceneObject;
using Elixir::Renderer::SSceneView;

namespace
{
    constexpr uint32_t TargetSize = 16;

    using Pixel = std::array<uint8_t, 4>;

    /** @brief Maps the pixels of the target to world units and depth to negative Z. */
    class PixelCamera final : public Camera
    {
    public:
        PixelCamera()
        {
            m_Position = { 0.0f, 0.0f, 10.0f };
            RecalculateProjectionMatrix();
        }

        EProjectionType GetProjectionType() const override
        {
            return EProjectionType::Orthographic;
        }

    protected:
        /** @brief Keeps the view fixed, because the position only affects lighting. */
        void RecalculateViewMatrix() override {}

        /** @brief Maps pixel (0, 0) to the first corner and Z in [-1, 0] to depth. */
        void RecalculateProjectionMatrix() override
        {
            constexpr auto scale = 2.0f / TargetSize;
            m_ProjectionMatrix = glm::mat4(
                scale, 0.0f, 0.0f, 0.0f,
                0.0f, scale, 0.0f, 0.0f,
                0.0f, 0.0f, -1.0f, 0.0f,
                -1.0f, -1.0f, 0.0f, 1.0f
            );
            RecalculateViewProjectionMatrix();
        }
    };

    /** @brief Describes a rectangle that faces the camera. */
    struct SRectangle
    {
        /** First covered pixel. */
        glm::vec2 Min;

        /** Pixel after the last covered one. */
        glm::vec2 Max;

        /** Depth in [0, 1]. Smaller values are closer to the camera. */
        float Depth = 0.0f;

        Ref<Material> Material;
    };

    /**
     * @brief Creates a surface material with constant colors.
     * @param model Shading model of the material.
     * @param blend Blend mode of the material.
     * @param color Linear base color, with the opacity in the last channel.
     * @param emissive Linear emitted color.
     */
    Ref<Material> CreateMaterial(
        const EMaterialShadingModel model,
        const EMaterialBlendMode blend,
        const glm::vec4& color,
        const glm::vec3& emissive = glm::vec3(0.0f)
    )
    {
        using Nodes::Constant;

        MaterialGraph graph;
        const auto setChannel = [&graph](
            const EMaterialChannel channel,
            const glm::vec4& value,
            const EMaterialValueType type
        )
        {
            graph.SetChannel(channel, graph.AddNode<Constant>(value, type));
        };
        setChannel(EMaterialChannel::BaseColor, color, EMaterialValueType::Float3);
        setChannel(
            EMaterialChannel::Opacity,
            glm::vec4(color.a),
            EMaterialValueType::Float
        );
        setChannel(
            EMaterialChannel::Emissive,
            glm::vec4(emissive, 0.0f),
            EMaterialValueType::Float3
        );
        if (model == EMaterialShadingModel::Transmission)
        {
            setChannel(
                EMaterialChannel::Transmission,
                glm::vec4(1.0f),
                EMaterialValueType::Float
            );
        }

        const auto material = CreateRef<Material>("Test", EMaterialUsage::Surface);
        material->SetGraph(std::move(graph));
        material->SetShadingModel(model);
        material->SetBlendMode(blend);
        material->SetDoubleSided(true);
        return material;
    }

    /**
     * @brief Creates one mesh with a section for each rectangle.
     * @param pool Pool that stores the geometry.
     * @param rectangles Rectangles to draw.
     */
    Ref<StaticMesh> CreateMesh(GeometryPool& pool, const std::vector<SRectangle>& rectangles)
    {
        SStaticMeshData data;
        data.Indices = { 0, 1, 2, 2, 1, 3 };

        for (const auto& [min, max, depth, material] : rectangles)
        {
            data.Sections.push_back({
                .IndexCount = 6,
                .VertexOffset = (uint32_t)data.Vertices.size(),
                .MaterialIndex = (uint32_t)data.Materials.size(),
                .LocalBounds = { glm::vec3(min, -depth), glm::vec3(max, -depth) }
            });
            data.Materials.push_back(material);

            const std::array corners{
                min,
                glm::vec2(max.x, min.y),
                glm::vec2(min.x, max.y),
                max
            };
            for (const auto& corner : corners)
            {
                data.Vertices.push_back({
                    .Position = glm::vec3(corner, -depth),
                    .Normal = glm::vec3(0.0f, 0.0f, 1.0f)
                });
            }
        }

        return StaticMesh::Create(
            "Rectangles",
            pool.Upload(data),
            data.Sections,
            data.Materials,
            { glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(TargetSize, TargetSize, 0.0f) }
        );
    }

    /**
     * @brief Creates lighting that adds nothing, so only the tested colors remain.
     * @param context Graphics context that owns the textures.
     */
    SMeshLighting CreateBlackLighting(const VulkanGraphicsContext* context)
    {
        constexpr uint32_t black = 0xff000000;
        const auto texture = Texture2D::Create(
            context,
            EImageFormat::R8G8B8A8_UNORM,
            1,
            1,
            &black
        );
        return {
            .Environment = {
                .Environment = texture,
                .Irradiance = texture,
                .Prefiltered = texture,
                .Sampler = Sampler::Create(context, {}),
                .Intensity = 0.0f
            },
            .DirectionalLight = { .Intensity = 0.0f }
        };
    }

    /**
     * @brief Copies an RGBA8 image to the CPU.
     * @param context Graphics context that owns the image.
     * @param image Image with TransferSrc usage and General layout.
     */
    std::vector<Pixel> ReadPixels(
        const VulkanGraphicsContext* context,
        const Ref<Image>& image
    )
    {
        std::vector<Pixel> pixels(TargetSize * TargetSize);
        const auto size = pixels.size() * sizeof(Pixel);

        auto info = StagingBuffer::CreateBufferInfo(size, nullptr);
        info.Usage = EBufferUsage::TransferDst;
        const Ref<StagingBuffer> readback = CreateRef<VulkanStagingBuffer>(context, info);

        const auto copy = [&]
        {
            const auto cmd = context->GetPrimaryCommandBuffer();
            cmd->Begin();
            image->Barrier(cmd.get());

            VkBufferImageCopy region{};
            region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            region.imageExtent = { TargetSize, TargetSize, 1 };
            vkCmdCopyImageToBuffer(
                static_cast<VulkanCommandBuffer*>(cmd.get())->GetVulkanCommandBuffer(),
                TryToGetVulkanImageHandle(image.get()),
                VK_IMAGE_LAYOUT_GENERAL,
                static_cast<const VulkanStagingBuffer*>(readback.get())->GetVulkanBuffer(),
                1,
                &region
            );
            MakeCopiesVisibleToHost(cmd);
            cmd->Flush();
        };
        EXPECT_TRUE(context->RunRenderTaskAndWait(copy));

        std::memcpy(pixels.data(), readback->Map(), size);
        readback->Unmap();
        return pixels;
    }

    /**
     * @brief Creates a blue color target, so tests notice when its contents are lost.
     * @param context Graphics context that owns the image.
     * @param blue Blue channel of every pixel.
     * @param layout Layout of the image.
     * @param format Format with four 8-bit channels.
     */
    Ref<Image> CreateColorTarget(
        const VulkanGraphicsContext* context,
        const uint8_t blue = 102,
        const EImageLayout layout = EImageLayout::General,
        const EImageFormat format = EImageFormat::R8G8B8A8_UNORM
    )
    {
        const std::vector<uint32_t> texels(
            TargetSize * TargetSize,
            0xff000000 | (uint32_t)blue << 16
        );
        return Image::Create(context, {
            .Width = TargetSize,
            .Height = TargetSize,
            .Type = EImageType::_2D,
            .Format = format,
            .Usage = EImageUsage::RenderTarget | EImageUsage::TransferSrc,
            .InitialLayout = layout,
            .InitialData = texels.data()
        });
    }

    /**
     * @brief Creates a depth target.
     * @param context Graphics context that owns the image.
     */
    Ref<Image> CreateDepthTarget(const VulkanGraphicsContext* context)
    {
        return Image::Create(context, {
            .Width = TargetSize,
            .Height = TargetSize,
            .Type = EImageType::_2D,
            .Format = EImageFormat::D32_SFLOAT,
            .Usage = EImageUsage::DepthStencil,
            .InitialLayout = EImageLayout::DepthWrite
        });
    }

    /** @brief Creates opaque, transmissive, and translucent rectangles that overlap. */
    std::vector<SRectangle> CreateLayers()
    {
        using enum EMaterialBlendMode;
        using enum EMaterialShadingModel;

        // The draw order differs from the depth order to test the sorting.
        return {
            {
                { 6, 0 }, { 16, 12 }, 0.3f,
                CreateMaterial(
                    Transmission,
                    Opaque,
                    { 0.5f, 0.9f, 0.9f, 1.0f },
                    { 0.1f, 0.0f, 0.0f }
                )
            },
            {
                { 4, 6 }, { 10, 16 }, 0.4f,
                CreateMaterial(Unlit, Translucent, { 0.0f, 1.0f, 0.0f, 0.5f })
            },
            {
                { 2, 2 }, { 14, 14 }, 0.5f,
                CreateMaterial(
                    Transmission,
                    Opaque,
                    { 0.9f, 0.5f, 0.9f, 1.0f },
                    { 0.0f, 0.0f, 0.1f }
                )
            },
            {
                { 0, 0 }, { 8, 16 }, 0.6f,
                CreateMaterial(Unlit, Opaque, { 0.8f, 0.2f, 0.1f, 1.0f })
            },
            {
                { 12, 0 }, { 16, 4 }, 0.1f,
                CreateMaterial(Unlit, Opaque, { 0.1f, 0.6f, 0.1f, 1.0f })
            }
        };
    }

    /** @brief Expects one pixel of the target to have a color. */
    struct SExpectedPixel
    {
        /** Layers that the pixel shows. */
        const char* Name;
        uint32_t X;
        uint32_t Y;
        std::array<int, 4> Color;
    };

    /** @brief Renders the overlapping layers through the material system. */
    class LayerScene final
    {
    public:
        /**
         * @brief Uploads the layers.
         * @param context Graphics context that renders them.
         */
        explicit LayerScene(VulkanGraphicsContext* context)
          : m_Context(context),
            m_Loader(context),
            m_Materials(context, {}, &m_Loader),
            m_Pool(*context, { .VertexCapacity = 64, .IndexCapacity = 64 }),
            m_Renderer(*context, m_Materials, m_Pool),
            m_Mesh(CreateMesh(m_Pool, CreateLayers())),
            m_Lighting(CreateBlackLighting(context)) {}

        /**
         * @brief Renders one frame and waits for the GPU.
         * @param color Color target of the frame.
         * @param depth Depth target of the frame, or null to pass an invalid handle.
         */
        SRenderResult Render(const Ref<Image>& color, const Ref<Image>& depth)
        {
            SRenderResult result;
            m_Context->RenderFrame([&]
            {
                m_Materials.BeginFrame();
                m_Renderer.BeginFrame(CreateSceneView(PixelCamera()), m_Lighting);
                EXPECT_TRUE(m_Renderer.Render(m_Mesh));
                m_Renderer.EndFrame();
                RecordRenderGraph(
                    m_Context,
                    color,
                    [&](auto& graphBuilder, const auto target)
                    {
                        SRGImageHandle sceneDepth;
                        if (depth)
                        {
                            sceneDepth = graphBuilder.RegisterExternalImage(
                                "Scene Depth",
                                depth,
                                ERGInitialContents::None
                            );
                        }

                        m_Materials.AddPasses(graphBuilder, { target }, sceneDepth);
                    }
                );
                result = m_Materials.GetLastRenderResult();
            });
            EXPECT_TRUE(m_Context->RunRenderTaskAndWait([] {}));
            m_Context->WaitDeviceIdle();
            return result;
        }

        /**
         * @brief Renders one frame with a new depth target and waits for the GPU.
         * @param color Color target of the frame.
         */
        SRenderResult Render(const Ref<Image>& color)
        {
            return Render(color, CreateDepthTarget(m_Context));
        }

        /**
         * @brief Renders one frame to targets that the graph creates, as the application does.
         * @param output Image that receives a copy of the color target.
         * @param clearColor Color that the frame clears the color target with.
         */
        SRenderResult RenderToCreatedTargets(
            const Ref<Image>& output,
            const glm::vec4& clearColor
        )
        {
            SRenderResult result;
            m_Context->RenderFrame([&]
            {
                m_Materials.BeginFrame();
                m_Renderer.BeginFrame(CreateSceneView(PixelCamera()), m_Lighting);
                EXPECT_TRUE(m_Renderer.Render(m_Mesh));
                m_Renderer.EndFrame();
                RecordRenderGraph(
                    m_Context,
                    output,
                    [&](auto& graphBuilder, const auto target)
                    {
                        const auto color = graphBuilder.CreateImage(
                            "Scene Color",
                            { .Extent = output->GetExtent(), .Format = output->GetFormat() }
                        );
                        const auto depth = graphBuilder.CreateImage(
                            "Scene Depth",
                            {
                                .Extent = output->GetExtent(),
                                .Format = EImageFormat::D32_SFLOAT
                            }
                        );
                        m_Materials.AddPasses(
                            graphBuilder,
                            { color, ELoadAction::Clear, clearColor },
                            depth
                        );
                        graphBuilder.AddPass(
                            "Copy Output",
                            {
                                .Images = {
                                    { color, EResourceAccess::TransferSrc },
                                    { target, EResourceAccess::TransferDst }
                                }
                            },
                            [color, target](const auto& pass)
                            {
                                const auto source = pass.GetImage(color);
                                source->Copy(pass.GetCommandBuffer(), pass.GetImage(target));
                            }
                        );
                    }
                );
                result = m_Materials.GetLastRenderResult();
            });
            EXPECT_TRUE(m_Context->RunRenderTaskAndWait([] {}));
            m_Context->WaitDeviceIdle();
            return result;
        }

    private:
        VulkanGraphicsContext* m_Context;
        ShaderLoader m_Loader;
        MaterialSystem m_Materials;
        GeometryPool m_Pool;
        StaticMeshRenderer m_Renderer;
        Ref<StaticMesh> m_Mesh;
        SMeshLighting m_Lighting;
    };

    /**
     * @brief Creates an opaque green rectangle that follows its only bone.
     *
     * In the reference pose, it covers the pixels from (0, 0) to (3, 3).
     */
    Ref<SkeletalMesh> CreateSkeletalMesh()
    {
        SSkeletalMeshData data;
        data.Name = "Rectangle";
        data.Skeleton = Skeleton::Create("Rig", {{ .Name = "Root" }});
        data.BoneMap = { 0 };
        data.InverseBindMatrices = { glm::mat4(1.0f) };
        data.Indices = { 0, 1, 2, 2, 1, 3 };
        data.Sections = {{ .IndexCount = 6 }};
        data.Materials = { CreateMaterial(
            EMaterialShadingModel::Unlit,
            EMaterialBlendMode::Opaque,
            { 0.0f, 1.0f, 0.0f, 1.0f }
        ) };

        constexpr std::array corners{
            glm::vec2(0.0f, 0.0f),
            glm::vec2(4.0f, 0.0f),
            glm::vec2(0.0f, 4.0f),
            glm::vec2(4.0f, 4.0f)
        };
        for (const auto& corner : corners)
        {
            data.Vertices.push_back({
                .Position = glm::vec3(corner, -0.5f),
                .Normal = glm::vec3(0.0f, 0.0f, 1.0f),
                .Weights = { 1.0f, 0.0f, 0.0f, 0.0f }
            });
        }
        return SkeletalMesh::Create(std::move(data));
    }

    /**
     * @brief Compares some pixels, with a tolerance for rounding on different GPUs.
     * @param pixels Every pixel of the target.
     * @param expectedPixels Pixels to compare.
     */
    void ExpectPixels(
        const std::vector<Pixel>& pixels,
        const std::span<const SExpectedPixel> expectedPixels
    )
    {
        for (const auto& [name, x, y, color] : expectedPixels)
        {
            SCOPED_TRACE(name);
            for (size_t channel = 0; channel < color.size(); ++channel)
                EXPECT_NEAR(pixels[y * TargetSize + x][channel], color[channel], 2);
        }
    }
}

TEST(VulkanMaterialRendererTest, TransmissionShowsTheLayersBehindIt)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*context);
    LayerScene scene(context);

    constexpr std::array expectedPixels{
        SExpectedPixel{ "Opaque", 0, 0, { 204, 51, 26, 255 } },
        SExpectedPixel{ "Closer opaque", 13, 3, { 26, 153, 26, 255 } },
        SExpectedPixel{ "Far transmission", 3, 3, { 92, 13, 37, 255 } },
        SExpectedPixel{ "Translucent over far transmission", 5, 8, { 46, 134, 19, 255 } },
        SExpectedPixel{ "Every layer", 7, 8, { 37, 60, 9, 255 } }
    };

    /** Blue channel of the earlier contents, alone and behind the transmissive layers. */
    struct SBackground
    {
        uint8_t Blue;
        int NearTransmission;
        int BothTransmissions;
    };
    constexpr std::array backgrounds{
        SBackground{ 102, 46, 32 },
        SBackground{ 204, 92, 53 },
        SBackground{ 51, 23, 22 },
        SBackground{ 153, 69, 42 }
    };

    // Later frames reuse the scene color copies of earlier frames. Each frame has another
    // background, so sampling an old copy changes the pixels.
    for (const auto& [blue, nearTransmission, bothTransmissions] : backgrounds)
    {
        SCOPED_TRACE(std::format("Background {}", blue));
        const auto color = CreateColorTarget(context, blue);
        const auto result = scene.Render(color);
        EXPECT_EQ(result.MaterialCount, 5u);
        EXPECT_EQ(result.BatchCount, 5u);
        EXPECT_EQ(result.DrawCount, 5u);
        EXPECT_EQ(color->GetLayout(), EImageLayout::General);

        const std::array backgroundPixels{
            SExpectedPixel{ "Earlier contents", 15, 15, { 0, 0, blue, 255 } },
            SExpectedPixel{ "Near transmission", 15, 8, { 26, 0, nearTransmission, 255 } },
            SExpectedPixel{ "Both transmissions", 11, 8, { 26, 0, bothTransmissions, 255 } }
        };
        const auto pixels = ReadPixels(context, color);
        ExpectPixels(pixels, expectedPixels);
        ExpectPixels(pixels, backgroundPixels);
    }
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});
}

TEST(VulkanMaterialRendererTest, DrawsOverTheClearColorOfACreatedTarget)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*context);
    LayerScene scene(context);

    const auto output = CreateColorTarget(context);

    // The graph reuses its images, so the second frame must not keep the first color.
    for (const auto blue : { 1.0f, 0.4f })
    {
        const auto result = scene.RenderToCreatedTargets(output, { 0.0f, 0.0f, blue, 1.0f });
        EXPECT_EQ(result.DrawCount, 5u);

        const std::array expectedPixels{
            SExpectedPixel{ "Background", 15, 15, { 0, 0, (int)(blue * 255.0f), 255 } },
            SExpectedPixel{ "Opaque", 0, 0, { 204, 51, 26, 255 } },
            SExpectedPixel{ "Closer opaque", 13, 3, { 26, 153, 26, 255 } }
        };
        ExpectPixels(ReadPixels(context, output), expectedPixels);
    }
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});
}

TEST(VulkanMaterialRendererTest, ClearsTheColorTargetWithoutScenes)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*context);
    ShaderLoader loader(context);
    MaterialSystem materials(context, {}, &loader);

    const auto color = CreateColorTarget(context);
    context->RenderFrame([&]
    {
        materials.BeginFrame();
        RecordRenderGraph(
            context,
            color,
            [&](auto& graphBuilder, const auto target)
            {
                const auto depth = graphBuilder.CreateImage(
                    "Scene Depth",
                    { .Extent = color->GetExtent(), .Format = EImageFormat::D32_SFLOAT }
                );
                materials.AddPasses(
                    graphBuilder,
                    { target, ELoadAction::Clear, glm::vec4(1.0f, 0.0f, 0.0f, 1.0f) },
                    depth
                );
            }
        );
    });
    ASSERT_TRUE(context->RunRenderTaskAndWait([] {}));
    context->WaitDeviceIdle();

    constexpr std::array expectedPixels{ SExpectedPixel{ "Clear", 8, 8, { 255, 0, 0, 255 } } };
    ExpectPixels(ReadPixels(context, color), expectedPixels);
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});
}

/** @brief Displays a scene with one object that covers the left half of the image. */
class VulkanSceneRendererTest : public Test
{
protected:
    /** @brief Owns what one view needs to display a scene. */
    struct SViewport
    {
        /**
         * @brief Creates the renderer and a black output image.
         * @param test Test that supplies the shared resources.
         */
        explicit SViewport(VulkanSceneRendererTest& test)
          : Materials(test.m_Context, {}, &test.m_Loader),
            Renderer(*test.m_Context, &test.m_Loader, Materials, test.m_Pool),
            Output(CreateColorTarget(
                test.m_Context,
                0,
                EImageLayout::General,
                EImageFormat::R8G8B8A8_SRGB
            ))
        {
            // Bloom would spread the object over the pixels that it does not cover.
            Renderer.GetPostProcessSettings().BloomIntensity = 0.0f;
        }

        MaterialSystem Materials;
        SceneRenderer Renderer;
        Ref<Image> Output;
    };

    /** @brief Creates a scene lit by its object only. */
    VulkanSceneRendererTest()
      : m_Context(VulkanTestContext::Get().GetGraphicsContext()),
        m_Loader(m_Context),
        m_Pool(*m_Context, { .VertexCapacity = 64, .IndexCapacity = 64 }),
        m_Scene(*m_Context)
    {
        const auto lighting = CreateBlackLighting(m_Context);
        m_Scene.SetEnvironment(lighting.Environment);
        m_Scene.SetDirectionalLight(lighting.DirectionalLight);

        const auto green = CreateMaterial(
            EMaterialShadingModel::Unlit,
            EMaterialBlendMode::Opaque,
            { 0.0f, 0.0f, 0.0f, 1.0f },
            { 0.0f, 1.0f, 0.0f }
        );
        m_Mesh = CreateMesh(m_Pool, {{ { 0, 0 }, { 8, 16 }, 0.5f, green }});
    }

    /**
     * @brief Queues a frame that displays the scene in each viewport.
     * @param viewports Viewports and the views that they display.
     */
    void RenderFrame(const std::vector<std::pair<SViewport*, SSceneView>>& viewports)
    {
        m_Context->RenderFrame([this, viewports]
        {
            const auto addPasses = [&](auto& graphBuilder, const auto firstOutput)
            {
                for (const auto& [viewport, view] : viewports)
                {
                    auto output = firstOutput;
                    if (viewport != viewports.front().first)
                    {
                        output = graphBuilder.RegisterExternalImage(
                            "Viewport",
                            viewport->Output
                        );
                        graphBuilder.MarkOutput(output);
                    }

                    viewport->Materials.BeginFrame();
                    viewport->Renderer.Render(graphBuilder, m_Scene, view, output);
                }
            };
            RecordRenderGraph(m_Context, viewports.front().first->Output, addPasses);
        });
    }

    /**
     * @brief Waits for the queued frames and reads the middle of both halves of an image.
     * @param viewport Viewport that owns the image.
     * @return Pixels of the left half and of the right half.
     */
    std::array<Pixel, 2> ReadHalves(const SViewport& viewport) const
    {
        EXPECT_TRUE(m_Context->RunRenderTaskAndWait([] {}));
        m_Context->WaitDeviceIdle();

        const auto pixels = ReadPixels(m_Context, viewport.Output);
        constexpr auto row = 8 * TargetSize;
        return { pixels[row + 4], pixels[row + 12] };
    }

    /**
     * @brief Checks whether a pixel shows the green object.
     * @param pixel Pixel to check.
     */
    static bool IsGreen(const Pixel& pixel)
    {
        return pixel[1] > pixel[0] && pixel[1] > pixel[2];
    }

    VulkanGraphicsContext* m_Context;
    ShaderLoader m_Loader;
    GeometryPool m_Pool;
    Ref<StaticMesh> m_Mesh;
    Scene m_Scene;
};

TEST_F(VulkanSceneRendererTest, KeepsObjectsUntilTheSceneChanges)
{
    ValidationErrors errors(*m_Context);
    SViewport viewport(*this);
    const auto view = CreateSceneView(PixelCamera());

    const auto object = m_Scene.AddObject({ .Mesh = m_Mesh });
    RenderFrame({{ &viewport, view }});
    RenderFrame({{ &viewport, view }});
    const auto [addedLeft, addedRight] = ReadHalves(viewport);
    EXPECT_TRUE(IsGreen(addedLeft));
    EXPECT_FALSE(IsGreen(addedRight));

    const auto toTheRight = glm::translate(glm::dmat4(1.0), { 8.0, 0.0, 0.0 });
    m_Scene.SetTransform(object, toTheRight);
    RenderFrame({{ &viewport, view }});
    const auto [movedLeft, movedRight] = ReadHalves(viewport);
    EXPECT_FALSE(IsGreen(movedLeft));
    EXPECT_TRUE(IsGreen(movedRight));

    m_Scene.RemoveObject(object);
    RenderFrame({{ &viewport, view }});
    const auto [removedLeft, removedRight] = ReadHalves(viewport);
    EXPECT_FALSE(IsGreen(removedLeft));
    EXPECT_FALSE(IsGreen(removedRight));

    EXPECT_EQ(errors.Get(), std::vector<std::string>{});
}

TEST_F(VulkanSceneRendererTest, IgnoresChangesMadeAfterTheFrameWasQueued)
{
    ValidationErrors errors(*m_Context);
    SViewport viewport(*this);

    const auto object = m_Scene.AddObject({ .Mesh = m_Mesh });
    RenderFrame({{ &viewport, CreateSceneView(PixelCamera()) }});
    m_Scene.RemoveObject(object);

    EXPECT_TRUE(IsGreen(ReadHalves(viewport)[0]));
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});
}

TEST_F(VulkanSceneRendererTest, DisplaysOneSceneFromSeveralViews)
{
    ValidationErrors errors(*m_Context);
    SViewport first(*this);
    SViewport second(*this);

    auto redView = CreateSceneView(PixelCamera());
    redView.BackgroundColor = { 1.0f, 0.0f, 0.0f, 1.0f };
    auto blueView = CreateSceneView(PixelCamera());
    blueView.BackgroundColor = { 0.0f, 0.0f, 1.0f, 1.0f };

    m_Scene.AddObject({ .Mesh = m_Mesh });
    RenderFrame({{ &first, redView }, { &second, blueView }});

    const auto [firstLeft, firstRight] = ReadHalves(first);
    const auto [secondLeft, secondRight] = ReadHalves(second);
    EXPECT_TRUE(IsGreen(firstLeft));
    EXPECT_GT(firstRight[0], firstRight[2]);
    EXPECT_TRUE(IsGreen(secondLeft));
    EXPECT_GT(secondRight[2], secondRight[0]);
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});
}

TEST_F(VulkanSceneRendererTest, ShowsOnlyTheBackgroundWithoutAnEnvironment)
{
    ValidationErrors errors(*m_Context);
    SViewport viewport(*this);
    Scene scene(*m_Context);
    scene.AddObject({ .Mesh = m_Mesh });

    const SSceneView view{ .BackgroundColor = { 0.0f, 0.0f, 1.0f, 1.0f } };
    m_Context->RenderFrame([&]
    {
        viewport.Materials.BeginFrame();
        const auto addPasses = [&](auto& graphBuilder, const auto output)
        {
            // An invalid output must not fail the graph that other views share.
            viewport.Renderer.Render(graphBuilder, scene, view, {});
            viewport.Renderer.Render(graphBuilder, scene, view, output);
        };
        RecordRenderGraph(m_Context, viewport.Output, addPasses);
    });

    const auto left = ReadHalves(viewport)[0];
    EXPECT_FALSE(IsGreen(left));
    EXPECT_GT(left[2], left[0]);
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});
}

TEST_F(VulkanSceneRendererTest, SkipsObjectsOutsideEachView)
{
    ValidationErrors errors(*m_Context);
    SViewport first(*this);
    SViewport second(*this);

    const auto move = [](const double x)
    {
        return glm::translate(glm::dmat4(1.0), glm::dvec3(x, 0.0, 0.0));
    };
    const std::array objects{
        SSceneObject{ .Mesh = m_Mesh },
        SSceneObject{ .Mesh = m_Mesh, .Transform = move(8.0) },
        SSceneObject{ .Mesh = m_Mesh, .Transform = move(100.0) }
    };
    m_Scene.AddObjects(objects);

    // The second view looks at the last object only.
    const auto firstView = CreateSceneView(PixelCamera());
    OrthographicCamera secondCamera(-8.0f, 8.0f, -8.0f, 8.0f);
    secondCamera.SetPosition({ 108.0f, 8.0f, 0.0f });
    const auto secondView = CreateSceneView(secondCamera);
    RenderFrame({{ &first, firstView }, { &second, secondView }});

    const auto firstHalves = ReadHalves(first);
    const auto secondHalves = ReadHalves(second);
    EXPECT_TRUE(IsGreen(firstHalves[0]));
    EXPECT_TRUE(IsGreen(firstHalves[1]));
    EXPECT_TRUE(IsGreen(secondHalves[0]));
    EXPECT_FALSE(IsGreen(secondHalves[1]));
    EXPECT_EQ(first.Materials.GetLastRenderResult().DrawCount, 2);
    EXPECT_EQ(second.Materials.GetLastRenderResult().DrawCount, 1);
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});
}

TEST_F(VulkanSceneRendererTest, KeepsObjectsWhoseMaterialsMoveVertices)
{
    ValidationErrors errors(*m_Context);
    SViewport viewport(*this);

    // The mesh is outside the view, but its material moves it to the left half.
    MaterialGraph graph;
    const auto emissive = graph.AddNode<Nodes::Constant>(
        glm::vec4(0.0f, 1.0f, 0.0f, 0.0f),
        EMaterialValueType::Float3
    );
    graph.SetChannel(EMaterialChannel::Emissive, emissive);
    const auto offset = graph.AddNode<Nodes::Constant>(
        glm::vec4(-100.0f, 0.0f, 0.0f, 0.0f),
        EMaterialValueType::Float3
    );
    graph.SetChannel(EMaterialChannel::WorldPositionOffset, offset);

    const auto material = CreateRef<Material>("Moving", EMaterialUsage::Surface);
    material->SetGraph(std::move(graph));
    material->SetShadingModel(EMaterialShadingModel::Unlit);
    material->SetDoubleSided(true);

    const auto mesh = CreateMesh(m_Pool, {{ { 100, 0 }, { 108, 16 }, 0.5f, material }});
    const auto object = m_Scene.AddObject({ .Mesh = mesh });
    const auto view = CreateSceneView(PixelCamera());
    RenderFrame({{ &viewport, view }});
    EXPECT_TRUE(IsGreen(ReadHalves(viewport)[0]));

    // Explicit bounds replace that protection.
    m_Scene.RemoveObject(object);
    m_Scene.AddObject({
        .Mesh = mesh,
        .LocalBounds = SMeshBounds{ { 100.0f, 0.0f, -1.0f }, { 108.0f, 16.0f, 0.0f } }
    });
    RenderFrame({{ &viewport, view }});
    EXPECT_FALSE(IsGreen(ReadHalves(viewport)[0]));
    EXPECT_EQ(viewport.Materials.GetLastRenderResult().DrawCount, 0);
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});
}

TEST(VulkanMaterialRendererTest, SkipsPassesWhenATargetHandleIsInvalid)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*context);
    LayerScene scene(context);

    const auto color = CreateColorTarget(context);
    const auto skipped = scene.Render(color, nullptr);
    EXPECT_EQ(skipped.MaterialCount, 0u);
    EXPECT_EQ(skipped.DrawCount, 0u);

    // The skipped frame does not affect the next one.
    EXPECT_GT(scene.Render(color).DrawCount, 0u);
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});
}

TEST(VulkanMaterialRendererTest, DrawsToTargetsWithDifferentFormats)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*context);
    LayerScene scene(context);

    // Pipelines depend on the target format, so a frame cannot reuse those of another format.
    using enum EImageFormat;
    for (const auto format : { R8G8B8A8_UNORM, R8G8B8A8_SRGB, R8G8B8A8_UNORM })
    {
        const auto color = CreateColorTarget(context, 102, EImageLayout::General, format);
        EXPECT_EQ(scene.Render(color).DrawCount, 5u);
    }
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});
}

TEST(VulkanMaterialRendererTest, DrawsVerticesThatTheGraphSkins)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*context);

    const ShaderLoader loader(context);
    MaterialSystem materials(context, {}, &loader);
    SSkeletalMeshRendererConfig config;
    config.SourceGeometry.VertexCapacity = 64;
    config.SourceGeometry.IndexCapacity = 64;
    config.FrameGeometry.VertexCapacity = 64;
    SkeletalMeshRenderer renderer(*context, materials, loader, config);

    const auto mesh = CreateSkeletalMesh();
    ASSERT_TRUE(mesh);
    const auto instance = SkeletalMeshInstance::Create(mesh);
    ASSERT_TRUE(instance);
    const auto lighting = CreateBlackLighting(context);

    // Each frame moves the bone, so drawing the vertices of another frame changes the pixels.
    for (const uint32_t offset : { 0u, 4u, 8u, 12u })
    {
        SCOPED_TRACE(std::format("Offset {}", offset));
        const auto color = CreateColorTarget(context);
        const auto depth = CreateDepthTarget(context);

        auto pose = instance->GetReferenceModelPose();
        pose.Matrices[0] = glm::translate(glm::mat4(1.0f), glm::vec3(offset, 0.0f, 0.0f));

        context->RenderFrame([&]
        {
            materials.BeginFrame();
            renderer.BeginFrame(CreateSceneView(PixelCamera()), lighting);
            EXPECT_TRUE(renderer.Render(*instance, pose));

            const auto addPasses = [&](auto& graphBuilder, const auto target)
            {
                renderer.AddPasses(graphBuilder);
                const auto sceneDepth = graphBuilder.RegisterExternalImage(
                    "Scene Depth",
                    depth,
                    ERGInitialContents::None
                );
                materials.AddPasses(graphBuilder, { target }, sceneDepth);
            };
            RecordRenderGraph(context, color, addPasses);
        });
        ASSERT_TRUE(context->RunRenderTaskAndWait([] {}));
        context->WaitDeviceIdle();

        const std::array expectedPixels{
            SExpectedPixel{ "Skinned rectangle", offset + 1, 1, { 0, 255, 0, 255 } },
            SExpectedPixel{ "Other column", (offset + 5) % 16, 1, { 0, 0, 102, 255 } },
            SExpectedPixel{ "Other row", offset + 1, 6, { 0, 0, 102, 255 } }
        };
        ExpectPixels(ReadPixels(context, color), expectedPixels);
        EXPECT_EQ(materials.GetLastRenderResult().DrawCount, 1u);
    }
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});
}

TEST(VulkanMaterialRendererTest, SkinsVerticesBeforeThePassesThatDrawThem)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();

    const ShaderLoader loader(context);
    MaterialSystem materials(context, {}, &loader);
    SSkeletalMeshRendererConfig config;
    config.SourceGeometry.VertexCapacity = 64;
    config.SourceGeometry.IndexCapacity = 64;
    config.FrameGeometry.VertexCapacity = 64;
    SkeletalMeshRenderer renderer(*context, materials, loader, config);

    const auto mesh = CreateSkeletalMesh();
    ASSERT_TRUE(mesh);
    const auto instance = SkeletalMeshInstance::Create(mesh);
    ASSERT_TRUE(instance);
    const auto lighting = CreateBlackLighting(context);
    const auto color = CreateColorTarget(context);
    const auto depth = CreateDepthTarget(context);

    for (const bool draws : { false, true })
    {
        SCOPED_TRACE(draws ? "Drawn" : "Not drawn");
        context->RenderFrame([&]
        {
            materials.BeginFrame();
            renderer.BeginFrame(CreateSceneView(PixelCamera()), lighting);
            EXPECT_TRUE(renderer.Render(*instance));

            RenderGraphBuilder graphBuilder(*context);
            renderer.AddPasses(graphBuilder);
            const auto target = graphBuilder.RegisterExternalImage("Color", color);
            const auto sceneDepth = graphBuilder.RegisterExternalImage(
                "Scene Depth",
                depth,
                ERGInitialContents::None
            );
            if (draws)
                materials.AddPasses(graphBuilder, { target }, sceneDepth);
            graphBuilder.MarkOutput(target);

            const auto graph = std::move(graphBuilder).Build();
            ASSERT_TRUE(graph);
            const auto passes = graph->GetPasses();
            ASSERT_EQ(passes.size(), draws ? 2u : 1u);
            EXPECT_EQ(passes[0].Culled, !draws);
            if (!draws) return;

            const auto waitsForSkinning = [](const auto& barrier)
            {
                return std::holds_alternative<SRGBufferHandle>(barrier.Resource) &&
                    barrier.Before == EResourceAccess::ShaderWriteCompute &&
                    barrier.After == EResourceAccess::VertexBuffer;
            };
            const auto barrierCount =
                std::ranges::count_if(passes[1].Barriers, waitsForSkinning);
            EXPECT_EQ(barrierCount, 1);
        });
        ASSERT_TRUE(context->RunRenderTaskAndWait([] {}));
        context->WaitDeviceIdle();
    }
}
