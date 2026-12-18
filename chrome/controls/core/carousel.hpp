#pragma once

#include <chrome/controls/core/control.hpp>

namespace chrome
{
    // One choice at a time. Click either half or use Left and Right to wrap around.
    //
    //   carousel size;
    //   size.add_item("Small");
    //   size.add_item("Large");
    //   size.select(1).set_on_change(&picked, this);
    //   set.add(size);
    class carousel final : public control
    {
    public:
        static constexpr std::uint32_t k_max_items = 32;
        static constexpr std::int32_t k_none = -1;
        using change_fn = void (*)(void* user, carousel& source) noexcept;

        // UTF-8 strings are borrowed and must outlive the control. The first item is selected automatically.
        bool add_item(const char* text) noexcept;
        carousel& clear_items() noexcept;
        // Only user input calls the handler. Out-of-range selections leave the current item unchanged.
        carousel& select(std::int32_t index) noexcept;
        carousel& set_name(const char* name) noexcept { m_name = name; return *this; }
        carousel& set_width(std::int32_t width) noexcept { m_width = width; return *this; }
        carousel& set_tooltip(const char* text) noexcept { control::set_tooltip(text); return *this; }
        carousel& set_on_change(change_fn handler, void* user) noexcept { m_handler = handler; m_user = user; return *this; }

        [[nodiscard]] const char* name() const noexcept { return m_name; }
        [[nodiscard]] std::uint32_t count() const noexcept { return m_count; }
        [[nodiscard]] std::int32_t selected() const noexcept { return m_selected; }
        [[nodiscard]] const char* selected_text() const noexcept { return m_selected == k_none ? "" : m_items[m_selected]; }
        [[nodiscard]] control_size preferred_size(void* dc) const noexcept override;
        void paint(void* dc) const noexcept override;

    protected:
        [[nodiscard]] bool focusable() const noexcept override { return m_count > 1; }
        bool on_move(std::int32_t x, std::int32_t y) noexcept override;
        void on_press(std::int32_t x, std::int32_t y) noexcept override { (void)on_move(x, y); }
        void on_click() noexcept override { step(m_direction); }
        bool on_key(std::uint32_t key, bool ctrl, bool shift, bool alt) noexcept override;

    private:
        void step(std::int32_t direction) noexcept;

        const char* m_items[k_max_items]{};
        const char* m_name{nullptr};
        std::uint32_t m_count{};
        std::int32_t m_selected{k_none};
        std::int32_t m_direction{1};
        std::int32_t m_width{156};
        change_fn m_handler{nullptr};
        void* m_user{nullptr};
    };
}
