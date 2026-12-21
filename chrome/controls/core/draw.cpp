#include <chrome/controls/core/draw.hpp>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
// Lean windows headers leave out the COM types GDI+ is declared with.
#include <objbase.h>
#include <objidl.h>
#include <propidl.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>
#include <optional>

// GDI+ draws what GDI cannot smooth. Its headers want the min and max of the windows headers.
namespace Gdiplus
{
    using std::max;
    using std::min;
}

#include <gdiplus.h>
#include <chrome/controls/core/draw_direct2d.hpp>

#pragma comment(lib, "msimg32.lib")

namespace chrome::draw
{
    namespace
    {
        thread_local render_backend g_backend = render_backend::gdi;

        [[nodiscard]] COLORREF rgb(std::uint32_t colour) noexcept
        {
            return RGB((colour >> 16) & 0xFF, (colour >> 8) & 0xFF, colour & 0xFF);
        }

        // GDI+ is started the first time something is drawn and stopped when the program ends.
        struct gdiplus_session
        {
            ULONG_PTR token{0};
            bool ok{false};

            gdiplus_session() noexcept
            {
                Gdiplus::GdiplusStartupInput input;
                ok = Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok;
            }

            ~gdiplus_session()
            {
                if (ok)
                    Gdiplus::GdiplusShutdown(token);
            }
        };

        [[nodiscard]] bool gdiplus_ready() noexcept
        {
            static const gdiplus_session session;
            return session.ok;
        }

        [[nodiscard]] Gdiplus::Color gp(std::uint32_t colour) noexcept
        {
            return Gdiplus::Color(255, (colour >> 16) & 0xFF, (colour >> 8) & 0xFF, colour & 0xFF);
        }

        // GetClipRgn distinguishes the application clip from the DC's visible region. A null region represents no clip.
        [[nodiscard]] bool capture_clip(HDC dc, HRGN& region) noexcept
        {
            region = CreateRectRgn(0, 0, 0, 0);
            if (region == nullptr)
                return false;

            const int result = GetClipRgn(dc, region);
            if (result != 1)
            {
                DeleteObject(region);
                region = nullptr;
            }
            return result >= 0;
        }

        void restore_clip(HDC dc, HRGN& region) noexcept
        {
            SelectClipRgn(dc, region);
            if (region != nullptr)
                DeleteObject(region);
            region = nullptr;
        }

        [[nodiscard]] bool copy_clip(HRGN source, HRGN& region) noexcept
        {
            if (source == nullptr)
            {
                region = nullptr;
                return true;
            }
            region = CreateRectRgn(0, 0, 0, 0);
            if (region == nullptr)
                return false;
            if (CombineRgn(region, source, nullptr, RGN_COPY) != ERROR)
                return true;
            DeleteObject(region);
            region = nullptr;
            return false;
        }

        // The graphics object shared by the shapes of one paint, while a draw::frame is alive.
        struct shared_graphics
        {
            HDC dc{nullptr};
            std::optional<Gdiplus::Graphics> graphics;
            bool active{false};
            HRGN frame_clip{nullptr};
            bool frame_clip_saved{false};
            bool frame_had_clip{false};
            std::int32_t depth{0};
            bool pushed[8]{};
            Gdiplus::GraphicsContainer containers[8]{};
            HRGN clips[8]{};
            HRGN applied[8]{};
            HDC clip_dc[8]{};
            bool clip_saved[8]{};
        };

        thread_local shared_graphics g_base;
        thread_local shared_graphics* g_shared = &g_base;

        // On a compatible bitmap, GDI+ may remove the DC's application region while drawing. Keep the intended
        // region for each level so nested clips and subsequent GDI drawing see the same bounds as GDI+.
        [[nodiscard]] bool intended_clip(HDC dc, HRGN& region) noexcept
        {
            if (g_shared->depth > 8)
                return false;
            for (std::int32_t i = g_shared->depth; i-- > 0;)
            {
                if (g_shared->clip_dc[i] != dc)
                    continue;
                if (!g_shared->clip_saved[i])
                    return false;
                region = g_shared->applied[i];
                return true;
            }
            if (g_shared->dc == dc && g_shared->frame_clip_saved && (g_shared->frame_had_clip || g_shared->frame_clip != nullptr))
            {
                region = g_shared->frame_clip;
                return true;
            }
            return false;
        }

        // The edge of a pixel is a whole number, and edges are smoothed.
        void quality(Gdiplus::Graphics& g) noexcept
        {
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        }

        // The shared graphics of the frame when it is for this dc, and a new one otherwise.
        class scoped_graphics
        {
        public:
            explicit scoped_graphics(HDC dc) noexcept : m_dc(dc)
            {
                if (g_shared->active && g_shared->dc == dc)
                {
                    if (!g_shared->graphics)
                    {
                        g_shared->graphics.emplace(dc);
                        quality(*g_shared->graphics);
                    }

                    m_graphics = &*g_shared->graphics;
                    return;
                }

                m_own.emplace(dc);
                quality(*m_own);
                m_graphics = &*m_own;
            }

            ~scoped_graphics()
            {
                m_own.reset();
                HRGN region = nullptr;
                if (intended_clip(m_dc, region))
                    SelectClipRgn(m_dc, region);
            }
            scoped_graphics(const scoped_graphics&) = delete;
            scoped_graphics& operator=(const scoped_graphics&) = delete;

            [[nodiscard]] Gdiplus::Graphics& get() const noexcept { return *m_graphics; }

        private:
            HDC m_dc{nullptr};
            Gdiplus::Graphics* m_graphics{nullptr};
            std::optional<Gdiplus::Graphics> m_own;
        };

        // The outline of a rounded box, drawn through the middle of its one pixel edge.
        void rounded_path(Gdiplus::GraphicsPath& path, const dock_rect& area, float radius) noexcept
        {
            const float x = static_cast<float>(area.x) + 0.5f;
            const float y = static_cast<float>(area.y) + 0.5f;
            const float w = static_cast<float>(area.width) - 1.0f;
            const float h = static_cast<float>(area.height) - 1.0f;
            const float r = std::min(radius, std::min(w, h) / 2.0f);
            const float d = 2.0f * r;

            if (r <= 0.0f)
            {
                path.AddRectangle(Gdiplus::RectF(x, y, w, h));
                return;
            }

            path.AddArc(x, y, d, d, 180.0f, 90.0f);
            path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
            path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
            path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
            path.CloseFigure();
        }

        class gdi_canvas final : public shape_canvas
        {
        public:
            explicit gdi_canvas(Gdiplus::Graphics& graphics) noexcept : m_graphics(graphics) {}
            void rounded(const dock_rect& area, float radius, std::uint32_t face, std::uint32_t edge) noexcept override;
            void outline(const dock_rect& area, float radius, std::uint32_t colour, float width) noexcept override;
            void shadow(const dock_rect& area, std::int32_t radius, std::int32_t spread, std::int32_t drop, float strength) noexcept override;
            void gradient(const dock_rect& area, std::int32_t radius, std::uint32_t top, std::uint32_t bottom, std::uint32_t edge, bool light) noexcept override;
            void ellipse(const dock_rect& area, std::uint32_t face, std::uint32_t edge) noexcept override;
            void disc(float x, float y, float radius, std::uint32_t face, std::uint32_t edge, float width) noexcept override;
            void polygon(const point* points, std::uint32_t count, std::uint32_t colour) noexcept override;
            void polyline(const point* points, std::uint32_t count, std::uint32_t colour, float width) noexcept override;

        private:
            Gdiplus::Graphics& m_graphics;
        };

        // The canvas follows the active hardware frame. HDC-only paint scopes use GDI+.
        template<typename Paint>
        void paint_shape(void* dc, const Paint& paint) noexcept
        {
            if (auto* canvas = g_backend == render_backend::direct2d ? direct2d::gpu_canvas(static_cast<HDC>(dc)) : nullptr; canvas != nullptr)
            {
                paint(*canvas);
                return;
            }
            scoped_graphics lease(static_cast<HDC>(dc));
            gdi_canvas canvas(lease.get());
            paint(canvas);
        }

