#pragma once

#include <cstddef>

namespace chrome
{
    // Text that the title of every top-level window the library makes ends with, after everything else: floating dock
    // windows (after dock_host::set_window_title_suffix), modal dialogs and text prompts. An application puts its build
    // there, such as L" [DEBUG]". Empty to begin with. Set it before the windows are made; it is copied.
    void set_window_title_tail(const wchar_t* tail) noexcept;
    [[nodiscard]] const wchar_t* window_title_tail() noexcept;

    // Appends the tail to the title in a buffer of capacity characters, cut to fit.
    void append_window_title_tail(wchar_t* title, std::size_t capacity) noexcept;
}
