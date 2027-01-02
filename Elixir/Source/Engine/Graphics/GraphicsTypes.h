#pragma once

#include <glm/vec4.hpp>

namespace Elixir
{
    class Image;
    class Buffer;

    enum class EPrimitiveTopology : uint8_t
    {
        PointList = 0,
        LineList,
        LineStrip,
        TriangleList,
        TriangleStrip,
        TriangleFan,
        LineListWithAdjacency,
        LineStripWithAdjacency,
        TriangleListWithAdjacency,
        TriangleStripWithAdjacency,
        PatchList
    };

    enum class EPolygonMode : uint8_t
    {
        Fill = 0,
        Line,
        Point
    };

    enum class ECullMode : uint8_t
    {
        None = 0,
        Front,
        Back,
        FrontAndBack
    };

    GENERATE_ENUM_CLASS_OPERATORS(ECullMode)

    enum class EFrontFace : uint8_t
    {
        CounterClockwise = 0,
        Clockwise
    };

    enum class ESampleCount : uint8_t
    {
        _1 = 0, _2, _4, _8, _16, _32, _64
    };

    GENERATE_ENUM_CLASS_OPERATORS(ESampleCount)

    typedef uint32_t SampleMask;

    enum class ELogicOp : uint8_t
    {
        Clear = 0,
        And,
        AndReverse,
        Copy,
        AndInverted,
        NoOp,
        Xor,
        Or,
        Nor,
        Equivalent,
        Invert,
        OrReverse,
        CopyInverted,
        OrInverted,
        Nand,
        Set
    };

    enum class EBlendOp : uint8_t
    {
        Add = 0,
        Subtract,
        ReverseSubtract,
        Min,
        Max
    };

    enum class EBlendFactor : uint8_t
    {
        Zero = 0,
        One,
        SrcColor,
        OneMinusSrcColor,
        DstColor,
        OneMinusDstColor,
        SrcAlpha,
        OneMinusSrcAlpha,
        DstAlpha,
        OneMinusDstAlpha,
        ConstantColor,
        OneMinusConstantColor,
        ConstantAlpha,
        OneMinusConstantAlpha,
        SrcAlphaSaturate,
        Src1Color,
        OneMinusSrc1Color,
        Src1Alpha,
        OneMinusSrc1Alpha,
    };

    enum class EColorComponent : uint8_t
    {
        R = 0, G, B, A
    };

    GENERATE_ENUM_CLASS_OPERATORS(EColorComponent)

    enum class ECompareOp : uint8_t
    {
        Never = 0,
        Less,
        Equal,
        LessOrEqual,
        Greater,
        NotEqual,
        GreaterOrEqual,
        Always
    };

    enum class EStencilOp : uint8_t
    {
        Keep = 0,
        Zero,
        Replace,
        IncrementAndClamp,
        DecrementAndClamp,
        Invert,
        IncrementAndWrap,
        DecrementAndWrap
    };

    enum class EShaderStage : uint8_t
    {
        None        = 0,
        Vertex      = 1 << 0,
        Hull        = 1 << 1,
        Domain      = 1 << 2,
        Geometry    = 1 << 3,
        Pixel       = 1 << 4,
        Compute     = 1 << 5,
        Graphics    = Vertex | Hull | Domain | Geometry | Pixel,
        All         = Graphics | Compute,
        Count       = 6,
    };

    GENERATE_ENUM_CLASS_OPERATORS(EShaderStage)

    enum class EPipelineStage : uint32_t
    {
        None = 0,
        TopOfPipe           = 1 << 0,
        DrawIndirect        = 1 << 1,
        VertexInput         = 1 << 2,
        VertexShader        = 1 << 3,
        HullShader          = 1 << 4,
        DomainShader        = 1 << 5,
        GeometryShader      = 1 << 6,
        PixelShader         = 1 << 7,
        ComputeShader       = 1 << 8,
        AllTransfer         = 1 << 9,
        Transfer            = 1 << 10,
        BottomOfPipe        = 1 << 11
    };

    GENERATE_ENUM_CLASS_OPERATORS(EPipelineStage)

    enum class EPipelineAccess : uint32_t
    {
        None = 0,
        IndirectCommandRead             = 1 << 0,
        IndexRead                       = 1 << 1,
        VertexAttributeRead             = 1 << 2,
        UniformRead                     = 1 << 3,
        InputAttachmentRead             = 1 << 4,
        ShaderRead                      = 1 << 5,
        ShaderWrite                     = 1 << 6,
        ColorAttachmentRead             = 1 << 7,
        ColorAttachmentWrite            = 1 << 8,
        DepthStencilAttachmentRead      = 1 << 9,
        DepthStencilAttachmentWrite     = 1 << 10,
        TransferRead                    = 1 << 11,
        TransferWrite                   = 1 << 12,
        HostRead                        = 1 << 13,
        HostWrite                       = 1 << 14,
        MemoryRead                      = 1 << 15,
        MemoryWrite                     = 1 << 16,
        ShaderSampledRead               = 1 << 17,
        ShaderStorageRead               = 1 << 18,
        ShaderStorageWrite              = 1 << 19,
    };

