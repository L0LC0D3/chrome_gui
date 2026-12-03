#pragma once

#include <chrome/controls/core/control.hpp>

#include <cstdint>

namespace chrome
{
    // What the user asked of an array. The array never changes its own count or order: the handler does, and then calls
    // set_count, as a tab bar leaves closing a tab to its handler.
    enum class array_action : std::uint8_t
    {
        // A new element at index, the end of the array or the place after the chosen one.
        add,
        // The element at index goes.
        remove,
        // The element at index moves so that it ends up at to.
        move
    };

    struct array_change
    {
        array_action action{array_action::add};
        std::uint32_t index{0};
        // move only.
        std::uint32_t to{0};
    };

    // A list of values under one name, as an inspector shows an array: a header with an arrow that folds it, the name and
    // the number of elements, and under it, while it is open, a sunken box with a row for each element. A row has a handle
    // when the array can be reordered, the label of the element, and room for its value. The values are the owner's
    // controls: it places each one in value_area(i), adding them to the same control set after the array, which is
    // painted under them and leaves them their own mouse and drops (takes_point). An empty array says so in the box.
    //
    // Folding: the array is open while it has at most fold_above elements and folded when it has more, until the user
    // folds or opens it; that choice stands until reset_fold, which an owner calls when it shows another thing.
    //
    //   Header: a click, or Enter or Space, folds and opens it.
    //   Rows: a click on a handle or a label chooses the row; Up, Down, Home and End move the choice, Escape drops it.
    //   Reorderable: drag a handle to move the element, or Alt+Up and Alt+Down.
    //   Resizable: + and - under the box, or Insert and Delete, add after the chosen element (or at the end) and remove the
    //     chosen element (or the last).
    //
    //   array_field materials;
    //   materials.set_title("Materials").set_labels(&slot_name, this).set_label_width(140).set_on_change(&changed, this);
    //   set.add(materials);                                  // before the values
    //   for (i...) set.add(material_field[i]);
    //   ...
    //   materials.set_count(n);
    //   materials.set_area({x, y, width, materials.height()});
    //   for (i < n) material_field[i].set_area(materials.value_area(i)), material_field[i].set_visible(materials.is_open());
    class array_field final : public control
    {
    public:
        static constexpr std::uint32_t k_none = ~0u;
        // Arrays with more elements than this start folded.
        static constexpr std::uint32_t k_default_fold_above = 4;

        // Called when the user asks to add, remove or move an element.
        using change_fn = void (*)(void* user, array_field& source, const array_change& change) noexcept;
        // Called after the user folded or opened the array, which changes its height, so the owner lays it out again.
        using toggle_fn = void (*)(void* user, array_field& source) noexcept;
        // The label of an element, UTF-8, valid until the next call. Without one the rows are Element 0, Element 1 and so on.
        using label_fn = const char* (*)(void* user, std::uint32_t index) noexcept;

        // Text is UTF-8 and has to outlive the array.
        array_field& set_title(const char* title) noexcept { m_title = title; return *this; }
        array_field& set_name(const char* name) noexcept { m_name = name; return *this; }
        array_field& set_empty_text(const char* text) noexcept { m_empty = text; return *this; }
        array_field& set_labels(label_fn labels, void* user) noexcept { m_labels = labels; m_labels_user = user; return *this; }
        // How many elements there are. A choice past the end is dropped. Does not call the handlers.
        array_field& set_count(std::uint32_t count) noexcept;
        // The height of a row and the width from the left of the array to the values, at 96 dpi.
        array_field& set_row_height(std::int32_t height) noexcept { m_row = height; return *this; }
        array_field& set_label_width(std::int32_t width) noexcept { m_label_width = width; return *this; }
        // The width at 96 dpi. 0 fills the row.
        array_field& set_width(std::int32_t width) noexcept { m_width = width; return *this; }
        // + and - under the box, and Insert and Delete.
        array_field& set_resizable(bool resizable) noexcept { m_resizable = resizable; return *this; }
        // A handle on each row to drag it by, and Alt+Up and Alt+Down.
        array_field& set_reorderable(bool reorderable) noexcept { m_reorderable = reorderable; return *this; }
        // Arrays with more elements than this start folded. 0 folds every array that is not empty.
        array_field& set_fold_above(std::uint32_t count) noexcept { m_fold_above = count; return *this; }
        // Folds or opens it as the user would, so it stays that way until reset_fold. Does not call the handlers.
        array_field& set_open(bool open) noexcept;
        // Forgets what the user chose, so the array is open or folded by its count again.
        void reset_fold() noexcept;
        // k_none drops the choice. Does not call the handlers.
        array_field& select(std::uint32_t index) noexcept;
        array_field& set_tooltip(const char* text) noexcept { control::set_tooltip(text); return *this; }
        array_field& set_on_change(change_fn handler, void* user) noexcept { m_change = handler; m_change_user = user; return *this; }
        array_field& set_on_toggle(toggle_fn handler, void* user) noexcept { m_toggle = handler; m_toggle_user = user; return *this; }

