#include "epch.h"
#include "TextRenderPass.h"

#include <Engine/Font/FontManager.h>
#include <Engine/Graphics/Pipeline/PipelineBuilder.h>
#include <Engine/Graphics/SamplerBuilder.h>

namespace Elixir::GUI
{
    TextRenderPass::TextRenderPass(
        const GraphicsContext* context,
        const ShaderLoader* shaderLoader,
        const float dpiScale,
        const Ref<UniformBuffer>& perFrameCB
    ) : m_GeometrySlots(*context),
        m_DPIScale(dpiScale),
        m_PerFrameConstantBuffer(perFrameCB),
        m_GraphicsContext(context)
    {
        EE_CORE_TRACE("Initializing GUI: TextRenderPass.")

        InitRenderPass(shaderLoader);

        if (!m_Shader || !m_Pipeline)
            return;

        BindShaderParameters();
    }

    void TextRenderPass::BeginFrame()
    {
        m_Quads.clear();
    }

    void TextRenderPass::EndFrame()
    {
        m_GeometrySlots.MarkChanged();
    }

    uint32_t TextRenderPass::AppendRange(const std::span<const SDrawCommand> commands)
    {
        if (!m_Shader || !m_Pipeline) return 0;

        const auto firstInstance = (uint32_t)m_Quads.size();

        for (const auto& drawCmd : commands)
            BuildTextGeometry(drawCmd);

        return firstInstance;
    }

    void TextRenderPass::Bind(const Ref<CommandBuffer>& cmd)
    {
        m_CanRender = false;
        if (!m_Shader || !m_Pipeline) return;
        m_Pipeline->Bind(cmd);
        auto* geometry = m_GeometrySlots.UpdateCurrent([this](SGeometryBuffer& slot)
        {
            if (m_Quads.empty())
                return true;

            if (!slot.Buffer || m_Quads.size() > slot.Capacity)
            {
                const size_t capacity = GrowBufferCapacity(slot.Capacity, m_Quads.size());

                auto buffer = DynamicVertexBuffer::Create(
                    m_GraphicsContext,
                    capacity * sizeof(SQuad)
                );

                if (!buffer || !buffer->IsValid())
                {
                    EE_CORE_ERROR("Failed to allocate GUI geometry buffer.")
                    return false;
                }

                buffer->SetLayout(m_BufferLayout);

                // The current slot's fence has completed; its previous buffer can be released.
                slot.Buffer = std::move(buffer);
                slot.Capacity = capacity;
            }

            slot.Buffer->UpdateData(m_Quads.data(), m_Quads.size() * sizeof(SQuad));

            return true;
        });

        m_CanRender = geometry && geometry->Buffer;

        if (m_CanRender)
            geometry->Buffer->Bind(cmd);
    }

    void TextRenderPass::Render(
        const Ref<CommandBuffer>& cmd,
        const uint32_t firstInstance,
        const uint32_t instanceCount
    )
    {
        if (!m_CanRender) return;
        cmd->Draw(6, instanceCount, 0, firstInstance);
    }

    bool TextRenderPass::HasData() const
    {
        return !m_Quads.empty();
    }

    void TextRenderPass::Clear()
    {
        m_Quads.clear();
    }

    uint32_t TextRenderPass::GetInstanceCount() const
    {
        return (uint32_t)m_Quads.size();
    }

    EDrawCommandType TextRenderPass::GetHandleType() const
    {
        return EDrawCommandType::Text;
    }

    void TextRenderPass::InitRenderPass(const ShaderLoader* shaderLoader)
    {
        const BufferLayout bufferLayout({
            {
                {
                    { EDataType::Float2, "Position"        },
                    { EDataType::Float2, "Size"             },
                    { EDataType::Float4, "TexCoords"        },
                    { EDataType::Float4, "Color"            },
                    { EDataType::UInt,   "AtlasIndex"       },
                    { EDataType::Float2, "UnitRange"        },
                    { EDataType::Float4, "ClipRect"      },
                    { EDataType::Float4, "RoundedClipRect"  },
                    { EDataType::Float4, "ClipCornerRadius" },
                },
                EInputRate::Instance
            }
        });

        m_Shader = shaderLoader->LoadShader("./Shaders/", "Text");
        if (!m_Shader)
        {
            EE_CORE_ERROR("Could not load the Text shader; disabling the GUI text pass.");
            return;
        }

        PipelineBuilder builder;
        builder.SetShader(m_Shader);
        builder.SetInputTopology(EPrimitiveTopology::TriangleList);
        builder.SetPolygonMode(EPolygonMode::Fill);
        builder.SetCullMode(ECullMode::Back, EFrontFace::CounterClockwise);
        builder.EnableAlphaBlending();
        builder.DisableDepthTest();
        builder.AddRenderTarget({ .Format = EImageFormat::R8G8B8A8_SRGB });
        builder.SetBufferLayout(bufferLayout);
        m_Pipeline = builder.Build(m_GraphicsContext);

        m_Quads.reserve(MAX_CHARACTERS);
        m_BufferLayout = bufferLayout;
    }

