#include <chrome/controls/property/array_field.hpp>

#include <chrome/controls/core/draw.hpp>
#include <chrome/theme.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace chrome
{
    namespace
    {
        // Gaps around the box and between it and the header, the inset of the rows, the footer with its buttons, the
        // handle and the count, at 96 dpi.
        constexpr std::int32_t k_gap = 2;
        constexpr std::int32_t k_inset = 3;
        constexpr std::int32_t k_radius = 3;
        constexpr std::int32_t k_footer = 20;
        constexpr std::int32_t k_button = 26;
        constexpr std::int32_t k_handle = 12;
        constexpr std::int32_t k_handle_left = 6;
        constexpr std::int32_t k_text_left = 22;
        constexpr std::int32_t k_arrow = 16;
        // How far a handle moves before it drags.
        constexpr std::int32_t k_drag_start = 3;

        constexpr std::uint32_t k_key_enter = 0x0D;
        constexpr std::uint32_t k_key_escape = 0x1B;
        constexpr std::uint32_t k_key_space = 0x20;
        constexpr std::uint32_t k_key_end = 0x23;
        constexpr std::uint32_t k_key_home = 0x24;
        constexpr std::uint32_t k_key_up = 0x26;
        constexpr std::uint32_t k_key_down = 0x28;
        constexpr std::uint32_t k_key_insert = 0x2D;
        constexpr std::uint32_t k_key_delete = 0x2E;

        [[nodiscard]] bool contains(const dock_rect& box, std::int32_t x, std::int32_t y) noexcept
        {
            return x >= box.x && y >= box.y && x < box.x + box.width && y < box.y + box.height;
        }

        // The arrow of a fold: down when open, right when folded.
        void paint_arrow(void* dc, float cx, float cy, bool open, std::uint32_t colour) noexcept
        {
            const float half = static_cast<float>(draw::px(4));
            const draw::point down[3] = {{cx - half, cy - half * 0.5f}, {cx, cy + half * 0.5f}, {cx + half, cy - half * 0.5f}};
            const draw::point right[3] = {{cx - half * 0.5f, cy - half}, {cx + half * 0.5f, cy}, {cx - half * 0.5f, cy + half}};
            draw::polyline(dc, open ? down : right, 3, colour, 1.5f);
        }
    }

    array_field& array_field::set_count(std::uint32_t count) noexcept
    {
        if (count != m_count)
            invalidate();

        m_count = count;

        if (m_selected != k_none && m_selected >= m_count)
            m_selected = k_none;

        if (m_pressed_row != k_none && m_pressed_row >= m_count)
        {
            m_pressed_row = k_none;
            m_dragging = false;
        }

        return *this;
    }

    array_field& array_field::set_open(bool open) noexcept
    {
        m_open = open;
        m_decided = true;
        invalidate();
        return *this;
    }

    void array_field::reset_fold() noexcept
    {
        m_decided = false;
        invalidate();
    }

    array_field& array_field::select(std::uint32_t index) noexcept
    {
        const std::uint32_t chosen = index < m_count ? index : k_none;

        if (chosen != m_selected)
        {
            m_selected = chosen;
            invalidate();
        }

        return *this;
    }

    std::int32_t array_field::height() const noexcept
    {
        const std::int32_t row = draw::px(m_row);

        if (!box_shown())
            return row;

        const std::int32_t rows = static_cast<std::int32_t>(std::max(m_count, 1u));
        const std::int32_t box = rows * row + 2 * draw::px(k_inset);
        return row + draw::px(k_gap) + box + (m_resizable ? draw::px(k_footer) : draw::px(k_gap));
    }

    dock_rect array_field::header_area() const noexcept
    {
        return {area().x, area().y, area().width, draw::px(m_row)};
    }

    dock_rect array_field::box_area() const noexcept
    {
        if (!box_shown())
            return {};

        const std::int32_t rows = static_cast<std::int32_t>(std::max(m_count, 1u));
        return {area().x, area().y + draw::px(m_row) + draw::px(k_gap), area().width, rows * draw::px(m_row) + 2 * draw::px(k_inset)};
    }

    dock_rect array_field::row_area(std::uint32_t index) const noexcept
    {
        if (!box_shown() || index >= m_count)
            return {};

        const dock_rect box = box_area();
        const std::int32_t row = draw::px(m_row);
        const std::int32_t edge = draw::px(1);
        return {box.x + edge, box.y + draw::px(k_inset) + static_cast<std::int32_t>(index) * row, std::max(box.width - 2 * edge, 0), row};
    }

    dock_rect array_field::value_area(std::uint32_t index) const noexcept
    {
        const dock_rect row = row_area(index);

        if (row.width <= 0)
            return {};

        const std::int32_t left = std::max(area().x + draw::px(m_label_width), row.x);
        const std::int32_t right = row.x + row.width - draw::px(k_inset);
        return {left, row.y + draw::px(2), std::max(right - left, 0), std::max(row.height - draw::px(4), 0)};
    }

    dock_rect array_field::handle_area(std::uint32_t index) const noexcept
    {
        const dock_rect row = row_area(index);

        if (!m_reorderable || row.width <= 0)
            return {};

        return {row.x + draw::px(k_handle_left) - draw::px(3), row.y, draw::px(k_handle) + draw::px(6), row.height};
    }

    dock_rect array_field::add_area() const noexcept
    {
        if (!m_resizable || !box_shown())
            return {};

        const dock_rect box = box_area();
        const std::int32_t width = draw::px(k_button);
        return {box.x + box.width - 2 * width - draw::px(k_inset), box.y + box.height, width, draw::px(k_footer) - draw::px(k_gap)};
    }

    dock_rect array_field::remove_area() const noexcept
    {
        const dock_rect plus = add_area();

        if (plus.width <= 0)
            return {};

        return {plus.x + plus.width, plus.y, plus.width, plus.height};
    }

    std::uint32_t array_field::gap_at(std::int32_t y) const noexcept
    {
        const dock_rect box = box_area();
        const std::int32_t row = std::max(draw::px(m_row), 1);
        const std::int32_t from_top = y - (box.y + draw::px(k_inset)) + row / 2;

        if (from_top <= 0)
            return 0;

        return std::min(static_cast<std::uint32_t>(from_top / row), m_count);
    }

    array_field::part array_field::part_at(std::int32_t x, std::int32_t y, std::uint32_t& row) const noexcept
    {
        row = k_none;

        if (contains(header_area(), x, y))
            return part::header;

        if (!box_shown())
            return part::none;

        if (contains(add_area(), x, y))
            return part::add;

        if (contains(remove_area(), x, y))
            return part::remove;

        const dock_rect box = box_area();

        if (!contains(box, x, y) || m_count == 0)
            return part::none;

        const std::int32_t inside = y - (box.y + draw::px(k_inset));

        if (inside < 0)
            return part::none;

        const auto index = static_cast<std::uint32_t>(inside / std::max(draw::px(m_row), 1));

        if (index >= m_count)
            return part::none;

        row = index;

        if (contains(handle_area(index), x, y))
            return part::handle;

        return x < area().x + draw::px(m_label_width) ? part::label : part::none;
    }

    control_size array_field::preferred_size(void*) const noexcept
    {
        return {draw::px(m_width > 0 ? m_width : 200), height()};
    }

    bool array_field::takes_point(std::int32_t x, std::int32_t y) const noexcept
    {
        std::uint32_t row = k_none;
        const part over = part_at(x, y, row);

        // The value of a row is its control's.
        return !(over == part::none && row != k_none && contains(value_area(row), x, y));
    }

    mouse_cursor array_field::cursor_at(std::int32_t x, std::int32_t y) const noexcept
    {
        if (m_dragging)
            return mouse_cursor::resize_vertical;

        std::uint32_t row = k_none;
        return part_at(x, y, row) == part::handle ? mouse_cursor::resize_vertical : mouse_cursor::arrow;
    }

    void array_field::tell(const array_change& change) noexcept
    {
        if (m_change != nullptr)
            m_change(m_change_user, *this, change);
    }

    void array_field::toggle() noexcept
    {
        m_open = !is_open();
        m_decided = true;
        m_dragging = false;
        invalidate();

        if (m_toggle != nullptr)
            m_toggle(m_toggle_user, *this);
    }

    void array_field::add() noexcept
    {
        if (!m_resizable)
            return;

        const std::uint32_t index = m_selected != k_none ? m_selected + 1 : m_count;

        // What is added is shown.
        if (!is_open())
            toggle();

        tell({array_action::add, index, 0});
        select(index);
    }

    void array_field::remove() noexcept
    {
        if (!m_resizable || m_count == 0)
            return;

        const std::uint32_t index = m_selected != k_none ? m_selected : m_count - 1;
        const bool chosen = m_selected != k_none;
        tell({array_action::remove, index, 0});

        // The row after it takes its place, or the one before when it was the last. The handler set the new count.
        select(chosen && m_count != 0 ? std::min(index, m_count - 1) : k_none);
    }

    void array_field::move(std::uint32_t index, std::uint32_t to) noexcept
    {
        if (!m_reorderable || index >= m_count || to >= m_count || index == to)
            return;

        tell({array_action::move, index, to});
        select(to);
    }

    void array_field::on_press(std::int32_t x, std::int32_t y) noexcept
    {
        std::uint32_t row = k_none;
        m_pressed_part = part_at(x, y, row);
        m_pressed_row = row;
        m_dragging = false;
        m_dropped = false;
        m_drag_gap = row;
        m_press_y = y;
        m_hover = m_pressed_part;
        m_hover_row = row;

        if (m_pressed_part == part::handle || m_pressed_part == part::label)
            select(row);

        invalidate();
    }

    bool array_field::on_drag(std::int32_t x, std::int32_t y) noexcept
    {
        std::uint32_t row = k_none;
        const part over = part_at(x, y, row);
        const bool changed = over != m_hover || row != m_hover_row;
        m_hover = over;
        m_hover_row = row;

        if (m_pressed_part != part::handle || !m_reorderable || m_pressed_row == k_none)
            return changed;

        if (!m_dragging && std::abs(y - m_press_y) < draw::px(k_drag_start))
            return changed;

        m_dragging = true;
        const std::uint32_t gap = gap_at(y);

        if (gap != m_drag_gap)
        {
            m_drag_gap = gap;
            invalidate();
            return true;
        }

        return changed;
    }

    bool array_field::on_move(std::int32_t x, std::int32_t y) noexcept
    {
        std::uint32_t row = k_none;
        const part over = part_at(x, y, row);

        if (over == m_hover && row == m_hover_row)
            return false;

        m_hover = over;
        m_hover_row = row;
        invalidate();
        return true;
    }

    void array_field::on_leave() noexcept
    {
        if (m_hover == part::none)
            return;

        m_hover = part::none;
        m_hover_row = k_none;
        invalidate();
    }

    void array_field::on_release() noexcept
    {
        if (!m_dragging)
            return;

        m_dragging = false;
        m_dropped = true;
        invalidate();

        // The gap above a row is where it goes; the gaps on either side of the dragged row leave it where it is.
        const std::uint32_t from = m_pressed_row;
        const std::uint32_t to = m_drag_gap > from ? m_drag_gap - 1 : m_drag_gap;

        if (from != k_none && to != from)
            move(from, to);
    }

    void array_field::on_click() noexcept
    {
        // A drag ends with a release on the array, which is no click.
        if (m_dropped)
        {
            m_dropped = false;
            return;
        }

        // A click is a press and a release on the same part.
        if (m_hover != m_pressed_part)
            return;

        if (m_pressed_part == part::header)
            toggle();
        else if (m_pressed_part == part::add)
            add();
        else if (m_pressed_part == part::remove)
            remove();
    }

    void array_field::on_focus(bool) noexcept
    {
        invalidate();
    }

    bool array_field::on_key(std::uint32_t key, bool ctrl, bool, bool alt) noexcept
    {
        if (ctrl)
            return false;

        if (!alt && (key == k_key_enter || key == k_key_space))
        {
            toggle();
            return true;
        }

        if (alt)
        {
            if (!m_reorderable || !is_open() || m_selected == k_none)
                return false;

            if (key == k_key_up && m_selected > 0)
            {
                move(m_selected, m_selected - 1);
                return true;
            }

            if (key == k_key_down && m_selected + 1 < m_count)
            {
                move(m_selected, m_selected + 1);
                return true;
            }

            return false;
        }

        if (key == k_key_insert && m_resizable)
        {
            add();
            return true;
        }

        if (!is_open())
            return false;

        if (key == k_key_delete && m_resizable && m_count != 0)
        {
            remove();
            return true;
        }

        if (m_count == 0)
            return false;

        switch (key)
        {
        case k_key_up:
            select(m_selected == k_none ? m_count - 1 : m_selected == 0 ? 0 : m_selected - 1);
            return true;
        case k_key_down:
            select(m_selected == k_none ? 0 : std::min(m_selected + 1, m_count - 1));
            return true;
        case k_key_home:
            select(0);
            return true;
        case k_key_end:
            select(m_count - 1);
            return true;
        case k_key_escape:
            if (m_selected == k_none)
                return false;

            select(k_none);
            return true;
        default:
            return false;
        }
    }

    void array_field::paint(void* dc) const noexcept
    {
        const theme_colours& colours = theme();
        const std::uint32_t black = 0x000000;
        const bool live = enabled();
        const std::uint32_t ink = live ? colours.text : blend_colour(colours.text_dim, colours.panel, 0.45f);

        // A group: a raised header with a lit rim over a sunken well of the rows, in one frame, so it stands out from the
        // rows around it.
        const bool dark = g_theme_mode == theme_mode::dark;
        const std::uint32_t edge = blend_colour(colours.title, black, 0.5f);
        const std::uint32_t face = blend_colour(colours.panel, black, dark ? 0.26f : 0.07f);
        const dock_rect header = header_area();
        const dock_rect box = box_area();
        const dock_rect plus = add_area();
        const dock_rect minus = remove_area();

        if (box_shown())
        {
            // The footer goes under the frame, so the frame covers its top edge and the two read as one.
            if (plus.width > 0)
            {
                const dock_rect footer{plus.x, plus.y - draw::px(k_radius) * 2, plus.width + minus.width, plus.height + draw::px(k_radius) * 2};
                draw::rounded(dc, footer, k_radius, face, edge);
            }

            draw::rounded(dc, {header.x, header.y, header.width, box.y + box.height - header.y}, k_radius, face, edge);
        }

        const bool lit = live && m_hover == part::header;
        draw::gradient(dc, header, k_radius, blend_colour(colours.panel, colours.hover, lit ? 0.9f : 0.62f),
            blend_colour(colours.panel, colours.hover, lit ? 0.66f : 0.38f), edge, true);

        const float arrow_x = static_cast<float>(header.x + draw::px(k_arrow) / 2);
        const float arrow_y = static_cast<float>(header.y) + static_cast<float>(header.height) * 0.5f;
        paint_arrow(dc, arrow_x, arrow_y, is_open(), live ? colours.text : ink);

        char number[16];
        std::snprintf(number, sizeof(number), "%u", m_count);
        const std::int32_t badge_width = std::max(draw::px(28), draw::text_width(dc, number) + draw::px(12));
        const dock_rect badge{header.x + header.width - badge_width - draw::px(3), header.y + draw::px(3), badge_width,
            std::max(header.height - draw::px(6), 0)};
        const std::int32_t title_left = header.x + draw::px(k_arrow) + draw::px(2);
        draw::text(dc, {title_left, header.y, std::max(badge.x - draw::px(6) - title_left, 0), header.height}, m_title, ink, draw::text_ellipsis);
        draw::rounded(dc, badge, k_radius, face, blend_colour(edge, colours.panel, 0.3f));
        draw::text(dc, badge, number, live ? colours.text_dim : ink, draw::text_center);

        if (!box_shown())
            return;

        if (m_count == 0)
        {
            const dock_rect line{box.x + draw::px(8), box.y + draw::px(k_inset), std::max(box.width - draw::px(16), 0), draw::px(m_row)};
            draw::text(dc, line, m_empty != nullptr ? m_empty : "", colours.text_dim, draw::text_ellipsis);
        }

        const std::uint32_t stripe = blend_colour(face, colours.text, 0.05f);
        const std::uint32_t chosen = blend_colour(face, colours.accent, focused() ? 0.32f : 0.16f);
        const std::uint32_t hover = blend_colour(face, colours.hover, 0.5f);
        const std::int32_t label_right = area().x + draw::px(m_label_width) - draw::px(6);

        for (std::uint32_t i = 0; i < m_count; ++i)
        {
            const dock_rect row = row_area(i);
            const bool lifted = m_dragging && i == m_pressed_row;

            if (i == m_selected || lifted)
                draw::fill(dc, row, chosen);
            else if (live && m_hover_row == i && (m_hover == part::label || m_hover == part::handle))
                draw::fill(dc, row, hover);
            else if (i % 2 == 1)
                draw::fill(dc, row, stripe);

            std::int32_t text_left = row.x + draw::px(8);

            if (m_reorderable)
            {
                // Two short lines, to take hold of.
                const float left = static_cast<float>(row.x + draw::px(k_handle_left));
                const float right = left + static_cast<float>(draw::px(k_handle) - draw::px(2));
                const float middle = static_cast<float>(row.y) + static_cast<float>(row.height) * 0.5f;
                const float spread = static_cast<float>(draw::px(2));
                const std::uint32_t grip = live && ((m_hover == part::handle && m_hover_row == i) || lifted)
                    ? colours.text
                    : blend_colour(colours.text_dim, face, 0.25f);
                const draw::point upper[2] = {{left, middle - spread}, {right, middle - spread}};
                const draw::point lower[2] = {{left, middle + spread}, {right, middle + spread}};
                draw::polyline(dc, upper, 2, grip, 1.2f);
                draw::polyline(dc, lower, 2, grip, 1.2f);
                text_left = row.x + draw::px(k_text_left);
            }

            char fallback[32];
            const char* label = nullptr;

            if (m_labels != nullptr)
                label = m_labels(m_labels_user, i);

            if (label == nullptr)
            {
                std::snprintf(fallback, sizeof(fallback), "Element %u", i);
                label = fallback;
            }

            draw::text(dc, {text_left, row.y, std::max(label_right - text_left, 0), row.height}, label, ink, draw::text_ellipsis);
        }

        // Where a dragged row would go: a line across the box in the gap.
        if (m_dragging)
        {
            const std::int32_t y = box.y + draw::px(k_inset) + static_cast<std::int32_t>(m_drag_gap) * draw::px(m_row);
            const float left = static_cast<float>(box.x + draw::px(4));
            const float right = static_cast<float>(box.x + box.width - draw::px(4));
            const draw::point line[2] = {{left, static_cast<float>(y)}, {right, static_cast<float>(y)}};
            draw::polyline(dc, line, 2, colours.accent, 2.0f);
        }

        if (plus.width <= 0)
            return;

        // + and -, the second faded while there is nothing to remove.
        const std::int32_t mark = draw::px(12);
        const auto button = [&](const dock_rect& where, part which, bool usable) {
            if (live && usable && m_hover == which)
                draw::rounded(dc, {where.x + draw::px(2), where.y + draw::px(1), where.width - draw::px(4), where.height - draw::px(2)}, k_radius,
                    hover, hover);

            return usable && live ? colours.text : blend_colour(colours.text_dim, face, 0.5f);
        };

        const std::uint32_t plus_ink = button(plus, part::add, true);
        draw::icon(dc, icon_kind::plus, {plus.x + (plus.width - mark) / 2, plus.y + (plus.height - mark) / 2, mark, mark}, plus_ink);

        const std::uint32_t minus_ink = button(minus, part::remove, m_count != 0);
        const float cx = static_cast<float>(minus.x) + static_cast<float>(minus.width) * 0.5f;
        const float cy = static_cast<float>(minus.y) + static_cast<float>(minus.height) * 0.5f;
        const float half = static_cast<float>(draw::px(4));
        const draw::point dash[2] = {{cx - half, cy}, {cx + half, cy}};
        draw::polyline(dc, dash, 2, minus_ink, 1.5f);
    }
}
