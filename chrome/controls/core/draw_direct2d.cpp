#include <chrome/controls/core/draw_direct2d.hpp>

#include <algorithm>
#include <cmath>

namespace chrome::draw::direct2d
{
    namespace
    {
        template<class T>
        void release(T*& object) noexcept
        {
            if (object != nullptr)
                object->Release();
            object = nullptr;
        }

        [[nodiscard]] D2D1_COLOR_F colour_of(std::uint32_t colour, float alpha = 1.0f) noexcept
        {
            return D2D1::ColorF(colour, alpha);
        }

        [[nodiscard]] D2D1_ROUNDED_RECT rounded_box(const dock_rect& area, float radius) noexcept
        {
            const float left = static_cast<float>(area.x) + 0.5f;
            const float top = static_cast<float>(area.y) + 0.5f;
            const float w = std::max(static_cast<float>(area.width) - 1.0f, 0.0f);
            const float h = std::max(static_cast<float>(area.height) - 1.0f, 0.0f);
            const float r = std::clamp(radius, 0.0f, std::min(w, h) * 0.5f);
            return D2D1::RoundedRect(D2D1::RectF(left, top, left + w, top + h), r, r);
        }

    }

    canvas::canvas(ID2D1RenderTarget& target, ID2D1Factory& factory, ID2D1SolidColorBrush& brush, ID2D1StrokeStyle& stroke) noexcept
        : m_target(target), m_factory(factory), m_brush(brush), m_stroke(stroke)
    {
    }

    void canvas::rounded(const dock_rect& area, float radius, std::uint32_t face, std::uint32_t edge) noexcept
    {
        const auto box = rounded_box(area, radius);
        m_brush.SetColor(colour_of(face));
        m_target.FillRoundedRectangle(box, &m_brush);
        m_brush.SetColor(colour_of(edge));
        m_target.DrawRoundedRectangle(box, &m_brush);
    }

    void canvas::outline(const dock_rect& area, float radius, std::uint32_t colour, float width) noexcept
    {
        m_brush.SetColor(colour_of(colour));
        m_target.DrawRoundedRectangle(rounded_box(area, radius), &m_brush, width);
    }

    void canvas::shadow(const dock_rect& area, std::int32_t radius, std::int32_t spread, std::int32_t drop, float strength) noexcept
    {
        const auto reach = px(spread);
        const auto steps = std::min(reach, 12);
        for (std::int32_t i = steps; i >= 1; --i)
        {
            const float t = static_cast<float>(i) / static_cast<float>(steps);
            auto box = expand_bounds(area, reach * i / steps);
            box.y += px(drop);
            const float weight = (1.0f - t) * (1.0f - t) + 0.02f;
            const auto alpha = static_cast<BYTE>(std::clamp(strength * 255.0f * weight * 6.0f / static_cast<float>(steps), 0.0f, 255.0f));
            m_brush.SetColor(colour_of(0, static_cast<float>(alpha) / 255.0f));
            m_target.FillRoundedRectangle(rounded_box(box, static_cast<float>(px(radius) + reach * i / steps)), &m_brush);
        }
    }

    void canvas::gradient(const dock_rect& area, std::int32_t radius, std::uint32_t top, std::uint32_t bottom, std::uint32_t edge, bool light) noexcept
    {
        const D2D1_GRADIENT_STOP stops[]{{0.0f, colour_of(top)}, {1.0f, colour_of(bottom)}};
        ID2D1GradientStopCollection* collection = nullptr;
        ID2D1LinearGradientBrush* brush = nullptr;
        const auto properties = D2D1::LinearGradientBrushProperties(D2D1::Point2F(static_cast<float>(area.x), static_cast<float>(area.y)),
            D2D1::Point2F(static_cast<float>(area.x), static_cast<float>(area.y + area.height)));
        if (FAILED(m_target.CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &collection)) ||
            FAILED(m_target.CreateLinearGradientBrush(properties, collection, &brush)))
        {
            release(brush);
            release(collection);
            m_ok = false;
            return;
        }
        const auto box = rounded_box(area, static_cast<float>(px(radius)));
        m_target.FillRoundedRectangle(box, brush);
        release(brush);
        release(collection);
        m_brush.SetColor(colour_of(edge));
        m_target.DrawRoundedRectangle(box, &m_brush);
        if (light)
        {
            const float inset = static_cast<float>(px(radius)) * 0.8f + 1.0f;
            const float y = static_cast<float>(area.y) + 1.5f;
            m_brush.SetColor(colour_of(0xFFFFFF, 60.0f / 255.0f));
            m_target.DrawLine(D2D1::Point2F(static_cast<float>(area.x) + inset, y),
                D2D1::Point2F(static_cast<float>(area.x + area.width) - inset, y), &m_brush);
        }
    }

    void canvas::ellipse(const dock_rect& area, std::uint32_t face, std::uint32_t edge) noexcept
    {
        const auto box = D2D1::Ellipse(D2D1::Point2F(area.x + area.width * 0.5f, area.y + area.height * 0.5f),
            std::max((area.width - 1) * 0.5f, 0.0f), std::max((area.height - 1) * 0.5f, 0.0f));
        m_brush.SetColor(colour_of(face));
        m_target.FillEllipse(box, &m_brush);
        m_brush.SetColor(colour_of(edge));
        m_target.DrawEllipse(box, &m_brush);
    }

    void canvas::disc(float x, float y, float radius, std::uint32_t face, std::uint32_t edge, float width) noexcept
    {
        const float r = std::max(radius - width * 0.5f, 0.5f);
        const auto shape = D2D1::Ellipse(D2D1::Point2F(x, y), r, r);
        m_brush.SetColor(colour_of(face));
        m_target.FillEllipse(shape, &m_brush);
        if (width > 0.0f)
        {
            m_brush.SetColor(colour_of(edge));
            m_target.DrawEllipse(shape, &m_brush, width);
        }
    }

    void canvas::path(const point* points, std::uint32_t count, std::uint32_t colour, float width, bool closed) noexcept
    {
        ID2D1PathGeometry* geometry = nullptr;
        ID2D1GeometrySink* sink = nullptr;
        if (FAILED(m_factory.CreatePathGeometry(&geometry)) || FAILED(geometry->Open(&sink)))
        {
            release(sink);
            release(geometry);
            m_ok = false;
            return;
        }
        sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
        sink->BeginFigure(D2D1::Point2F(points[0].x, points[0].y), closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
        for (std::uint32_t i = 1; i < std::min(count, 64u); ++i)
            sink->AddLine(D2D1::Point2F(points[i].x, points[i].y));
        sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
        if (SUCCEEDED(sink->Close()))
        {
            m_brush.SetColor(colour_of(colour));
            if (closed)
                m_target.FillGeometry(geometry, &m_brush);
            else
                m_target.DrawGeometry(geometry, &m_brush, width, &m_stroke);
        }
        else
            m_ok = false;
        release(sink);
        release(geometry);
    }

    void canvas::polygon(const point* points, std::uint32_t count, std::uint32_t colour) noexcept
    {
        if (count >= 3)
            path(points, count, colour, 0.0f, true);
    }

    void canvas::polyline(const point* points, std::uint32_t count, std::uint32_t colour, float width) noexcept
    {
        if (count == 2)
        {
            m_brush.SetColor(colour_of(colour));
            m_target.DrawLine(D2D1::Point2F(points[0].x, points[0].y), D2D1::Point2F(points[1].x, points[1].y), &m_brush, width, &m_stroke);
        }
        else if (count > 2)
            path(points, count, colour, width, false);
    }
}
