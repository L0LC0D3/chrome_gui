# chrome_gui
Flexible editor gui framework that supports docking and works via win32 api natively.

Native Win32 controls with GDI/GDI+ and Direct2D drawing, docking host with floating windows, menus, toolbars, dialogs and toasts. No dependencies beyond the standard library and the Windows SDK.

## Use
```cmake
add_subdirectory(chrome_gui)
target_link_libraries(my_app PRIVATE chrome::gui)
```
Headers are included as `<chrome/controls/core/button.hpp>`; everything lives in namespace `chrome`.

- `chrome/`: the library (`chrome_gui`, static).
- `demo/`: demo panels (`chrome_gui_demo_panels`, static) and a small demo app (`chrome_gui_demo`, built when this is the top-level project).

Window classes are registered as `chrome_*`. `dock_host::set_window_title_suffix` names floating windows after your application, `set_window_title_tail` (`chrome/window_title.hpp`) ends the title of every top-level window the library makes (floating windows, dialogs, prompts) with text such as a build tag, and an icon with resource id 1 is used for dialogs when present.

## Rendering backend

GDI/GDI+ is the default. Select Direct2D on the UI thread before creating windows:

```cpp
#include <chrome/controls/core/draw.hpp>

if (!chrome::draw::set_backend(chrome::render_backend::direct2d))
{
    // The existing GDI backend remains active.
}
```

The standalone demo uses GDI when launched without arguments and Direct2D when launched with `--direct2d`.

Both backends use the same controls, layout, pixel coordinates, colours, input and Win32 window management. Direct2D creates a hardware D3D11 device and uses one `BeginDraw` / `EndDraw` for a complete accelerated panel paint. Rounded shapes, gradients, shadows, icons, solid fills, images and text masks are rendered on GPU surfaces. The scroll view stores its visible content band on a GPU bitmap, and repeating sprites stay on the GPU. The finished panel is copied to the host's Win32 backbuffer once per paint.

Panels that draw exclusively through `chrome::draw` opt into GPU painting by overriding `panel_content::supports_gpu_paint()`:

```cpp
[[nodiscard]] bool supports_gpu_paint() const noexcept override { return true; }
```

The `dc` passed to their paint callbacks is still a Win32 HDC for font measurement. Panels with custom callbacks that directly draw with GDI use the compatible GDI path. Both built-in demo panels opt into GPU painting. For standalone opaque paint callbacks, use `draw::frame(dc, width, height, background)` and call `finish()` before reading the destination HDC or copying its bitmap. If GPU drawing fails, the dock host repaints the panel through GDI. Selecting Direct2D returns false if the hardware device is unavailable.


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
