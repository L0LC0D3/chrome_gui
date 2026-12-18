#include <chrome/controls/core/carousel.hpp>

#include <chrome/controls/core/draw.hpp>
#include <chrome/theme.hpp>

#include <algorithm>

namespace chrome
{
    bool carousel::add_item(const char* text) noexcept
    {
        if (text == nullptr || m_count == k_max_items)
            return false;
        m_items[m_count++] = text;
        if (m_count == 1)
            m_selected = 0;
        invalidate();
        return true;
    }

    carousel& carousel::clear_items() noexcept
    {
        m_count = 0;
        m_selected = k_none;
        invalidate();
        return *this;
    }

    carousel& carousel::select(std::int32_t index) noexcept
    {
        if (index >= 0 && index < static_cast<std::int32_t>(m_count) && index != m_selected)
        {
            m_selected = index;
            invalidate();
        }
        return *this;
    }

    control_size carousel::preferred_size(void*) const noexcept
    {
        return {draw::px(m_width), draw::px(28)};
    }

    void carousel::paint(void* dc) const noexcept
    {
        const auto& box = area();
        const auto& colours = theme();
        const bool active = enabled() && m_count > 1;
        const auto face = blend_colour(colours.panel, 0, active && pressed() ? 0.32f : 0.16f);
        const auto edge = active && focused() ? colours.accent : blend_colour(face, colours.text_dim, active && hot() ? 0.7f : 0.3f);
        draw::rounded(dc, box, 4, face, edge);
        const auto side = std::min(draw::px(28), box.width / 4);
        draw::text(dc, {box.x + side, box.y, box.width - 2 * side, box.height},
            selected_text(), enabled() ? colours.text : colours.text_dim, draw::text_center | draw::text_ellipsis);
        if (m_count < 2)
            return;

        const float cy = box.y + box.height * 0.5f;
        const float radius = std::min(side * 0.2f, static_cast<float>(draw::px(4)));
        for (const int direction : {-1, 1})
        {
            const float cx = box.x + (direction < 0 ? side * 0.5f : box.width - side * 0.5f);
            const float dx = direction * radius * 0.5f;
            const draw::point points[] = {{cx - dx, cy - radius}, {cx + dx, cy}, {cx - dx, cy + radius}};
            const auto ink = active && hot() && direction == m_direction ? colours.accent : colours.text_dim;
            draw::polyline(dc, points, 3, ink, 1.5f);
        }
    }

    bool carousel::on_move(std::int32_t x, std::int32_t) noexcept
    {
        const auto previous = m_direction;
        m_direction = x < area().x + area().width / 2 ? -1 : 1;
        return previous != m_direction;
    }

    bool carousel::on_key(std::uint32_t key, bool ctrl, bool shift, bool alt) noexcept
    {
        if (ctrl || alt || shift || !enabled() || m_count < 2)
            return false;
        if (key == 0x25) // Left
            step(-1);
        else if (key == 0x27 || key == 13 || key == 32) // Right, Enter or Space
            step(1);
        else
            return false;
        return true;
    }

    void carousel::step(std::int32_t direction) noexcept
    {
        if (!enabled() || m_count < 2)
            return;
        const auto count = static_cast<std::int32_t>(m_count);
        select((m_selected + direction + count) % count);
        if (m_handler != nullptr)
            m_handler(m_user, *this);
    }
}
