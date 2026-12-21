#pragma once

#include <chrome/controls/core/draw_canvas.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d2d1.h>

namespace chrome::draw::direct2d
{
    class canvas final : public shape_canvas
    {
    public:
        canvas(ID2D1RenderTarget& target, ID2D1Factory& factory, ID2D1SolidColorBrush& brush, ID2D1StrokeStyle& stroke) noexcept;
        void rounded(const dock_rect& area, float radius, std::uint32_t face, std::uint32_t edge) noexcept override;
        void outline(const dock_rect& area, float radius, std::uint32_t colour, float width) noexcept override;
        void shadow(const dock_rect& area, std::int32_t radius, std::int32_t spread, std::int32_t drop, float strength) noexcept override;
        void gradient(const dock_rect& area, std::int32_t radius, std::uint32_t top, std::uint32_t bottom, std::uint32_t edge, bool light) noexcept override;
        void ellipse(const dock_rect& area, std::uint32_t face, std::uint32_t edge) noexcept override;
        void disc(float x, float y, float radius, std::uint32_t face, std::uint32_t edge, float width) noexcept override;
        void polygon(const point* points, std::uint32_t count, std::uint32_t colour) noexcept override;
        void polyline(const point* points, std::uint32_t count, std::uint32_t colour, float width) noexcept override;
        [[nodiscard]] bool ok() const noexcept { return m_ok; }

    private:
        ID2D1RenderTarget& m_target;
        ID2D1Factory& m_factory;
        ID2D1SolidColorBrush& m_brush;
        ID2D1StrokeStyle& m_stroke;
        bool m_ok{true};
        void path(const point* points, std::uint32_t count, std::uint32_t colour, float width, bool closed) noexcept;
    };

    struct gpu_surface;
    [[nodiscard]] bool gpu_available() noexcept;
    [[nodiscard]] bool gpu_begin_frame(HDC dc, std::int32_t width, std::int32_t height, std::uint32_t background) noexcept;
    [[nodiscard]] bool gpu_end_frame() noexcept;
    void gpu_fail_frame() noexcept;
    [[nodiscard]] bool gpu_active(HDC dc) noexcept;
    [[nodiscard]] canvas* gpu_canvas(HDC dc) noexcept;
    void gpu_clip(HDC dc, const dock_rect& area) noexcept;
    void gpu_unclip(HDC dc) noexcept;
    void gpu_fill(HDC dc, const dock_rect& area, std::uint32_t colour) noexcept;
    [[nodiscard]] bool gpu_image(HDC dc, const dock_rect& area, const std::uint8_t* pixels, std::uint32_t width, std::uint32_t height) noexcept;
    [[nodiscard]] bool gpu_text(HDC dc, const dock_rect& area, const wchar_t* text, std::int32_t length, std::uint32_t colour, UINT format) noexcept;
    [[nodiscard]] bool gpu_surface_ready(gpu_surface* surface) noexcept;
    void gpu_release_surface(gpu_surface*& surface) noexcept;
    [[nodiscard]] bool gpu_begin_surface(HDC dc, gpu_surface*& surface, std::int32_t width, std::int32_t height, std::int32_t origin_y) noexcept;
    void gpu_end_surface() noexcept;
    void gpu_clear_surface(HDC dc) noexcept;
    void gpu_draw_surface(HDC dc, gpu_surface* surface, const dock_rect& destination, const dock_rect& source) noexcept;
    [[nodiscard]] canvas* gpu_begin_layer(HDC dc, std::int32_t width, std::int32_t height) noexcept;
    void gpu_end_layer(HDC dc, const dock_rect& destination) noexcept;

}
