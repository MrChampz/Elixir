#pragma once

#include <Engine/Core/ValidationFlag.h>
#include <Engine/Renderer/RenderGraph/RenderGraph.h>

namespace Elixir::Renderer
{
    /**
     * @brief Detects incorrect use of the render graph API.
     *
     * Each check logs the error it finds. A check returns true when it finds no error or when
     * validation is disabled, so a true result does not prove that the use is correct. The
     * graph and its builder always perform the checks that prevent crashes and those that
     * barrier planning needs, such as missing accesses and duplicate declarations.
     *
     * The flag "RenderGraph.Validation" controls these checks.
     */
    class ELIXIR_API RenderGraphValidator final
    {
    public:
        RenderGraphValidator() = delete;

        /** @brief Enables render graph validation. Has no effect in Dist. */
        static void Enable();

        /** @brief Disables render graph validation. */
        static void Disable();

        /** @brief Checks whether render graph validation is enabled. */
        static bool IsEnabled();

        /**
         * @brief Checks that a buffer can hold contents.
         * @param name Diagnostic resource name.
         * @param buffer Buffer being registered.
         * @return False when validation finds an error.
         */
        static bool ValidateBuffer(std::string_view name, const Buffer& buffer);

        /**
         * @brief Checks that repeated registrations agree on the initial contents.
         * @param name Diagnostic resource name.
         * @param registered Contents given by the first registration.
         * @param requested Contents given by the repeated registration.
         * @return False when validation finds an error.
         */
        static bool ValidateInitialContents(
            std::string_view name,
            ERGInitialContents registered,
            ERGInitialContents requested
        );

        /**
         * @brief Checks that a pass does not combine a write with another access.
         * @param name Diagnostic pass name.
         * @param parameters Resources used by the pass.
         * @return False when validation finds an error.
         */
        static bool ValidatePassParameters(
            std::string_view name,
            const SRGPassParameters& parameters
        );

        /**
         * @brief Checks that the usages of an image allow an access.
         * @param pass Diagnostic pass name.
         * @param name Diagnostic resource name.
         * @param usage Usages of the image, or those that the graph deduces from the access.
         * @param access Access declared by the pass.
         * @return False when validation finds an error.
         */
        static bool ValidateImageAccess(
            std::string_view pass,
            std::string_view name,
            EImageUsage usage,
            EResourceAccess access
        );

        /**
         * @brief Checks that a pass can render to a whole image at once.
         *
         * Rendering covers one mip level of one array layer, but the graph tracks whole
         * images. It would cull passes that write the other levels and layers.
         *
         * @param pass Diagnostic pass name.
         * @param name Diagnostic resource name.
         * @param image Render target of the pass.
         * @return False when validation finds an error.
         */
        static bool ValidateRenderTarget(
            std::string_view pass,
            std::string_view name,
            const Image& image
        );

        /**
         * @brief Checks that a pass can use a whole image as its depth-stencil target.
         * @param pass Diagnostic pass name.
         * @param name Diagnostic resource name.
         * @param image Depth-stencil target of the pass.
         * @return False when validation finds an error.
         */
        static bool ValidateDepthStencil(
            std::string_view pass,
            std::string_view name,
            const Image& image
        );

        /**
         * @brief Checks that a target has the size of the first render target of its pass.
         * @param pass Diagnostic pass name.
         * @param name Diagnostic name of the target.
         * @param extent Size of the target.
         * @param referenceExtent Size of the first render target.
         * @return False when validation finds an error.
         */
        static bool ValidateTargetExtent(
            std::string_view pass,
            std::string_view name,
            const Extent2D& extent,
            const Extent2D& referenceExtent
        );

        /**
         * @brief Checks that the usages of a buffer allow an access.
         * @param pass Diagnostic pass name.
         * @param name Diagnostic resource name.
         * @param usage Usages of the buffer, or those that the graph deduces from the access.
         * @param access Access declared by the pass.
         * @return False when validation finds an error.
         */
        static bool ValidateBufferAccess(
            std::string_view pass,
            std::string_view name,
            EBufferUsage usage,
            EResourceAccess access
        );

        /**
         * @brief Checks that a buffer was created with the usage that external reads need.
         * @param name Diagnostic resource name.
         * @param buffer Buffer that passes read without declaring it.
         * @param access Reads that the passes can make.
         * @return False when validation finds an error.
         */
        static bool ValidateExternalAccess(
            std::string_view name,
            const Buffer& buffer,
            EResourceAccess access
        );

        /**
         * @brief Checks that a pass declared the image it is resolving.
         * @param pass Executing pass.
         * @param handle Image handle belonging to the same graph.
         * @return False when validation finds an error.
         */
        static bool ValidateDeclaredImage(const SRGPass& pass, SRGImageHandle handle);

        /**
         * @brief Checks that a pass declared the buffer it is resolving.
         * @param pass Executing pass.
         * @param handle Buffer handle belonging to the same graph.
         * @return False when validation finds an error.
         */
        static bool ValidateDeclaredBuffer(const SRGPass& pass, SRGBufferHandle handle);

    private:
        static ValidationFlag s_Flag;
    };
}