    void TextRenderPass::BindShaderParameters() const
    {
        m_Shader->BindConstantBuffer("cbPerFrame", m_PerFrameConstantBuffer);
        m_Shader->BindImageSet("atlases", FontManager::GetAtlasesImageSet());

        const auto sampler = SamplerBuilder()
            .SetMagFilter(ESamplerFilter::Linear)
            .SetMinFilter(ESamplerFilter::Linear)
            .SetAddressModeU(ESamplerAddressMode::ClampToEdge)
            .SetAddressModeV(ESamplerAddressMode::ClampToEdge)
            .Build(m_GraphicsContext);
        m_Shader->BindSampler("atlasSampler", sampler);
    }

    void TextRenderPass::BuildTextGeometry(const SDrawCommand& cmd)
    {
        const auto font = cmd.Font;

        const float ascenderY = font->GetAscenderY();
        const float scale = font->GetScale();
        const float lineHeight = FontManager::GetLineHeight(font, cmd.FontSize);

        float cursorX = cmd.Geometry.Position.x;
        const size_t lineCount = std::count(cmd.Text.begin(), cmd.Text.end(), '\n') + 1;
        const float textHeight = lineHeight * lineCount;
        float cursorY = cmd.Geometry.Position.y + (cmd.Geometry.Size.y - textHeight) * 0.5f;

        int i = 0;
        while (i < (int)cmd.Text.size())
        {
            const auto charLen = UTF8::UTF8CharLength(cmd.Text[i]);
            const auto codepoint = UTF8::UTF8ToCodepoint(cmd.Text, i);

            if (codepoint == '\n') {
                cursorX = cmd.Geometry.Position.x;
                cursorY += lineHeight;
                i += charLen;
                continue;
            }

            auto glyph = font->GetGlyph(codepoint);

            if (glyph.has_value() && glyph.value().PlaneBounds.has_value())
            {
                SDrawCommand charCmd = cmd;

                const auto& planeBounds = glyph.value().PlaneBounds.value();

                const float glyphWidth = planeBounds.Size.x - planeBounds.Position.x;
                const float glyphHeight = planeBounds.Size.y - planeBounds.Position.y;

                const float bearingX = planeBounds.Position.x;
                const float bearingY = planeBounds.Size.y;

                charCmd.Geometry.Position.x = cursorX + scale * bearingX * cmd.FontSize;
                charCmd.Geometry.Position.y = cursorY + scale * (ascenderY - bearingY) * cmd.FontSize;
                charCmd.Geometry.Size.x     = glyphWidth * scale * cmd.FontSize;
                charCmd.Geometry.Size.y     = glyphHeight * scale * cmd.FontSize;

                const auto& atlasBounds = glyph.value().AtlasBounds.value();

                glm::vec2 texCoordMin = atlasBounds.Position;
                glm::vec2 texCoordMax = atlasBounds.Size;

                const auto atlas = font->GetAtlas();
                const float texelWidth = 1.0f / atlas.Info.Width;
                const float texelHeight = 1.0f / atlas.Info.Height;
                texCoordMin *= glm::vec2(texelWidth, texelHeight);
                texCoordMax *= glm::vec2(texelWidth, texelHeight);

                charCmd.TexCoords.Position = texCoordMin;
                charCmd.TexCoords.Size     = texCoordMax;

                charCmd.TexCoords.Position.y = 1.0f - charCmd.TexCoords.Position.y;
                charCmd.TexCoords.Size.y = 1.0f - charCmd.TexCoords.Size.y;

                BuildTextureGeometry(charCmd);
                cursorX += scale * glyph->Advance * cmd.FontSize;
            }
            i += charLen;
        }
    }

    void TextRenderPass::BuildTextureGeometry(const SDrawCommand& cmd)
    {
        const SQuad quad = {
            .Position = cmd.Geometry.Position * m_DPIScale,
            .Size = cmd.Geometry.Size * m_DPIScale,
            .TexCoords = cmd.TexCoords,
            .Color = cmd.Color,
            .AtlasIndex = cmd.Font->GetAtlasHandle().Index,
            .UnitRange = cmd.Font->GetUnitRange(),
            .ClipRect = cmd.ClipRect.IsValid()
                ? cmd.ClipRect * m_DPIScale
                : cmd.ClipRect,
            .RoundedClipRect = cmd.RoundedClipRect * m_DPIScale,
            .ClipCornerRadius = cmd.ClipCornerRadius * m_DPIScale,
        };

        m_Quads.push_back(quad);
    }
}