    GENERATE_ENUM_CLASS_OPERATORS(EPipelineAccess)

    /**
     * @brief Describes where and how the GPU accesses a resource.
     *
     * Read accesses can be combined. A write access must be used alone.
     * When adding a write access, also add it to Graphics::Utils::IsWriteAccess.
     */
    enum class EResourceAccess : uint32_t
    {
        None                = 0,

        /** Any earlier access. Describes a resource whose previous use is not known. */
        Unknown             = 1 << 0,

        IndirectBuffer      = 1 << 1,
        VertexBuffer        = 1 << 2,
        IndexBuffer         = 1 << 3,
        ConstantBuffer      = 1 << 4,

        /** Sampled or storage reads in any graphics shader. */
        ShaderReadGraphics  = 1 << 5,

        /** Sampled or storage reads in a compute shader. */
        ShaderReadCompute   = 1 << 6,

        /** Storage writes in any graphics shader. The shader can also read the resource. */
        ShaderWriteGraphics = 1 << 7,

        /** Storage writes in a compute shader. The shader can also read the resource. */
        ShaderWriteCompute  = 1 << 8,

        /** Color output, including blending with the current contents. */
        RenderTarget        = 1 << 9,

        /** Depth and stencil tests that do not change the contents. */
        DepthStencilRead    = 1 << 10,

        /** Depth and stencil tests that can change the contents. */
        DepthStencilWrite   = 1 << 11,

        TransferSrc         = 1 << 12,
        TransferDst         = 1 << 13
    };

    GENERATE_ENUM_CLASS_OPERATORS(EResourceAccess)

    /** @brief Orders the accesses to one resource. */
    struct SBarrier
    {
        /** Image or buffer whose accesses are ordered. Must not be null. */
        std::variant<Image*, Buffer*> Resource;

        /** Accesses that must finish first. */
        EResourceAccess Before = EResourceAccess::Unknown;

        /** Accesses that must wait. Cannot be None or Unknown. */
        EResourceAccess After = EResourceAccess::None;
    };

    enum class EIndexType
    {
        UInt16, UInt32
    };

    typedef uint64_t BufferAddress;

    enum class EBufferUsage : uint32_t
    {
        TransferSrc				= 0x00000001,
        TransferDst				= 0x00000002,
        UniformTexelBuffer	    = 0x00000004,
        StorageTexelBuffer		= 0x00000008,
        UniformBuffer			= 0x00000010,
        StorageBuffer	        = 0x00000020,
        IndexBuffer		        = 0x00000040,
        VertexBuffer			= 0x00000080,
        IndirectBuffer			= 0x00000100,
        ShaderDeviceAddress		= 0x00020000
    };

    GENERATE_ENUM_CLASS_OPERATORS(EBufferUsage)

    struct SBufferCopy
    {
        size_t SrcOffset = 0;
        size_t DstOffset = 0;
        size_t Size = 0;

        static SBufferCopy Default(const size_t size = 0)
        {
            return { .Size = size };
        }
    };

    /** @brief Selects what happens to the contents of an image when rendering begins. */
    enum class ELoadAction : uint8_t
    {
        /** Keeps the existing contents. */
        Load,

        /** Replaces the contents with a clear value. */
        Clear,

        /** Discards the contents. Pixels that rendering does not cover are undefined. */
        NoAction
    };

    /** Maximum number of render targets that one draw can write. */
    constexpr uint32_t MAX_RENDER_TARGETS = 8;

    /** @brief Describes an image that receives color output. */
    struct SRenderTarget
    {
        /** Image receiving color output. */
        Ref<Image> Image;

        /** What happens to the existing contents of the image. */
        ELoadAction LoadAction = ELoadAction::Load;

        /** Linear RGBA color used only by ELoadAction::Clear. */
        glm::vec4 ClearColor{ 0.0f };
    };

    /** @brief Describes what rendering can do with its depth-stencil target. */
    enum class EDepthStencilAccess : uint8_t
    {
        /** Draws can test and write depth and stencil. */
        Write,

        /**
         * Draws only test depth and stencil, so shaders can sample them meanwhile. Requires
         * ELoadAction::Load, and pipelines that write neither.
         */
        Read
    };

    struct SRenderingInfo
    {
        /**
         * Images receiving color output, at most MAX_RENDER_TARGETS. The pixel shader writes
         * SV_Target0 to the first, SV_Target1 to the second, and so on. Can be empty when
         * DepthStencil is set.
         */
        std::vector<SRenderTarget> RenderTargets;

        /** Optional image used for depth and stencil testing. */
        Ref<Image> DepthStencil = nullptr;

        /** What happens to the existing depth and stencil. Ignored without a target. */
        ELoadAction DepthLoadAction = ELoadAction::Clear;

        /** What draws can do with depth and stencil. Ignored without a target. */
        EDepthStencilAccess DepthStencilAccess = EDepthStencilAccess::Write;

        /**
         * Depth used only by ELoadAction::Clear, which also clears stencil to zero. Cameras
         * give a depth of zero to the far plane.
         */
        float ClearDepth = 0.0f;

        /** Area to render, which must fit in every target. */
        Extent2D RenderArea;
    };
}