        // Keep premultiplied images of recurring shapes. Each cache is bounded by both entry count and image area.
        template<typename Key, std::uint32_t Capacity, std::int32_t MaxPixels>
        class sprite_cache
        {
        public:
            ~sprite_cache()
            {
                for (auto& entry : m_entries)
                {
                    if (entry.image != nullptr)
                        DeleteObject(entry.image);
                    direct2d::gpu_release_surface(entry.surface);
                }
                if (m_source != nullptr)
                    DeleteDC(m_source);
            }

            template<typename Paint>
            [[nodiscard]] bool paint(HDC dc, const dock_rect& area, std::int32_t margin, const Key& key, Paint render) noexcept
            {
                if (margin < 0 || margin > MaxPixels / 2 || area.width <= 0 || area.height <= 0 ||
                    area.width > MaxPixels - 2 * margin || area.height > MaxPixels - 2 * margin)
                    return false;
                const std::int32_t width = area.width + 2 * margin;
                const std::int32_t height = area.height + 2 * margin;
                if (width > MaxPixels / height)
                    return false;
                if (g_backend == render_backend::direct2d && direct2d::gpu_active(dc))
                    return paint_gpu(dc, area, margin, width, height, key, render);

                if (m_source == nullptr)
                {
                    m_source = CreateCompatibleDC(nullptr);
                    if (m_source == nullptr)
                        return false;
                }

                HBITMAP image = nullptr;
                for (const auto& entry : m_entries)
                {
                    if (entry.image != nullptr && entry.key == key)
                    {
                        image = entry.image;
                        break;
                    }
                }

                if (image == nullptr)
                {
                    BITMAPINFO info{};
                    info.bmiHeader.biSize = sizeof(info.bmiHeader);
                    info.bmiHeader.biWidth = width;
                    info.bmiHeader.biHeight = -height;
                    info.bmiHeader.biPlanes = 1;
                    info.bmiHeader.biBitCount = 32;
                    info.bmiHeader.biCompression = BI_RGB;
                    void* bits = nullptr;
                    image = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
                    if (image == nullptr || bits == nullptr)
                    {
                        if (image != nullptr)
                            DeleteObject(image);
                        return false;
                    }

                    bool rendered = false;
                    {
                        std::memset(bits, 0, static_cast<std::size_t>(width) * height * 4);
                        Gdiplus::Bitmap canvas(width, height, width * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(bits));
                        Gdiplus::Graphics g(&canvas);
                        if (g.GetLastStatus() == Gdiplus::Ok)
                        {
                            quality(g);
                            gdi_canvas painter(g);
                            render(painter, dock_rect{margin, margin, area.width, area.height});
                            g.Flush(Gdiplus::FlushIntentionSync);
                            rendered = g.GetLastStatus() == Gdiplus::Ok;
                        }
                    }
                    if (!rendered)
                    {
                        DeleteObject(image);
                        return false;
                    }

                    auto& slot = m_entries[m_next];
                    m_next = (m_next + 1) % Capacity;
                    if (slot.image != nullptr)
                        DeleteObject(slot.image);
                    direct2d::gpu_release_surface(slot.surface);
                    slot = {key, image};
                }

                const HGDIOBJ previous = SelectObject(m_source, image);
                if (previous == nullptr || previous == HGDI_ERROR)
                    return false;
                const BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
                const bool drawn = AlphaBlend(dc, area.x - margin, area.y - margin, width, height, m_source, 0, 0, width, height, blend) != FALSE;
                SelectObject(m_source, previous);
                return drawn;
            }

        private:
            struct sprite
            {
                Key key{};
                HBITMAP image{nullptr};
                direct2d::gpu_surface* surface{nullptr};
            };

            template<typename Paint>
            [[nodiscard]] bool paint_gpu(HDC dc, const dock_rect& area, std::int32_t margin, std::int32_t width, std::int32_t height,
                const Key& key, const Paint& render) noexcept
            {
                direct2d::gpu_surface* surface = nullptr;
                for (auto& entry : m_entries)
                {
                    if (entry.key == key && direct2d::gpu_surface_ready(entry.surface))
                    {
                        surface = entry.surface;
                        break;
                    }
                }
                if (surface == nullptr)
                {
                    auto& slot = m_entries[m_next];
                    m_next = (m_next + 1) % Capacity;
                    if (slot.image != nullptr)
                    {
                        DeleteObject(slot.image);
                        slot.image = nullptr;
                    }
                    if (!direct2d::gpu_begin_surface(dc, slot.surface, width, height, 0))
                    {
                        direct2d::gpu_release_surface(slot.surface);
                        return false;
                    }
                    direct2d::gpu_clear_surface(dc);
                    render(*direct2d::gpu_canvas(dc), dock_rect{margin, margin, area.width, area.height});
                    direct2d::gpu_end_surface();
                    slot.key = key;
                    surface = slot.surface;
                }
                direct2d::gpu_draw_surface(dc, surface, {area.x - margin, area.y - margin, width, height}, {0, 0, width, height});
                return true;
            }

            sprite m_entries[Capacity]{};
            std::uint32_t m_next{0};
            HDC m_source{nullptr};
        };

        struct rounded_key
        {
            std::int32_t width;
            std::int32_t height;
            std::int32_t radius;
            std::uint32_t face;
            std::uint32_t edge;

            [[nodiscard]] bool operator==(const rounded_key&) const noexcept = default;
        };

        void gdi_canvas::rounded(const dock_rect& area, float radius, std::uint32_t face, std::uint32_t edge) noexcept
        {
            Gdiplus::GraphicsPath path;
            rounded_path(path, area, radius);
            const Gdiplus::SolidBrush brush(gp(face));
            const Gdiplus::Pen pen(gp(edge), 1.0f);
            m_graphics.FillPath(&brush, &path);
            m_graphics.DrawPath(&pen, &path);
        }