        [[nodiscard]] const char* title() const noexcept { return m_title; }
        [[nodiscard]] const char* name() const noexcept { return m_name != nullptr ? m_name : m_title; }
        [[nodiscard]] std::uint32_t count() const noexcept { return m_count; }
        [[nodiscard]] bool is_open() const noexcept { return m_decided ? m_open : m_count <= m_fold_above; }
        // Whether the user folded or opened it since the last reset_fold.
        [[nodiscard]] bool fold_decided() const noexcept { return m_decided; }
        [[nodiscard]] std::uint32_t selected() const noexcept { return m_selected; }

        // The whole height for the count and the fold, in pixels: what the area has to be.
        [[nodiscard]] std::int32_t height() const noexcept;
        // Parts of the area as it is now, in the coordinates of the panel. Rows are empty while it is folded.
        [[nodiscard]] dock_rect header_area() const noexcept;
        [[nodiscard]] dock_rect row_area(std::uint32_t index) const noexcept;
        // Where the owner puts the value of an element.
        [[nodiscard]] dock_rect value_area(std::uint32_t index) const noexcept;
        [[nodiscard]] dock_rect add_area() const noexcept;
        [[nodiscard]] dock_rect remove_area() const noexcept;

        // What the keys and buttons do, for code to do as well. They call the change handler.
        void add() noexcept;
        void remove() noexcept;
        void move(std::uint32_t index, std::uint32_t to) noexcept;
        void toggle() noexcept;

        [[nodiscard]] control_size preferred_size(void* dc) const noexcept override;
        [[nodiscard]] bool fills_row() const noexcept override { return m_width <= 0; }
        void paint(void* dc) const noexcept override;
        [[nodiscard]] bool takes_point(std::int32_t x, std::int32_t y) const noexcept override;
        [[nodiscard]] mouse_cursor cursor_at(std::int32_t x, std::int32_t y) const noexcept override;
        [[nodiscard]] bool wants_focus_ring() const noexcept override { return true; }
        [[nodiscard]] dock_rect focus_ring_area() const noexcept override { return header_area(); }

    protected:
        void on_press(std::int32_t x, std::int32_t y) noexcept override;
        bool on_drag(std::int32_t x, std::int32_t y) noexcept override;
        bool on_move(std::int32_t x, std::int32_t y) noexcept override;
        void on_release() noexcept override;
        void on_leave() noexcept override;
        void on_click() noexcept override;
        [[nodiscard]] bool focusable() const noexcept override { return true; }
        bool on_key(std::uint32_t key, bool ctrl, bool shift, bool alt) noexcept override;
        void on_focus(bool gained) noexcept override;

    private:
        // What a point is over.
        enum class part : std::uint8_t
        {
            none,
            header,
            handle,
            label,
            add,
            remove
        };

        [[nodiscard]] part part_at(std::int32_t x, std::int32_t y, std::uint32_t& row) const noexcept;
        [[nodiscard]] dock_rect box_area() const noexcept;
        [[nodiscard]] dock_rect handle_area(std::uint32_t index) const noexcept;
        // The gap a dragged row would go into, from 0 above the first row to count below the last.
        [[nodiscard]] std::uint32_t gap_at(std::int32_t y) const noexcept;
        [[nodiscard]] bool box_shown() const noexcept { return is_open(); }
        void tell(const array_change& change) noexcept;

        const char* m_title{""};
        const char* m_name{nullptr};
        const char* m_empty{"List is empty"};
        label_fn m_labels{nullptr};
        void* m_labels_user{nullptr};
        change_fn m_change{nullptr};
        void* m_change_user{nullptr};
        toggle_fn m_toggle{nullptr};
        void* m_toggle_user{nullptr};

        std::uint32_t m_count{0};
        std::uint32_t m_fold_above{k_default_fold_above};
        std::uint32_t m_selected{k_none};
        std::int32_t m_row{24};
        std::int32_t m_label_width{120};
        std::int32_t m_width{0};
        bool m_resizable{false};
        bool m_reorderable{false};
        bool m_open{true};
        bool m_decided{false};

        // The mouse: what it is over, what the press began on, and a handle being dragged.
        part m_hover{part::none};
        std::uint32_t m_hover_row{k_none};
        part m_pressed_part{part::none};
        std::uint32_t m_pressed_row{k_none};
        bool m_dragging{false};
        // A drag ended with this release, so the click that follows is none.
        bool m_dropped{false};
        std::uint32_t m_drag_gap{0};
        std::int32_t m_press_y{0};
    };
}
