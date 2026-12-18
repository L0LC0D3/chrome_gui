# chrome_gui
Flexible editor gui framework that supports docking and works via win32 api natively.

Native Win32 and GDI+ controls, docking host with floating windows, menus, toolbars, dialogs and toasts. No dependencies beyond the standard library and the Windows SDK.

## Use
```cmake
add_subdirectory(chrome_gui)
target_link_libraries(my_app PRIVATE chrome::gui)
```
Headers are included as `<chrome/controls/core/button.hpp>`; everything lives in namespace `chrome`.

- `chrome/`: the library (`chrome_gui`, static).
- `demo/`: demo panels (`chrome_gui_demo_panels`, static) and a small demo app (`chrome_gui_demo`, built when this is the top-level project).

Window classes are registered as `chrome_*`. `dock_host::set_window_title_suffix` names floating windows after your application, `set_window_title_tail` (`chrome/window_title.hpp`) ends the title of every top-level window the library makes (floating windows, dialogs, prompts) with text such as a build tag, and an icon with resource id 1 is used for dialogs when present.

## Carousel

The Controls demo includes an interactive carousel and a disabled example. Click either half of the control or press Left or Right to cycle through the items. Enter and Space advance one item.

```cpp
#include <chrome/controls/core/carousel.hpp>

// Keep the control and item strings alive while the panel uses them.
chrome::carousel quality;
quality.add_item("Low");
quality.add_item("Medium");
quality.add_item("High");
quality.select(2).set_on_change([](void*, chrome::carousel& choice) noexcept
{
    // Read choice.selected() or choice.selected_text() here.
}, nullptr);
```

The first item is selected automatically. Programmatic selection is silent, so a panel can synchronize its controls with document history without creating another edit.
