#include <chrome/controls/core/draw_direct2d.hpp>
#include <chrome/zone_hooks.hpp>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dxgi.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <new>
#include <optional>

namespace chrome::draw::direct2d
{
    namespace
    {
        template<class T>
        void release(T*& value) noexcept
        {
            if (value != nullptr)
                value->Release();
            value = nullptr;
        }

        [[nodiscard]] D2D1_RECT_F rect_of(const dock_rect& area) noexcept
        {
            return D2D1::RectF(static_cast<float>(area.x), static_cast<float>(area.y),
                static_cast<float>(area.x + area.width), static_cast<float>(area.y + area.height));
        }
    }

    struct gpu_surface
    {
        ID2D1Bitmap1* bitmap{nullptr};
        std::int32_t width{0};
        std::int32_t height{0};
        std::uint64_t generation{0};

        ~gpu_surface() { release(bitmap); }
    };

    namespace
    {
        constexpr std::size_t k_clip_limit = 64;
        constexpr std::size_t k_target_limit = 8;
        constexpr std::size_t k_text_entries = 1024;
        constexpr std::size_t k_text_chars = 512;

        struct target_state
        {
            ID2D1Image* target{nullptr};
            std::array<dock_rect, k_clip_limit> clips{};
            std::size_t depth{0};
            D2D1_MATRIX_3X2_F transform{};
        };

        struct text_key
        {
            LOGFONTW font{};
            std::int32_t width{0};
            std::int32_t height{0};
            std::int32_t length{0};
            std::uint32_t colour{0};
            UINT format{0};
        };

        struct text_entry
        {
            text_key key{};
            std::uint64_t hash{0};
            wchar_t text[k_text_chars]{};
            ID2D1Bitmap* bitmap{nullptr};
            dock_rect crop{};
            bool valid{false};
        };

        class gpu_device
        {
        public:
            ~gpu_device()
            {
                reset();
                if (m_text_dc != nullptr)
                {
                    if (m_text_old != nullptr)
                        SelectObject(m_text_dc, m_text_old);
                    if (m_text_bitmap != nullptr)
                        DeleteObject(m_text_bitmap);
                    DeleteDC(m_text_dc);
                }
            }

