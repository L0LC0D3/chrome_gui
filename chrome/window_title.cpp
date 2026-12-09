#include <chrome/window_title.hpp>

#include <cwchar>

namespace chrome
{
    namespace
    {
        wchar_t g_tail[32]{};
    }

    void set_window_title_tail(const wchar_t* tail) noexcept
    {
        wcsncpy_s(g_tail, tail != nullptr ? tail : L"", _TRUNCATE);
    }

    const wchar_t* window_title_tail() noexcept
    {
        return g_tail;
    }

    void append_window_title_tail(wchar_t* title, std::size_t capacity) noexcept
    {
        if (title != nullptr && capacity != 0)
            wcsncat_s(title, capacity, g_tail, _TRUNCATE);
    }
}
