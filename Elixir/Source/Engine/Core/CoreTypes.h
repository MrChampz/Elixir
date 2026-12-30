#pragma once

#include <glm/vec2.hpp>

namespace Elixir
{
    typedef struct Offset2D
    {
        /** Horizontal and vertical offsets. */
        int32_t X, Y;

        Offset2D() = default;
        Offset2D(const int32_t x, const int32_t y) : X(x), Y(y) {}
        Offset2D(const Offset2D& offset) : X(offset.X), Y(offset.Y) {}
    } Offset2D;

    typedef struct Offset3D
    {
        /** Horizontal, vertical, and depth offsets. */
        int32_t X, Y, Z;

        Offset3D() = default;
        Offset3D(const int32_t x, const int32_t y, const int32_t z) : X(x), Y(y), Z(z) {}
        Offset3D(const Offset3D& offset) : X(offset.X), Y(offset.Y), Z(offset.Z) {}

    } Offset3D;

    struct Extent3D;

    typedef struct Extent2D
    {
        /** Horizontal and vertical sizes. */
        uint32_t Width, Height;

        Extent2D() = default;
        Extent2D(const uint32_t width, const uint32_t height) : Width(width), Height(height) {}
        Extent2D(const Extent3D& extent);

        Extent2D(const Extent2D& extent) : Width(extent.Width), Height(extent.Height) {}

        bool operator==(const Extent2D& other) const
        {
            return Width == other.Width && Height == other.Height;
        }
    } Extent2D;

    typedef struct Extent3D
    {
        /** Horizontal, vertical, and depth sizes. */
        uint32_t Width, Height, Depth;

        Extent3D() = default;

        Extent3D(const uint32_t width, const uint32_t height, const uint32_t depth)
            : Width(width), Height(height), Depth(depth) {
        }

        Extent3D(const Extent2D& extent)
            : Width(extent.Width), Height(extent.Height), Depth(1) {}

        Extent3D(const Extent3D& extent)
            : Width(extent.Width), Height(extent.Height), Depth(extent.Depth) {}

        bool operator==(const Extent3D& other) const
        {
            return Width == other.Width && Height == other.Height && Depth == other.Depth;
        }
    } Extent3D;

    inline Extent2D::Extent2D(const Extent3D& extent)
        : Width(extent.Width), Height(extent.Height) {}

    typedef struct Rect2D
    {
        /** Position of the corner with the lowest coordinates. */
        Offset2D Offset = { 0, 0 };

        /** Size of the rectangle. */
        Extent2D Extent = { 0, 0 };
    } Rect2D;

    typedef struct Viewport
    {
        /** Position of the viewport corner, in pixels. */
        float X, Y;

        /** Size of the viewport, in pixels. */
        float Width, Height;

        /** Range of depth values that the viewport maps to. */
        float MinDepth, MaxDepth;
    } Viewport;
}