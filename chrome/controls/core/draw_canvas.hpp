#pragma once

#include <chrome/controls/core/draw.hpp>

namespace chrome::draw
{
    // Geometry is expressed in panel pixels. A backend can draw it to a window or an offscreen surface.
    class shape_canvas
    {
    public:
        virtual ~shape_canvas() = default;
        virtual void rounded(const dock_rect& area, float radius, std::uint32_t face, std::uint32_t edge) noexcept = 0;
        virtual void outline(const dock_rect& area, float radius, std::uint32_t colour, float width) noexcept = 0;
        virtual void shadow(const dock_rect& area, std::int32_t radius, std::int32_t spread, std::int32_t drop, float strength) noexcept = 0;
        virtual void gradient(const dock_rect& area, std::int32_t radius, std::uint32_t top, std::uint32_t bottom, std::uint32_t edge, bool light) noexcept = 0;
        virtual void ellipse(const dock_rect& area, std::uint32_t face, std::uint32_t edge) noexcept = 0;
        virtual void disc(float x, float y, float radius, std::uint32_t face, std::uint32_t edge, float width) noexcept = 0;
        virtual void polygon(const point* points, std::uint32_t count, std::uint32_t colour) noexcept = 0;
        virtual void polyline(const point* points, std::uint32_t count, std::uint32_t colour, float width) noexcept = 0;
    };

    [[nodiscard]] dock_rect expand_bounds(const dock_rect& area, std::int32_t margin) noexcept;
}