        // Control text is UTF-8. Whatever does not convert shows as nothing.
        int widen(const char* utf8, wchar_t* out, int capacity) noexcept
        {
            if (utf8 == nullptr)
                return 0;

            const int length = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out, capacity);
            return length > 0 ? length - 1 : 0;
        }
    }

    dock_rect expand_bounds(const dock_rect& area, std::int32_t margin) noexcept
    {
        return {area.x - margin, area.y - margin, area.width + 2 * margin, area.height + 2 * margin};
    }

    bool set_backend(render_backend requested) noexcept
    {
        if (requested == g_backend)
            return true;
        if (g_shared != &g_base)
            return false;

        switch (requested)
        {
        case render_backend::gdi:
            break;
        case render_backend::direct2d:
            if (!direct2d::gpu_available())
                return false;
            break;
        default:
            return false;
        }
        g_backend = requested;
        return true;
    }

    render_backend backend() noexcept { return g_backend; }

    bool gpu_painting(void* dc) noexcept
    {
        return g_backend == render_backend::direct2d && direct2d::gpu_active(static_cast<HDC>(dc));
    }

    frame::frame(void* dc) noexcept
    {
        static_assert(sizeof(shared_graphics) <= sizeof(m_storage));
        static_assert(alignof(shared_graphics) <= alignof(std::max_align_t));
        m_previous = g_shared;
        g_shared = ::new (m_storage) shared_graphics{};
        g_shared->dc = static_cast<HDC>(dc);
        g_shared->active = gdiplus_ready();
        g_shared->frame_clip_saved = g_shared->active && capture_clip(g_shared->dc, g_shared->frame_clip);
        g_shared->depth = 0;
    }

    frame::frame(void* dc, std::int32_t width, std::int32_t height, std::uint32_t background) noexcept
        : frame(dc)
    {
        if (g_backend == render_backend::direct2d && direct2d::gpu_begin_frame(static_cast<HDC>(dc), width, height, background))
        {
            m_gpu = true;
            g_shared->active = false;
        }
    }

    bool frame::finish() noexcept
    {
        if (!m_gpu)
            return true;
        while (g_shared->depth > 0)
        {
            const auto depth = g_shared->depth;
            unclip(depth <= 8 ? g_shared->clip_dc[depth - 1] : g_shared->dc);
        }
        m_gpu = false;
        return direct2d::gpu_end_frame();
    }

    frame::~frame()
    {
        // Release native clipping resources even if a panel returned before unclip.
        while (g_shared->depth > 0)
        {
            const auto depth = g_shared->depth;
            unclip(depth <= 8 ? g_shared->clip_dc[depth - 1] : g_shared->dc);
        }
        g_shared->graphics.reset();
        (void)finish();
        // Destroying a Graphics backed by a compatible bitmap can restore its last HDC clip. Put back the caller's clip.
        if (g_shared->frame_clip_saved)
            restore_clip(g_shared->dc, g_shared->frame_clip);
        g_shared->~shared_graphics();
        g_shared = static_cast<shared_graphics*>(m_previous);
    }

    void clip(void* dc_handle, const dock_rect& area) noexcept
    {
        const HDC dc = static_cast<HDC>(dc_handle);
        if (g_backend == render_backend::direct2d)
            direct2d::gpu_clip(dc, area);
        const std::int32_t slot = g_shared->depth < 8 ? g_shared->depth : 7;
        bool pushed = false;
        Gdiplus::Graphics* graphics = nullptr;

        // GDI+ can change the HDC's clip and SaveDC stack on a device-dependent bitmap. Preserve the application clip
        // explicitly, independently of the Graphics container. A null region means the HDC had no application clip.
        if (g_shared->depth < 8)
        {
            HRGN parent = nullptr;
            g_shared->clip_dc[slot] = dc;
            g_shared->clip_saved[slot] = intended_clip(dc, parent) ? copy_clip(parent, g_shared->clips[slot]) : capture_clip(dc, g_shared->clips[slot]);
            if (g_shared->clip_saved[slot])
            {
                g_shared->applied[slot] = CreateRectRgn(area.x, area.y, area.x + std::max(area.width, 0), area.y + std::max(area.height, 0));
                if (g_shared->applied[slot] == nullptr || (g_shared->clips[slot] != nullptr &&
                    CombineRgn(g_shared->applied[slot], g_shared->applied[slot], g_shared->clips[slot], RGN_AND) == ERROR))
                {
                    if (g_shared->clips[slot] != nullptr)
                        DeleteObject(g_shared->clips[slot]);
                    if (g_shared->applied[slot] != nullptr)
                        DeleteObject(g_shared->applied[slot]);
                    g_shared->clips[slot] = nullptr;
                    g_shared->applied[slot] = nullptr;
                    g_shared->clip_saved[slot] = false;
                }
            }
            if (!g_shared->clip_saved[slot])
                SaveDC(dc);
        }
        else
            SaveDC(dc);

        // The shared graphics is made before the limit is set, so the limit can be put on it and taken off again.
        if (g_shared->active && g_shared->dc == dc && g_shared->depth < 8)
        {
            g_shared->frame_had_clip = true;
            scoped_graphics lease(dc);
            graphics = &lease.get();
            g_shared->containers[slot] = graphics->BeginContainer();
            // A new container starts with the default quality, which does not smooth, so the setting is made again.
            quality(*graphics);
            graphics->SetClip(Gdiplus::Rect(area.x, area.y, area.width, area.height), Gdiplus::CombineModeIntersect);
            pushed = true;
        }

        if (g_shared->depth < 8 && g_shared->clip_saved[slot])
            SelectClipRgn(dc, g_shared->applied[slot]);
        else
            IntersectClipRect(dc, area.x, area.y, area.x + area.width, area.y + area.height);

        if (g_shared->depth < 8)
            g_shared->pushed[g_shared->depth] = pushed;

        ++g_shared->depth;
    }

    void unclip(void* dc_handle) noexcept
    {
        const HDC dc = static_cast<HDC>(dc_handle);

        if (g_shared->depth <= 0)
            return;
        if (g_backend == render_backend::direct2d)
            direct2d::gpu_unclip(dc);

        --g_shared->depth;

        if (g_shared->depth < 8 && g_shared->pushed[g_shared->depth] && g_shared->graphics)
            g_shared->graphics->EndContainer(g_shared->containers[g_shared->depth]);

        if (g_shared->depth < 8 && g_shared->clip_saved[g_shared->depth])
        {
            restore_clip(dc, g_shared->clips[g_shared->depth]);
            DeleteObject(g_shared->applied[g_shared->depth]);
            g_shared->applied[g_shared->depth] = nullptr;
            g_shared->clip_saved[g_shared->depth] = false;
        }
        else
            RestoreDC(dc, -1);

        if (g_shared->depth < 8)
            g_shared->clip_dc[g_shared->depth] = nullptr;
    }

    std::int32_t px(std::int32_t pixels) noexcept
    {
        return dock_model::scaled(pixels);
    }

    void image(void* dc, const dock_rect& area, const std::uint8_t* bgra, std::uint32_t width, std::uint32_t height) noexcept
    {
        if (bgra == nullptr || width == 0 || height == 0 || area.width <= 0 || area.height <= 0)
            return;

        if (g_backend == render_backend::direct2d && direct2d::gpu_active(static_cast<HDC>(dc)))
        {
            if (!direct2d::gpu_image(static_cast<HDC>(dc), area, bgra, width, height))
                direct2d::gpu_fail_frame();
            return;
        }
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = static_cast<LONG>(width);
        // A negative height says the first row is the top one.
        info.bmiHeader.biHeight = -static_cast<LONG>(height);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;

        const HDC target = static_cast<HDC>(dc);

        if (area.width == static_cast<std::int32_t>(width) && area.height == static_cast<std::int32_t>(height))
        {
            SetDIBitsToDevice(target, area.x, area.y, width, height, 0, 0, 0, height, bgra, &info, DIB_RGB_COLORS);
            return;
        }

        const int saved_mode = SetStretchBltMode(target, HALFTONE);
        SetBrushOrgEx(target, 0, 0, nullptr);
        StretchDIBits(target, area.x, area.y, area.width, area.height, 0, 0, static_cast<int>(width), static_cast<int>(height), bgra, &info, DIB_RGB_COLORS,
            SRCCOPY);
        SetStretchBltMode(target, saved_mode);
    }

    void fill(void* dc, const dock_rect& area, std::uint32_t colour) noexcept
    {
        if (g_backend == render_backend::direct2d && direct2d::gpu_active(static_cast<HDC>(dc)))
        {
            direct2d::gpu_fill(static_cast<HDC>(dc), area, colour);
            return;
        }
        const RECT rect{area.x, area.y, area.x + area.width, area.y + area.height};
        const HBRUSH brush = CreateSolidBrush(rgb(colour));
        FillRect(static_cast<HDC>(dc), &rect, brush);
        DeleteObject(brush);
    }

    void rounded(void* dc, const dock_rect& area, std::int32_t radius, std::uint32_t face, std::uint32_t edge) noexcept
    {
        if (!gdiplus_ready())
            return;

        const auto scaled_radius = px(radius);
        const rounded_key key{area.width, area.height, scaled_radius, face, edge};
        static thread_local sprite_cache<rounded_key, 128, 32768> cache;
        if (area.width > 1 && area.height > 1 && cache.paint(static_cast<HDC>(dc), area, 1, key,
            [&](shape_canvas& c, const dock_rect& inside) noexcept { c.rounded(inside, static_cast<float>(scaled_radius), face, edge); }))
            return;
        paint_shape(dc, [&](shape_canvas& c) noexcept { c.rounded(area, static_cast<float>(scaled_radius), face, edge); });
    }

    void outline(void* dc, const dock_rect& area, std::int32_t radius, std::uint32_t colour, float width) noexcept
    {
        if (!gdiplus_ready())
            return;
        paint_shape(dc,
            [&](shape_canvas& c) noexcept { c.outline(area, static_cast<float>(px(radius)), colour, width); });
    }

    namespace
    {
        // The layers of a shadow, drawn from the outside in so the weak outer ones lie under the strong inner ones.
        void gdi_canvas::shadow(const dock_rect& area, std::int32_t radius, std::int32_t spread, std::int32_t drop, float strength) noexcept
        {
            const std::int32_t reach = px(spread);
            const std::int32_t steps = std::min(reach, 12);

            for (std::int32_t i = steps; i >= 1; --i)
            {
                const float t = static_cast<float>(i) / static_cast<float>(steps);
                const std::int32_t grow = reach * i / steps;
                const dock_rect layer{area.x - grow, area.y - grow + px(drop), area.width + 2 * grow, area.height + 2 * grow};
                const float weight = (1.0f - t) * (1.0f - t) + 0.02f;
                const BYTE alpha = static_cast<BYTE>(std::clamp(strength * 255.0f * weight * 6.0f / static_cast<float>(steps), 0.0f, 255.0f));
                Gdiplus::GraphicsPath path;
                rounded_path(path, layer, static_cast<float>(px(radius) + grow));
                const Gdiplus::SolidBrush brush(Gdiplus::Color(alpha, 0, 0, 0));
                m_graphics.FillPath(&brush, &path);
            }
        }

        void gdi_canvas::gradient(const dock_rect& area, std::int32_t radius, std::uint32_t top, std::uint32_t bottom, std::uint32_t edge, bool light) noexcept
        {
            Gdiplus::GraphicsPath path;
            rounded_path(path, area, static_cast<float>(px(radius)));
            const Gdiplus::LinearGradientBrush brush(Gdiplus::Point(area.x, area.y), Gdiplus::Point(area.x, area.y + area.height), gp(top), gp(bottom));
            const Gdiplus::Pen pen(gp(edge), 1.0f);
            m_graphics.FillPath(&brush, &path);
            m_graphics.DrawPath(&pen, &path);

            if (light)
            {
                // One faint line just inside the top edge, between the round corners, as a lit rim.
                const float inset = static_cast<float>(px(radius)) * 0.8f + 1.0f;
                const Gdiplus::Pen shine(Gdiplus::Color(60, 255, 255, 255), 1.0f);
                const float line_y = static_cast<float>(area.y) + 1.5f;
                m_graphics.DrawLine(&shine, static_cast<float>(area.x) + inset, line_y, static_cast<float>(area.x + area.width) - inset, line_y);
            }
        }

        // What makes one raised box, so the same one can be drawn again from a picture.
        struct raised_key
        {
            std::int32_t width;
            std::int32_t height;
            float scale;
            std::int32_t radius;
            std::int32_t spread;
            std::int32_t drop;
            std::int32_t strength;
            std::uint32_t top;
            std::uint32_t bottom;
            std::uint32_t edge;
            std::int32_t light;

            [[nodiscard]] bool operator==(const raised_key&) const noexcept = default;
        };
    }

    void shadow(void* dc, const dock_rect& area, std::int32_t radius, std::int32_t spread, std::int32_t drop, float strength) noexcept
    {
        if (!gdiplus_ready() || spread <= 0)
            return;
        paint_shape(dc,
            [&](shape_canvas& c) noexcept { c.shadow(area, radius, spread, drop, strength); });
    }

    void gradient(void* dc, const dock_rect& area, std::int32_t radius, std::uint32_t top, std::uint32_t bottom, std::uint32_t edge, bool light) noexcept
    {
        if (!gdiplus_ready() || area.width <= 1 || area.height <= 1)
            return;
        paint_shape(dc,
            [&](shape_canvas& c) noexcept { c.gradient(area, radius, top, bottom, edge, light); });
    }

    void raised(void* dc, const dock_rect& area, std::int32_t radius, std::uint32_t top, std::uint32_t bottom, std::uint32_t edge, bool light, std::int32_t spread,
        std::int32_t drop, float strength) noexcept
    {
        if (!gdiplus_ready() || area.width <= 1 || area.height <= 1)
            return;

        raised_key key{};
        key.width = area.width;
        key.height = area.height;
        key.scale = dock_model::scale();
        key.radius = radius;
        key.spread = spread;
        key.drop = drop;
        key.strength = static_cast<std::int32_t>(strength * 1000.0f);
        key.top = top;
        key.bottom = bottom;
        key.edge = edge;
        key.light = light ? 1 : 0;

        const std::int32_t margin = px(spread) + px(drop) + 2;
        const auto render = [&](shape_canvas& c, const dock_rect& inside) noexcept {
            if (spread > 0)
                c.shadow(inside, radius, spread, drop, strength);
            c.gradient(inside, radius, top, bottom, edge, light);
        };

        static thread_local sprite_cache<raised_key, 96, 262144> cache;
        if (cache.paint(static_cast<HDC>(dc), area, margin, key, render))
            return;

        paint_shape(dc,
            [&](shape_canvas& c) noexcept { render(c, area); });
    }

    void ellipse(void* dc, const dock_rect& area, std::uint32_t face, std::uint32_t edge) noexcept
    {
        if (!gdiplus_ready())
            return;
        paint_shape(dc, [&](shape_canvas& c) noexcept { c.ellipse(area, face, edge); });
    }

    namespace
    {
        void gdi_canvas::outline(const dock_rect& area, float radius, std::uint32_t colour, float width) noexcept
        {
            Gdiplus::GraphicsPath path;
            rounded_path(path, area, radius);
            const Gdiplus::Pen pen(gp(colour), width);
            m_graphics.DrawPath(&pen, &path);
        }

        void gdi_canvas::ellipse(const dock_rect& area, std::uint32_t face, std::uint32_t edge) noexcept
        {
            const Gdiplus::RectF box(static_cast<float>(area.x) + 0.5f, static_cast<float>(area.y) + 0.5f,
                static_cast<float>(area.width) - 1.0f, static_cast<float>(area.height) - 1.0f);
            const Gdiplus::SolidBrush brush(gp(face));
            const Gdiplus::Pen pen(gp(edge), 1.0f);
            m_graphics.FillEllipse(&brush, box);
            m_graphics.DrawEllipse(&pen, box);
        }

        void gdi_canvas::disc(float centre_x, float centre_y, float radius, std::uint32_t face, std::uint32_t edge, float edge_width) noexcept
        {
            // The edge is drawn through the middle of its width, so the circle is pulled in by half of it to keep its size.
            const float r = std::max(radius - edge_width * 0.5f, 0.5f);
            const Gdiplus::RectF box(centre_x - r, centre_y - r, r * 2.0f, r * 2.0f);
            const Gdiplus::SolidBrush brush(gp(face));
            m_graphics.FillEllipse(&brush, box);

            if (edge_width > 0.0f)
            {
                const Gdiplus::Pen pen(gp(edge), edge_width);
                m_graphics.DrawEllipse(&pen, box);
            }
        }
    }

    void disc(void* dc, float centre_x, float centre_y, float radius, std::uint32_t face, std::uint32_t edge, float edge_width) noexcept
    {
        if (!gdiplus_ready())
            return;
        paint_shape(dc, [&](shape_canvas& c) noexcept { c.disc(centre_x, centre_y, radius, face, edge, edge_width); });
    }

    layer::layer(void* dc, const dock_rect& area, std::int32_t scale) noexcept
        : m_dc(dc), m_area(area), m_scale(std::max(scale, 1))
    {
        if (!gdiplus_ready() || area.width <= 0 || area.height <= 0)
            return;

        if (g_backend == render_backend::direct2d && direct2d::gpu_active(static_cast<HDC>(dc)))
        {
            m_native_layer = direct2d::gpu_begin_layer(static_cast<HDC>(dc), area.width * m_scale, area.height * m_scale);
            if (m_native_layer == nullptr)
                direct2d::gpu_fail_frame();
            return;
        }

        auto* bitmap = new Gdiplus::Bitmap(area.width * m_scale, area.height * m_scale, PixelFormat32bppPARGB);
        auto* graphics = new Gdiplus::Graphics(bitmap);
        graphics->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        graphics->SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        m_bitmap = bitmap;
        m_graphics = graphics;
    }

    layer::~layer()
    {
        flush();
    }

    void layer::disc(float centre_x, float centre_y, float radius, std::uint32_t face, std::uint32_t edge, float edge_width) noexcept
    {
        if (m_graphics == nullptr && m_native_layer == nullptr)
            return;

        const float k = static_cast<float>(m_scale);
        const float cx = (centre_x - static_cast<float>(m_area.x)) * k;
        const float cy = (centre_y - static_cast<float>(m_area.y)) * k;
        const float width = edge_width * k;
        if (m_native_layer != nullptr)
        {
            static_cast<direct2d::canvas*>(m_native_layer)->disc(cx, cy, radius * k, face, edge, width);
            return;
        }
        auto& g = *static_cast<Gdiplus::Graphics*>(m_graphics);
        const float r = std::max(radius * k - width * 0.5f, 0.5f);
        const Gdiplus::RectF box(cx - r, cy - r, r * 2.0f, r * 2.0f);
        const Gdiplus::SolidBrush brush(gp(face));
        g.FillEllipse(&brush, box);

        if (width > 0.0f)
        {
            const Gdiplus::Pen pen(gp(edge), width);
            g.DrawEllipse(&pen, box);
        }
    }

    void layer::polyline(const point* points, std::uint32_t count, std::uint32_t colour, float width) noexcept
    {
        if ((m_graphics == nullptr && m_native_layer == nullptr) || count < 2)
            return;

        const float k = static_cast<float>(m_scale);
        count = std::min<std::uint32_t>(count, 64);
        if (m_native_layer != nullptr)
        {
            point converted[64];
            for (std::uint32_t i = 0; i < count; ++i)
                converted[i] = {(points[i].x - static_cast<float>(m_area.x)) * k, (points[i].y - static_cast<float>(m_area.y)) * k};
            static_cast<direct2d::canvas*>(m_native_layer)->polyline(converted, count, colour, width * k);
            return;
        }
        auto& g = *static_cast<Gdiplus::Graphics*>(m_graphics);
        Gdiplus::PointF converted[64];
        for (std::uint32_t i = 0; i < count; ++i)
            converted[i] = Gdiplus::PointF((points[i].x - static_cast<float>(m_area.x)) * k, (points[i].y - static_cast<float>(m_area.y)) * k);

        Gdiplus::Pen pen(gp(colour), width * k);
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        pen.SetStartCap(Gdiplus::LineCapRound);
        pen.SetEndCap(Gdiplus::LineCapRound);
        g.DrawLines(&pen, converted, static_cast<INT>(count));
    }

    void layer::polygon(const point* points, std::uint32_t count, std::uint32_t colour) noexcept
    {
        if ((m_graphics == nullptr && m_native_layer == nullptr) || count < 3)
            return;

        const float k = static_cast<float>(m_scale);
        count = std::min<std::uint32_t>(count, 64);
        if (m_native_layer != nullptr)
        {
            point converted[64];
            for (std::uint32_t i = 0; i < count; ++i)
                converted[i] = {(points[i].x - static_cast<float>(m_area.x)) * k, (points[i].y - static_cast<float>(m_area.y)) * k};
            static_cast<direct2d::canvas*>(m_native_layer)->polygon(converted, count, colour);
            return;
        }
        auto& g = *static_cast<Gdiplus::Graphics*>(m_graphics);
        Gdiplus::PointF converted[64];
        for (std::uint32_t i = 0; i < count; ++i)
            converted[i] = Gdiplus::PointF((points[i].x - static_cast<float>(m_area.x)) * k, (points[i].y - static_cast<float>(m_area.y)) * k);

        Gdiplus::SolidBrush brush(gp(colour));
        g.FillPolygon(&brush, converted, static_cast<INT>(count));
    }

    void layer::flush() noexcept
    {
        const auto composite = [&](Gdiplus::Bitmap& bitmap) noexcept {
            scoped_graphics lease(static_cast<HDC>(m_dc));
            Gdiplus::Graphics& g = lease.get();
            const Gdiplus::InterpolationMode mode = g.GetInterpolationMode();
            g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            g.DrawImage(&bitmap, Gdiplus::Rect(m_area.x, m_area.y, m_area.width, m_area.height), 0, 0, m_area.width * m_scale, m_area.height * m_scale,
                Gdiplus::UnitPixel);
            g.SetInterpolationMode(mode);
        };

        if (m_native_layer != nullptr)
        {
            direct2d::gpu_end_layer(static_cast<HDC>(m_dc), m_area);
            m_native_layer = nullptr;
            return;
        }

        if (m_graphics == nullptr)
            return;
        delete static_cast<Gdiplus::Graphics*>(m_graphics);
        m_graphics = nullptr;
        auto* bitmap = static_cast<Gdiplus::Bitmap*>(m_bitmap);
        m_bitmap = nullptr;
        composite(*bitmap);
        delete bitmap;
    }

    namespace
    {
        void gdi_canvas::polygon(const point* points, std::uint32_t count, std::uint32_t colour) noexcept
        {
            Gdiplus::PointF converted[64];
            count = std::min<std::uint32_t>(count, 64);

            for (std::uint32_t i = 0; i < count; ++i)
                converted[i] = Gdiplus::PointF(points[i].x, points[i].y);

            const Gdiplus::SolidBrush brush(gp(colour));
            m_graphics.FillPolygon(&brush, converted, static_cast<INT>(count));
        }

        void gdi_canvas::polyline(const point* points, std::uint32_t count, std::uint32_t colour, float width) noexcept
        {
            Gdiplus::PointF converted[64];
            count = std::min<std::uint32_t>(count, 64);

            for (std::uint32_t i = 0; i < count; ++i)
                converted[i] = Gdiplus::PointF(points[i].x, points[i].y);

            Gdiplus::Pen pen(gp(colour), width);
            pen.SetLineJoin(Gdiplus::LineJoinRound);
            pen.SetStartCap(Gdiplus::LineCapRound);
            pen.SetEndCap(Gdiplus::LineCapRound);
            m_graphics.DrawLines(&pen, converted, static_cast<INT>(count));
        }
    }

    void polygon(void* dc, const point* points, std::uint32_t count, std::uint32_t colour) noexcept
    {
        if (count < 3 || !gdiplus_ready())
            return;
        paint_shape(dc, [&](shape_canvas& c) noexcept { c.polygon(points, count, colour); });
    }

    void polyline(void* dc, const point* points, std::uint32_t count, std::uint32_t colour, float width) noexcept
    {
        if (count < 2 || !gdiplus_ready())
            return;
        paint_shape(dc, [&](shape_canvas& c) noexcept { c.polyline(points, count, colour, width); });
    }

    namespace
    {
        constexpr int k_text_capacity = 512;

        struct font_cache
        {
            struct entry
            {
                LOGFONTW face{};
                HFONT font{nullptr};
            };

            static constexpr std::uint32_t k_capacity = 16;
            entry entries[k_capacity]{};
            std::uint32_t next{0};

            ~font_cache()
            {
                for (const auto& entry : entries)
                    if (entry.font != nullptr)
                        DeleteObject(entry.font);
            }
        };

        // The font in dc with the weight and underline the flags ask for, or null when the font is fine as it is.
        // The caller may select the borrowed font until the measurement or draw finishes.
        [[nodiscard]] HFONT variant_font(HDC dc, std::uint32_t flags) noexcept
        {
            if ((flags & (text_bold | text_underline)) == 0)
                return nullptr;

            const HFONT current = static_cast<HFONT>(GetCurrentObject(dc, OBJ_FONT));
            LOGFONTW face{};

            if (current == nullptr || GetObjectW(current, sizeof(face), &face) == 0)
                return nullptr;

            if ((flags & text_bold) != 0)
                face.lfWeight = FW_SEMIBOLD;

            if ((flags & text_underline) != 0)
                face.lfUnderline = TRUE;

            static thread_local font_cache cache;
            for (const auto& entry : cache.entries)
                if (entry.font != nullptr && std::memcmp(&entry.face, &face, sizeof(face)) == 0)
                    return entry.font;

            const HFONT font = CreateFontIndirectW(&face);
            if (font == nullptr)
                return nullptr;

            auto& slot = cache.entries[cache.next];
            cache.next = (cache.next + 1) % font_cache::k_capacity;
            if (slot.font != nullptr)
                DeleteObject(slot.font);
            slot = {face, font};
            return font;
        }

        [[nodiscard]] UINT format_of(std::uint32_t flags) noexcept
        {
            UINT format = DT_NOPREFIX;
            format |= (flags & text_center) != 0 ? DT_CENTER : (flags & text_right) != 0 ? DT_RIGHT : DT_LEFT;

            if ((flags & text_wrap) != 0)
                format |= DT_WORDBREAK;
            else
                format |= DT_SINGLELINE | DT_VCENTER;

            if ((flags & text_ellipsis) != 0)
                format |= DT_END_ELLIPSIS;

            return format;
        }
    }

    std::int32_t text_width(void* dc_handle, const char* utf8, std::uint32_t flags) noexcept
    {
        const HDC dc = static_cast<HDC>(dc_handle);
        wchar_t wide[k_text_capacity]{};
        const int length = widen(utf8, wide, k_text_capacity);
        const HFONT font = variant_font(dc, flags);
        const HGDIOBJ previous = font != nullptr ? SelectObject(dc, font) : nullptr;
        SIZE size{};
        GetTextExtentPoint32W(dc, wide, length, &size);

        if (font != nullptr)
            SelectObject(dc, previous);

        return size.cx;
    }

    std::int32_t text_height(void* dc_handle, const char* utf8, std::int32_t width, std::uint32_t flags) noexcept
    {
        const HDC dc = static_cast<HDC>(dc_handle);
        wchar_t wide[k_text_capacity]{};
        const int length = widen(utf8, wide, k_text_capacity);
        const HFONT font = variant_font(dc, flags);
        const HGDIOBJ previous = font != nullptr ? SelectObject(dc, font) : nullptr;
        RECT rect{0, 0, width, 0};
        DrawTextW(dc, wide, length, &rect, format_of(flags) | DT_CALCRECT);

        if (font != nullptr)
            SelectObject(dc, previous);

        return rect.bottom - rect.top;
    }

    void text(void* dc_handle, const dock_rect& area, const char* utf8, std::uint32_t colour, std::uint32_t flags) noexcept
    {
        const HDC dc = static_cast<HDC>(dc_handle);
        wchar_t wide[k_text_capacity]{};
        const int length = widen(utf8, wide, k_text_capacity);
        RECT rect{area.x, area.y, area.x + area.width, area.y + area.height};
        const HFONT font = variant_font(dc, flags);
        const HGDIOBJ previous = font != nullptr ? SelectObject(dc, font) : nullptr;
        if (g_backend == render_backend::direct2d && direct2d::gpu_active(dc))
        {
            if (!direct2d::gpu_text(dc, area, wide, length, colour, format_of(flags)))
                direct2d::gpu_fail_frame();
            if (font != nullptr)
                SelectObject(dc, previous);
            return;
        }
        SetTextColor(dc, rgb(colour));
        // Restoring a clip puts the background mode back to opaque, which would paint a box behind the text.
        SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, wide, length, &rect, format_of(flags));

        if (font != nullptr)
            SelectObject(dc, previous);
    }

    std::int32_t text_width(void* dc_handle, const wchar_t* text, std::int32_t length, std::uint32_t flags) noexcept
    {
        const HDC dc = static_cast<HDC>(dc_handle);
        const HFONT font = variant_font(dc, flags);
        const HGDIOBJ previous = font != nullptr ? SelectObject(dc, font) : nullptr;
        SIZE size{};
        GetTextExtentPoint32W(dc, text, length, &size);

        if (font != nullptr)
            SelectObject(dc, previous);

        return size.cx;
    }

    void text(void* dc_handle, const dock_rect& area, const wchar_t* text, std::int32_t length, std::uint32_t colour, std::uint32_t flags) noexcept
    {
        const HDC dc = static_cast<HDC>(dc_handle);
        RECT rect{area.x, area.y, area.x + area.width, area.y + area.height};
        const HFONT font = variant_font(dc, flags);
        const HGDIOBJ previous = font != nullptr ? SelectObject(dc, font) : nullptr;
        if (g_backend == render_backend::direct2d && direct2d::gpu_active(dc))
        {
            if (!direct2d::gpu_text(dc, area, text, length, colour, format_of(flags)))
                direct2d::gpu_fail_frame();
            if (font != nullptr)
                SelectObject(dc, previous);
            return;
        }
        SetTextColor(dc, rgb(colour));
        DrawTextW(dc, text, length, &rect, format_of(flags));

        if (font != nullptr)
            SelectObject(dc, previous);
    }

    void caret_positions(void* dc_handle, const wchar_t* text, std::int32_t length, std::int32_t* xs) noexcept
    {
        xs[0] = 0;

        if (length <= 0)
            return;

        // The extent after each character, which is where the caret goes after it.
        int partial[k_text_capacity]{};
        const int count = std::min<int>(length, k_text_capacity);
        SIZE size{};
        GetTextExtentExPointW(static_cast<HDC>(dc_handle), text, count, 0, nullptr, partial, &size);

        for (int i = 0; i < count; ++i)
            xs[i + 1] = partial[i];

        for (int i = count; i < length; ++i)
            xs[i + 1] = partial[count - 1];
    }

    static void icon_into(shape_canvas& g, icon_kind kind, const dock_rect& box, std::uint32_t colour) noexcept
    {
        const float left = static_cast<float>(box.x);
        const float top = static_cast<float>(box.y);
        const float right = static_cast<float>(box.x + box.width);
        const float bottom = static_cast<float>(box.y + box.height);
        const float mid_x = (left + right) / 2.0f;
        const float mid_y = (top + bottom) / 2.0f;
        // Strokes are a little under two pixels at 96 dpi, which stays soft and readable once smoothed.
        const float stroke = std::max(1.5f, 1.75f * static_cast<float>(px(100)) / 100.0f);
        const float inset = static_cast<float>(px(1));
        // The line ends are round and reach half a stroke past their points, so they are pulled in by as much.
        const float cap = stroke / 2.0f;

        switch (kind)
        {
        case icon_kind::plus:
        {
            const point horizontal[2] = {{left + cap, mid_y}, {right - cap, mid_y}};
            const point vertical[2] = {{mid_x, top + cap}, {mid_x, bottom - cap}};
            g.polyline(horizontal, 2, colour, stroke);
            g.polyline(vertical, 2, colour, stroke);
            break;
        }
        case icon_kind::play:
        {
            const point triangle[3] = {{left + static_cast<float>(px(2)), top}, {right, mid_y}, {left + static_cast<float>(px(2)), bottom}};
            g.polygon(triangle, 3, colour);
            break;
        }
        case icon_kind::cross:
        {
            const point down[2] = {{left + inset + cap, top + inset + cap}, {right - inset - cap, bottom - inset - cap}};
            const point up[2] = {{right - inset - cap, top + inset + cap}, {left + inset + cap, bottom - inset - cap}};
            g.polyline(down, 2, colour, stroke);
            g.polyline(up, 2, colour, stroke);
            break;
        }
        case icon_kind::menu:
            for (int row = 0; row < 3; ++row)
            {
                const float y = top + static_cast<float>(px(2) + row * px(4));
                const point bar[2] = {{left + cap, y}, {right - cap, y}};
                g.polyline(bar, 2, colour, stroke);
            }

            break;
        case icon_kind::check:
        {
            const point mark[3] = {{left + inset + cap, top + static_cast<float>(px(6))}, {left + static_cast<float>(px(4)), bottom - static_cast<float>(px(2)) - cap * 0.5f},
                {right - inset - cap * 0.5f, top + static_cast<float>(px(2)) + cap * 0.5f}};
            g.polyline(mark, 3, colour, stroke);
            break;
        }
        case icon_kind::trash:
        {
            const float lid = top + static_cast<float>(px(3));
            const float thin = stroke * 0.85f;
            const point bar[2] = {{left + inset, lid}, {right - inset, lid}};
            const point handle[2] = {{mid_x - static_cast<float>(px(2)), top + inset}, {mid_x + static_cast<float>(px(2)), top + inset}};
            const point body[5] = {{left + static_cast<float>(px(2)), lid}, {left + static_cast<float>(px(3)), bottom - inset},
                {right - static_cast<float>(px(3)), bottom - inset}, {right - static_cast<float>(px(2)), lid}, {left + static_cast<float>(px(2)), lid}};
            g.polyline(bar, 2, colour, thin);
            g.polyline(handle, 2, colour, thin);
            g.polyline(body, 5, colour, thin);
            break;
        }
        case icon_kind::stack:
        {
            const float thin = stroke * 0.85f;
            const float s = static_cast<float>(px(3));
            const point back[3] = {{left + s, top + inset}, {right - inset, top + inset}, {right - inset, bottom - s}};
            const point front[5] = {{left + inset, top + s}, {right - s, top + s}, {right - s, bottom - inset}, {left + inset, bottom - inset}, {left + inset, top + s}};
            g.polyline(back, 3, colour, thin);
            g.polyline(front, 5, colour, thin);
            break;
        }
        case icon_kind::arrow_down:
        {
            const float thin = stroke * 0.9f;
            const float base = bottom - inset;
            const point line[2] = {{mid_x, top + inset}, {mid_x, base - static_cast<float>(px(3))}};
            const point head[3] = {{mid_x - static_cast<float>(px(3)), base - static_cast<float>(px(6))}, {mid_x, base - static_cast<float>(px(3))},
                {mid_x + static_cast<float>(px(3)), base - static_cast<float>(px(6))}};
            const point floor[2] = {{left + inset, base}, {right - inset, base}};
            g.polyline(line, 2, colour, thin);
            g.polyline(head, 3, colour, thin);
            g.polyline(floor, 2, colour, thin);
            break;
        }
        case icon_kind::clock:
        {
            const float thin = stroke * 0.85f;
            const float radius = std::min(right - left, bottom - top) / 2.0f - inset;
            point ring[25];

            for (int i = 0; i < 25; ++i)
            {
                const float angle = static_cast<float>(i) * 6.2831853f / 24.0f;
                ring[i] = {mid_x + radius * std::cos(angle), mid_y + radius * std::sin(angle)};
            }

            const point hands[3] = {{mid_x, top + inset + static_cast<float>(px(3))}, {mid_x, mid_y}, {mid_x + static_cast<float>(px(3)), mid_y + static_cast<float>(px(2))}};
            g.polyline(ring, 25, colour, thin);
            g.polyline(hands, 3, colour, thin);
            break;
        }
        case icon_kind::panel:
        {
            const float thin = stroke * 0.85f;
            const float split = top + (bottom - top) * 0.6f;
            const point frame[5] = {{left + inset, top + inset}, {right - inset, top + inset}, {right - inset, bottom - inset}, {left + inset, bottom - inset}, {left + inset, top + inset}};
            const point rule[2] = {{left + inset, split}, {right - inset, split}};
            g.polyline(frame, 5, colour, thin);
            g.polyline(rule, 2, colour, thin);
            break;
        }
        case icon_kind::filter:
        {
            const float thin = stroke * 0.85f;
            const float neck = static_cast<float>(px(2));
            const point funnel[7] = {{left + inset, top + inset}, {right - inset, top + inset}, {mid_x + neck * 0.75f, mid_y}, {mid_x + neck * 0.75f, bottom - inset},
                {mid_x - neck * 0.75f, bottom - static_cast<float>(px(3))}, {mid_x - neck * 0.75f, mid_y}, {left + inset, top + inset}};
            g.polyline(funnel, 7, colour, thin);
            break;
        }
        case icon_kind::undo:
        case icon_kind::redo:
        {
            // Drawn for undo and mirrored for redo. The box is 12 units wide, whatever the scale.
            const float u = (right - left) / 12.0f;
            const float thin = stroke * 0.9f;
            const bool flip = kind == icon_kind::redo;
            const auto at = [&](float x, float y) { return point{left + (flip ? 12.0f - x : x) * u, top + y * u}; };
            const point head[3] = {at(4.5f, 1.5f), at(1.5f, 4.5f), at(4.5f, 7.5f)};
            const point body[4] = {at(1.5f, 4.5f), at(7.0f, 4.5f), at(10.5f, 6.5f), at(7.5f, 10.0f)};
            g.polyline(head, 3, colour, thin);
            g.polyline(body, 4, colour, thin);
            break;
        }
        case icon_kind::stop:
        {
            const float u = (right - left) / 12.0f;
            const point square[4] = {{left + 2.0f * u, top + 2.0f * u}, {left + 10.0f * u, top + 2.0f * u}, {left + 10.0f * u, top + 10.0f * u}, {left + 2.0f * u, top + 10.0f * u}};
            g.polygon(square, 4, colour);
            break;
        }
        case icon_kind::pause:
        {
            const float u = (right - left) / 12.0f;
            const point first[4] = {{left + 2.5f * u, top + 1.5f * u}, {left + 5.0f * u, top + 1.5f * u}, {left + 5.0f * u, top + 10.5f * u}, {left + 2.5f * u, top + 10.5f * u}};
            const point second[4] = {{left + 7.0f * u, top + 1.5f * u}, {left + 9.5f * u, top + 1.5f * u}, {left + 9.5f * u, top + 10.5f * u}, {left + 7.0f * u, top + 10.5f * u}};
            g.polygon(first, 4, colour);
            g.polygon(second, 4, colour);
            break;
        }
        case icon_kind::save:
        {
            const float u = (right - left) / 12.0f;
            const float thin = stroke * 0.85f;
            const auto at = [&](float x, float y) { return point{left + x * u, top + y * u}; };
            const point body[6] = {at(1.0f, 1.0f), at(8.5f, 1.0f), at(11.0f, 3.5f), at(11.0f, 11.0f), at(1.0f, 11.0f), at(1.0f, 1.0f)};
            const point shutter[4] = {at(3.5f, 1.0f), at(3.5f, 4.0f), at(7.5f, 4.0f), at(7.5f, 1.0f)};
            const point label[4] = {at(3.0f, 11.0f), at(3.0f, 7.0f), at(9.0f, 7.0f), at(9.0f, 11.0f)};
            g.polyline(body, 6, colour, thin);
            g.polyline(shutter, 4, colour, thin);
            g.polyline(label, 4, colour, thin);
            break;
        }
        case icon_kind::folder:
        {
            const float u = (right - left) / 12.0f;
            const float thin = stroke * 0.85f;
            const auto at = [&](float x, float y) { return point{left + x * u, top + y * u}; };
            const point outline[7] = {at(1.0f, 2.5f), at(4.5f, 2.5f), at(6.0f, 4.0f), at(11.0f, 4.0f), at(11.0f, 10.0f), at(1.0f, 10.0f), at(1.0f, 2.5f)};
            g.polyline(outline, 7, colour, thin);
            break;
        }
        case icon_kind::sun:
        {
            const float u = (right - left) / 12.0f;
            const float thin = stroke * 0.85f;
            const float radius = 2.6f * u;
            point ring[25];

            for (int i = 0; i < 25; ++i)
            {
                const float angle = static_cast<float>(i) * 6.2831853f / 24.0f;
                ring[i] = {mid_x + radius * std::cos(angle), mid_y + radius * std::sin(angle)};
            }

            g.polyline(ring, 25, colour, thin);

            for (int i = 0; i < 8; ++i)
            {
                const float angle = static_cast<float>(i) * 6.2831853f / 8.0f;
                const point ray[2] = {{mid_x + 4.1f * u * std::cos(angle), mid_y + 4.1f * u * std::sin(angle)},
                    {mid_x + 5.4f * u * std::cos(angle), mid_y + 5.4f * u * std::sin(angle)}};
                g.polyline(ray, 2, colour, thin);
            }

            break;
        }
        case icon_kind::moon:
        {
            // A disc of radius 5 with a disc of radius 4.2 taken off its upper right, in a box 12 units wide. The two arcs
            // meet where the circles cross.
            const float u = (right - left) / 12.0f;
            const float rad = 3.1415927f / 180.0f;
            point crescent[32];
            std::uint32_t count = 0;

            for (int i = 0; i <= 16; ++i)
            {
                const float angle = (10.8f + 248.4f * static_cast<float>(i) / 16.0f) * rad;
                crescent[count++] = {left + (6.0f + 5.0f * std::cos(angle)) * u, top + (6.0f + 5.0f * std::sin(angle)) * u};
            }

            for (int i = 0; i <= 12; ++i)
            {
                const float angle = (215.0f - 160.0f * static_cast<float>(i) / 12.0f) * rad;
                crescent[count++] = {left + (8.5f + 4.2f * std::cos(angle)) * u, top + (3.5f + 4.2f * std::sin(angle)) * u};
            }

            g.polygon(crescent, count, colour);
            break;
        }
        case icon_kind::layout:
        {
            const float u = (right - left) / 12.0f;
            const float thin = stroke * 0.85f;
            const auto at = [&](float x, float y) { return point{left + x * u, top + y * u}; };
            const point frame[5] = {at(1.0f, 1.5f), at(11.0f, 1.5f), at(11.0f, 10.5f), at(1.0f, 10.5f), at(1.0f, 1.5f)};
            const point vertical[2] = {at(5.0f, 1.5f), at(5.0f, 10.5f)};
            const point horizontal[2] = {at(5.0f, 6.0f), at(11.0f, 6.0f)};
            g.polyline(frame, 5, colour, thin);
            g.polyline(vertical, 2, colour, thin);
            g.polyline(horizontal, 2, colour, thin);
            break;
        }
        case icon_kind::home:
        {
            const float u = (right - left) / 12.0f;
            const float thin = stroke * 0.85f;
            const auto at = [&](float x, float y) { return point{left + x * u, top + y * u}; };
            const point roof[3] = {at(0.8f, 6.0f), at(6.0f, 1.3f), at(11.2f, 6.0f)};
            const point walls[4] = {at(2.4f, 5.0f), at(2.4f, 10.7f), at(9.6f, 10.7f), at(9.6f, 5.0f)};
            const point door[4] = {at(4.9f, 10.7f), at(4.9f, 7.6f), at(7.1f, 7.6f), at(7.1f, 10.7f)};
            g.polyline(roof, 3, colour, thin);
            g.polyline(walls, 4, colour, thin);
            g.polyline(door, 4, colour, thin);
            break;
        }
        case icon_kind::code:
        {
            const float u = (right - left) / 12.0f;
            const float thin = stroke * 0.85f;
            const auto at = [&](float x, float y) { return point{left + x * u, top + y * u}; };
            const point open[3] = {at(4.4f, 2.8f), at(1.2f, 6.0f), at(4.4f, 9.2f)};
            const point close[3] = {at(7.6f, 2.8f), at(10.8f, 6.0f), at(7.6f, 9.2f)};
            g.polyline(open, 3, colour, thin);
            g.polyline(close, 3, colour, thin);
            break;
        }
        case icon_kind::grid:
        {
            const float u = (right - left) / 12.0f;
            const float thin = stroke * 0.85f;
            const auto at = [&](float x, float y) { return point{left + x * u, top + y * u}; };

            for (int row = 0; row < 2; ++row)
            {
                for (int column = 0; column < 2; ++column)
                {
                    const float x = 1.5f + 5.0f * static_cast<float>(column);
                    const float y = 1.5f + 5.0f * static_cast<float>(row);
                    const point box[5] = {at(x, y), at(x + 3.5f, y), at(x + 3.5f, y + 3.5f), at(x, y + 3.5f), at(x, y)};
                    g.polyline(box, 5, colour, thin);
                }
            }

            break;
        }
        case icon_kind::list:
        {
            const float u = (right - left) / 12.0f;
            const float thin = stroke * 0.85f;
            const auto at = [&](float x, float y) { return point{left + x * u, top + y * u}; };

            for (int row = 0; row < 3; ++row)
            {
                const float y = 2.5f + 3.5f * static_cast<float>(row);
                const point dot[2] = {at(1.3f, y), at(2.2f, y)};
                const point line[2] = {at(4.0f, y), at(11.0f, y)};
                g.polyline(dot, 2, colour, thin * 1.4f);
                g.polyline(line, 2, colour, thin);
            }

            break;
        }
        case icon_kind::eye:
        case icon_kind::eye_off:
        {
            const float u = (right - left) / 12.0f;
            const float thin = stroke * 0.85f;
            const auto at = [&](float x, float y) { return point{left + x * u, top + y * u}; };
            constexpr int k_steps = 8;
            point lid_top[k_steps + 1];
            point lid_bottom[k_steps + 1];

            // The two lids meet at the corners of the eye, and each is half a sine wave.
            for (int i = 0; i <= k_steps; ++i)
            {
                const float t = static_cast<float>(i) / static_cast<float>(k_steps);
                const float lift = 3.3f * std::sin(3.1415927f * t);
                lid_top[i] = at(0.8f + 10.4f * t, 6.0f - lift);
                lid_bottom[i] = at(0.8f + 10.4f * t, 6.0f + lift);
            }

            g.polyline(lid_top, k_steps + 1, colour, thin);
            g.polyline(lid_bottom, k_steps + 1, colour, thin);

            if (kind == icon_kind::eye)
            {
                g.disc(mid_x, mid_y, 1.7f * u, colour, colour, 0.0f);
            }
            else
            {
                const point slash[2] = {at(2.0f, 10.6f), at(10.0f, 1.4f)};
                g.polyline(slash, 2, colour, thin * 1.15f);
            }

            break;
        }
        case icon_kind::none:
            break;
        }
    }

    void icon(void* dc, icon_kind kind, const dock_rect& box, std::uint32_t colour) noexcept
    {
        if (kind == icon_kind::none || !gdiplus_ready())
            return;

        struct icon_key
        {
            icon_kind kind;
            std::int32_t width;
            std::int32_t height;
            float scale;
            std::uint32_t colour;

            [[nodiscard]] bool operator==(const icon_key&) const noexcept = default;
        };

        const icon_key key{kind, box.width, box.height, dock_model::scale(), colour};
        const auto margin = std::max(px(2), 2);
        static thread_local sprite_cache<icon_key, 128, 16384> cache;
        if (box.width == box.height && box.width >= px(10) && cache.paint(static_cast<HDC>(dc), box, margin, key,
            [&](shape_canvas& c, const dock_rect& inside) noexcept { icon_into(c, kind, inside, colour); }))
            return;

        paint_shape(dc, [&](shape_canvas& c) noexcept { icon_into(c, kind, box, colour); });
    }
}