            [[nodiscard]] bool ready() noexcept
            {
                if (m_context != nullptr)
                    return true;
                ID3D11DeviceContext* immediate = nullptr;
                const HRESULT created = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                    D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &m_d3d, nullptr, &immediate);
                release(immediate);
                if (FAILED(created) || FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &m_factory)))
                {
                    reset();
                    return false;
                }
                IDXGIDevice* dxgi = nullptr;
                ID2D1Device* device = nullptr;
                if (FAILED(m_d3d->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi))) ||
                    FAILED(m_factory->CreateDevice(dxgi, &device)) || FAILED(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &m_context)))
                {
                    release(device);
                    release(dxgi);
                    reset();
                    return false;
                }
                release(device);
                release(dxgi);
                const auto properties = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                    D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
                if (FAILED(m_factory->CreateStrokeStyle(properties, nullptr, 0, &m_stroke)) ||
                    FAILED(m_context->CreateSolidColorBrush(D2D1::ColorF(0), &m_brush)))
                {
                    reset();
                    return false;
                }
                m_context->SetDpi(96.0f, 96.0f);
                m_canvas.emplace(*m_context, *m_factory, *m_brush, *m_stroke);
                return true;
            }

            [[nodiscard]] bool begin(HDC dc, std::int32_t width, std::int32_t height, std::uint32_t background) noexcept
            {
                if (m_dc != nullptr || width <= 0 || height <= 0 || !ready() || !output(width, height))
                    return false;
                CHROME_ZONE("direct2d gpu begin");
                m_canvas.emplace(*m_context, *m_factory, *m_brush, *m_stroke);
                m_frame_ok = true;
                m_dc = dc;
                m_width = width;
                m_height = height;
                m_context->SetTarget(m_output);
                m_context->SetTransform(D2D1::Matrix3x2F::Identity());
                m_context->BeginDraw();
                // A shared output can be larger than the current panel. Clear only the part that will be presented.
                if (width == m_output_width && height == m_output_height)
                    m_context->Clear(D2D1::ColorF(background));
                else
                    fill({0, 0, width, height}, background);
                return true;
            }

            [[nodiscard]] bool end() noexcept
            {
                if (m_dc == nullptr)
                    return false;
                CHROME_ZONE("direct2d gpu end");
                while (m_target_depth > 0)
                    pop_target();
                while (m_clip_depth > 0)
                    pop_clip();
                const HRESULT result = m_context->EndDraw();
                m_context->SetTarget(nullptr);
                const HDC destination = m_dc;
                m_dc = nullptr;
                if (FAILED(result))
                {
                    reset();
                    return false;
                }
                if (!m_frame_ok || !m_canvas->ok())
                    return false;
                HDC source = nullptr;
                if (FAILED(m_output_surface->GetDC(FALSE, &source)))
                {
                    reset();
                    return false;
                }
                const bool copied = BitBlt(destination, 0, 0, m_width, m_height, source, 0, 0, SRCCOPY) != FALSE;
                m_output_surface->ReleaseDC(nullptr);
                return copied;
            }

            void fail() noexcept { m_frame_ok = false; }
            [[nodiscard]] bool active(HDC dc) const noexcept { return m_dc != nullptr && m_dc == dc; }
            [[nodiscard]] canvas* painter() noexcept { return m_canvas ? &*m_canvas : nullptr; }
            [[nodiscard]] bool current(const gpu_surface* surface) const noexcept
            {
                return surface != nullptr && surface->bitmap != nullptr && surface->generation == m_generation;
            }

            [[nodiscard]] bool ensure(gpu_surface*& surface, std::int32_t width, std::int32_t height) noexcept
            {
                if (width <= 0 || height <= 0 || !ready())
                    return false;
                if (current(surface) && surface->width == width && surface->height == height)
                    return true;
                if (surface == nullptr)
                    surface = new (std::nothrow) gpu_surface;
                if (surface == nullptr)
                    return false;
                release(surface->bitmap);
                const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
                if (FAILED(m_context->CreateBitmap(D2D1::SizeU(width, height), nullptr, 0, properties, &surface->bitmap)))
                    return false;
                surface->width = width;
                surface->height = height;
                surface->generation = m_generation;
                return true;
            }

            [[nodiscard]] bool push_target(gpu_surface* surface, std::int32_t origin_y = 0) noexcept
            {
                if (!current(surface) || m_target_depth >= k_target_limit)
                    return false;
                auto& state = m_targets[m_target_depth++];
                m_context->GetTarget(&state.target);
                m_context->GetTransform(&state.transform);
                state.depth = m_clip_depth;
                std::copy_n(m_clips.begin(), m_clip_depth, state.clips.begin());
                while (m_clip_depth > 0)
                    pop_clip();
                m_context->SetTarget(surface->bitmap);
                m_context->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, -static_cast<float>(origin_y)));
                return true;
            }

            void pop_target() noexcept
            {
                if (m_target_depth == 0)
                    return;
                while (m_clip_depth > 0)
                    pop_clip();
                auto& state = m_targets[--m_target_depth];
                m_context->SetTarget(state.target);
                m_context->SetTransform(state.transform);
                release(state.target);
                for (std::size_t i = 0; i < state.depth; ++i)
                    push_clip(state.clips[i]);
            }

            void push_clip(const dock_rect& area) noexcept
            {
                if (m_clip_depth >= k_clip_limit)
                {
                    ++m_clip_overflow;
                    fail();
                    return;
                }
                m_clips[m_clip_depth++] = area;
                m_context->PushAxisAlignedClip(rect_of(area), D2D1_ANTIALIAS_MODE_ALIASED);
            }

            void pop_clip() noexcept
            {
                if (m_clip_overflow != 0)
                {
                    --m_clip_overflow;
                    return;
                }
                if (m_clip_depth == 0)
                    return;
                --m_clip_depth;
                m_context->PopAxisAlignedClip();
            }

            void fill(const dock_rect& area, std::uint32_t colour) noexcept
            {
                m_brush->SetColor(D2D1::ColorF(colour));
                m_context->FillRectangle(rect_of(area), m_brush);
            }

            void clear() noexcept { m_context->Clear(D2D1::ColorF(0, 0.0f)); }

            void draw_surface(gpu_surface* surface, const dock_rect& destination, const dock_rect& source, bool smooth = false) noexcept
            {
                if (!current(surface))
                    return;
                const auto dest = rect_of(destination);
                const auto src = rect_of(source);
                // High-quality cubic can lose the first downsampled layer after the scratch bitmap changes size.
                m_context->DrawBitmap(surface->bitmap, &dest, 1.0f,
                    smooth ? D2D1_INTERPOLATION_MODE_MULTI_SAMPLE_LINEAR : D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, &src, nullptr);
            }

            [[nodiscard]] bool image(const dock_rect& area, const std::uint8_t* pixels, std::uint32_t width, std::uint32_t height) noexcept
            {
                ID2D1Bitmap* bitmap = nullptr;
                const auto properties = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
                if (FAILED(m_context->CreateBitmap(D2D1::SizeU(width, height), pixels, width * 4, properties, &bitmap)))
                    return false;
                const auto dest = rect_of(area);
                m_context->DrawBitmap(bitmap, &dest, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, nullptr);
                release(bitmap);
                return true;
            }

            [[nodiscard]] bool text(HDC dc, const dock_rect& area, const wchar_t* text, std::int32_t length, std::uint32_t colour, UINT format) noexcept
            {
                if (length <= 0 || area.width <= 0 || area.height <= 0)
                    return true;
                text_key key{};
                const auto font = GetCurrentObject(dc, OBJ_FONT);
                if (GetObjectW(font, sizeof(key.font), &key.font) == 0)
                    return false;
                key.width = area.width;
                key.height = area.height;
                key.length = length;
                key.colour = colour;
                key.format = format;
                std::uint64_t hash = 14695981039346656037ull;
                const auto hash_bytes = [&](const void* data, std::size_t size) noexcept {
                    const auto* bytes = static_cast<const std::uint8_t*>(data);
                    for (std::size_t i = 0; i < size; ++i)
                        hash = (hash ^ bytes[i]) * 1099511628211ull;
                };
                hash_bytes(&key, sizeof(key));
                hash_bytes(text, static_cast<std::size_t>(length) * sizeof(wchar_t));
                constexpr std::size_t k_ways = 4;
                const std::size_t bucket = (hash % (k_text_entries / k_ways)) * k_ways;
                text_entry* replacement = nullptr;
                if (length <= static_cast<std::int32_t>(k_text_chars))
                {
                    for (std::size_t i = bucket; i < bucket + k_ways; ++i)
                    {
                        auto& entry = m_text[i];
                        if (!entry.valid && replacement == nullptr)
                            replacement = &entry;
                        if (entry.valid && entry.hash == hash && std::memcmp(&entry.key, &key, sizeof(key)) == 0 &&
                            std::memcmp(entry.text, text, static_cast<std::size_t>(length) * sizeof(wchar_t)) == 0)
                        {
                            draw_text_bitmap(entry, area);
                            return true;
                        }
                    }
                }
                text_entry fresh{};
                if (!raster_text(font, key, text, fresh))
                    return false;
                draw_text_bitmap(fresh, area);
                if (length <= static_cast<std::int32_t>(k_text_chars))
                {
                    if (replacement == nullptr)
                        replacement = &m_text[bucket + m_text_next++ % k_ways];
                    auto& slot = *replacement;
                    release(slot.bitmap);
                    fresh.key = key;
                    fresh.hash = hash;
                    fresh.valid = true;
                    std::copy_n(text, length, fresh.text);
                    slot = fresh;
                }
                else
                    release(fresh.bitmap);
                return true;
            }

            [[nodiscard]] canvas* begin_layer(std::int32_t width, std::int32_t height) noexcept
            {
                if (m_layer_open || !ensure(m_layer, width, height) || !push_target(m_layer))
                    return nullptr;
                m_layer_open = true;
                clear();
                return painter();
            }

            void end_layer(const dock_rect& destination) noexcept
            {
                if (!m_layer_open)
                    return;
                pop_target();
                m_layer_open = false;
                draw_surface(m_layer, destination, {0, 0, m_layer->width, m_layer->height}, true);
            }

        private:
            void reset() noexcept
            {
                m_canvas.reset();
                for (auto& entry : m_text)
                {
                    release(entry.bitmap);
                    entry.valid = false;
                }
                delete m_layer;
                m_layer = nullptr;
                m_layer_open = false;
                for (auto& state : m_targets)
                    release(state.target);
                m_target_depth = 0;
                m_clip_depth = 0;
                m_clip_overflow = 0;
                release(m_output);
                release(m_output_surface);
                release(m_stroke);
                release(m_brush);
                release(m_context);
                release(m_factory);
                release(m_d3d);
                m_width = m_height = 0;
                m_output_width = m_output_height = 0;
                ++m_generation;
            }

            [[nodiscard]] bool output(std::int32_t width, std::int32_t height) noexcept
            {
                if (m_output != nullptr && width <= m_output_width && height <= m_output_height)
                    return true;
                // Docked panels have different sizes and repaint in succession. Keep the largest useful surface.
                std::int32_t next_width = std::max(width, m_output_width);
                std::int32_t next_height = std::max(height, m_output_height);
                constexpr std::int64_t k_max_retained_pixels = 16 * 1024 * 1024;
                if (static_cast<std::int64_t>(next_width) * next_height > k_max_retained_pixels)
                {
                    next_width = width;
                    next_height = height;
                }
                D3D11_TEXTURE2D_DESC desc{};
                desc.Width = static_cast<UINT>(next_width);
                desc.Height = static_cast<UINT>(next_height);
                desc.MipLevels = 1;
                desc.ArraySize = 1;
                desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                desc.SampleDesc.Count = 1;
                desc.Usage = D3D11_USAGE_DEFAULT;
                desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
                desc.MiscFlags = D3D11_RESOURCE_MISC_GDI_COMPATIBLE;
                ID3D11Texture2D* texture = nullptr;
                IDXGISurface1* surface = nullptr;
                if (FAILED(m_d3d->CreateTexture2D(&desc, nullptr, &texture)) ||
                    FAILED(texture->QueryInterface(__uuidof(IDXGISurface1), reinterpret_cast<void**>(&surface))))
                {
                    release(texture);
                    release(surface);
                    return false;
                }
                release(texture);
                const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_GDI_COMPATIBLE,
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
                ID2D1Bitmap1* bitmap = nullptr;
                if (FAILED(m_context->CreateBitmapFromDxgiSurface(surface, properties, &bitmap)))
                {
                    release(surface);
                    return false;
                }
                release(m_output);
                release(m_output_surface);
                m_output = bitmap;
                m_output_surface = surface;
                m_output_width = next_width;
                m_output_height = next_height;
                return true;
            }

            [[nodiscard]] bool reserve_text(std::int32_t width, std::int32_t height) noexcept
            {
                if (static_cast<std::int64_t>(width) * height > 4 * 1024 * 1024)
                    return false;
                if (m_text_dc == nullptr)
                    m_text_dc = CreateCompatibleDC(nullptr);
                if (m_text_dc == nullptr)
                    return false;
                if (m_text_bitmap != nullptr && width <= m_text_width && height <= m_text_height)
                    return true;
                BITMAPINFO info{};
                info.bmiHeader.biSize = sizeof(info.bmiHeader);
                info.bmiHeader.biWidth = std::max(width, m_text_width);
                info.bmiHeader.biHeight = -std::max(height, m_text_height);
                info.bmiHeader.biPlanes = 1;
                info.bmiHeader.biBitCount = 32;
                info.bmiHeader.biCompression = BI_RGB;
                void* bits = nullptr;
                HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
                if (bitmap == nullptr || bits == nullptr)
                {
                    if (bitmap != nullptr) DeleteObject(bitmap);
                    return false;
                }
                auto old = SelectObject(m_text_dc, bitmap);
                if (old == nullptr || old == HGDI_ERROR)
                {
                    DeleteObject(bitmap);
                    return false;
                }
                if (m_text_bitmap != nullptr)
                    DeleteObject(m_text_bitmap);
                else
                    m_text_old = old;
                m_text_bitmap = bitmap;
                m_text_bits = static_cast<std::uint8_t*>(bits);
                m_text_width = info.bmiHeader.biWidth;
                m_text_height = -info.bmiHeader.biHeight;
                return true;
            }

            [[nodiscard]] bool raster_text(HGDIOBJ font, const text_key& key, const wchar_t* text, text_entry& result) noexcept
            {
                if (!reserve_text(key.width, key.height))
                    return false;
                const std::uint32_t stride = m_text_width * 4;
                for (std::int32_t y = 0; y < key.height; ++y)
                    std::memset(m_text_bits + y * stride, 0, key.width * 4);
                const auto old = SelectObject(m_text_dc, font);
                SetBkMode(m_text_dc, TRANSPARENT);
                SetTextColor(m_text_dc, RGB(255, 255, 255));
                RECT box{0, 0, key.width, key.height};
                DrawTextW(m_text_dc, text, key.length, &box, key.format);
                GdiFlush();
                SelectObject(m_text_dc, old);
                int left = key.width, top = key.height, right = 0, bottom = 0;
                const std::uint32_t red = (key.colour >> 16) & 255, green = (key.colour >> 8) & 255, blue = key.colour & 255;
                for (int y = 0; y < key.height; ++y)
                {
                    for (int x = 0; x < key.width; ++x)
                    {
                        auto* pixel = m_text_bits + y * stride + x * 4;
                        const std::uint32_t alpha = (static_cast<std::uint32_t>(pixel[0]) + pixel[1] + pixel[2] + 1) / 3;
                        if (alpha != 0)
                        {
                            left = std::min(left, x); top = std::min(top, y);
                            right = std::max(right, x + 1); bottom = std::max(bottom, y + 1);
                        }
                        pixel[0] = static_cast<std::uint8_t>((blue * alpha + 127) / 255);
                        pixel[1] = static_cast<std::uint8_t>((green * alpha + 127) / 255);
                        pixel[2] = static_cast<std::uint8_t>((red * alpha + 127) / 255);
                        pixel[3] = static_cast<std::uint8_t>(alpha);
                    }
                }
                if (right <= left || bottom <= top)
                    return true;
                result.crop = {left, top, right - left, bottom - top};
                const auto properties = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
                return SUCCEEDED(m_context->CreateBitmap(D2D1::SizeU(result.crop.width, result.crop.height),
                    m_text_bits + top * stride + left * 4, stride, properties, &result.bitmap));
            }

            void draw_text_bitmap(const text_entry& entry, const dock_rect& area) noexcept
            {
                if (entry.bitmap == nullptr)
                    return;
                const auto& crop = entry.crop;
                const auto dest = rect_of({area.x + crop.x, area.y + crop.y, crop.width, crop.height});
                m_context->DrawBitmap(entry.bitmap, &dest, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR, nullptr);
            }

            ID3D11Device* m_d3d{nullptr};
            ID2D1Factory1* m_factory{nullptr};
            ID2D1DeviceContext* m_context{nullptr};
            ID2D1SolidColorBrush* m_brush{nullptr};
            ID2D1StrokeStyle* m_stroke{nullptr};
            IDXGISurface1* m_output_surface{nullptr};
            ID2D1Bitmap1* m_output{nullptr};
            std::optional<canvas> m_canvas;
            HDC m_dc{nullptr};
            bool m_frame_ok{true};
            std::int32_t m_width{0}, m_height{0};
            std::int32_t m_output_width{0}, m_output_height{0};
            std::uint64_t m_generation{1};
            std::array<dock_rect, k_clip_limit> m_clips{};
            std::size_t m_clip_depth{0};
            std::size_t m_clip_overflow{0};
            std::array<target_state, k_target_limit> m_targets{};
            std::size_t m_target_depth{0};
            gpu_surface* m_layer{nullptr};
            bool m_layer_open{false};
            HDC m_text_dc{nullptr};
            HBITMAP m_text_bitmap{nullptr};
            HGDIOBJ m_text_old{nullptr};
            std::uint8_t* m_text_bits{nullptr};
            std::int32_t m_text_width{0}, m_text_height{0};
            std::array<text_entry, k_text_entries> m_text{};
            std::size_t m_text_next{0};
        };

        thread_local gpu_device g_gpu;
    }

    bool gpu_available() noexcept { return g_gpu.ready(); }
    bool gpu_begin_frame(HDC dc, std::int32_t width, std::int32_t height, std::uint32_t background) noexcept { return g_gpu.begin(dc, width, height, background); }
    bool gpu_end_frame() noexcept { return g_gpu.end(); }
    void gpu_fail_frame() noexcept { g_gpu.fail(); }
    bool gpu_active(HDC dc) noexcept { return g_gpu.active(dc); }
    canvas* gpu_canvas(HDC dc) noexcept { return g_gpu.active(dc) ? g_gpu.painter() : nullptr; }
    void gpu_clip(HDC dc, const dock_rect& area) noexcept { if (g_gpu.active(dc)) g_gpu.push_clip(area); }
    void gpu_unclip(HDC dc) noexcept { if (g_gpu.active(dc)) g_gpu.pop_clip(); }
    void gpu_fill(HDC dc, const dock_rect& area, std::uint32_t colour) noexcept { if (g_gpu.active(dc)) g_gpu.fill(area, colour); }
    bool gpu_image(HDC dc, const dock_rect& area, const std::uint8_t* pixels, std::uint32_t width, std::uint32_t height) noexcept
    { return g_gpu.active(dc) && g_gpu.image(area, pixels, width, height); }
    bool gpu_text(HDC dc, const dock_rect& area, const wchar_t* text, std::int32_t length, std::uint32_t colour, UINT format) noexcept
    { return g_gpu.active(dc) && g_gpu.text(dc, area, text, length, colour, format); }
    bool gpu_surface_ready(gpu_surface* surface) noexcept { return g_gpu.current(surface); }
    void gpu_release_surface(gpu_surface*& surface) noexcept { delete surface; surface = nullptr; }
    bool gpu_begin_surface(HDC dc, gpu_surface*& surface, std::int32_t width, std::int32_t height, std::int32_t origin_y) noexcept
    { return g_gpu.active(dc) && g_gpu.ensure(surface, width, height) && g_gpu.push_target(surface, origin_y); }
    void gpu_end_surface() noexcept { g_gpu.pop_target(); }
    void gpu_clear_surface(HDC dc) noexcept { if (g_gpu.active(dc)) g_gpu.clear(); }
    void gpu_draw_surface(HDC dc, gpu_surface* surface, const dock_rect& destination, const dock_rect& source) noexcept
    { if (g_gpu.active(dc)) g_gpu.draw_surface(surface, destination, source); }
    canvas* gpu_begin_layer(HDC dc, std::int32_t width, std::int32_t height) noexcept
    { return g_gpu.active(dc) ? g_gpu.begin_layer(width, height) : nullptr; }
    void gpu_end_layer(HDC dc, const dock_rect& destination) noexcept { if (g_gpu.active(dc)) g_gpu.end_layer(destination); }
}
