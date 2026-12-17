#pragma once

#include <cstddef>
#include <cstdint>

namespace chrome
{
    struct zone_hooks
    {
        static constexpr std::size_t k_storage_bytes = 64;

        void (*begin)(void* storage, const char* name, std::uint32_t hash, bool idle) noexcept {nullptr};
        void (*end)(void* storage) noexcept {nullptr};
    };

    void set_zone_hooks(const zone_hooks& hooks) noexcept;
    [[nodiscard]] const zone_hooks& get_zone_hooks() noexcept;

    [[nodiscard]] constexpr std::uint32_t zone_name_hash(const char* name) noexcept
    {
        std::uint32_t h = 2166136261u;

        for (; *name != '\0'; ++name)
            h = (h ^ static_cast<std::uint8_t>(*name)) * 16777619u;

        return h;
    }

    class zone_scope final
    {
    public:
        zone_scope(const char* name, std::uint32_t hash, bool idle = false) noexcept
        {
            const zone_hooks& hooks = get_zone_hooks();

            if (hooks.begin == nullptr || hooks.end == nullptr)
                return;

            m_end = hooks.end;
            hooks.begin(m_storage, name, hash, idle);
        }

        ~zone_scope()
        {
            if (m_end != nullptr)
                m_end(m_storage);
        }

        zone_scope(const zone_scope&) = delete;
        zone_scope& operator=(const zone_scope&) = delete;

    private:
        alignas(16) std::byte m_storage[zone_hooks::k_storage_bytes]{};
        void (*m_end)(void* storage) noexcept {nullptr};
    };
}

#define CHROME_ZONE_JOIN_INNER(a, b) a##b
#define CHROME_ZONE_JOIN(a, b) CHROME_ZONE_JOIN_INNER(a, b)
#define CHROME_ZONE_WITH(name, idle) \
    static constexpr std::uint32_t CHROME_ZONE_JOIN(chrome_zone_hash_, __LINE__) = ::chrome::zone_name_hash(name); \
    ::chrome::zone_scope CHROME_ZONE_JOIN(chrome_zone_, __LINE__)(name, CHROME_ZONE_JOIN(chrome_zone_hash_, __LINE__), idle)
#define CHROME_ZONE(name) CHROME_ZONE_WITH(name, false)
#define CHROME_ZONE_IDLE(name) CHROME_ZONE_WITH(name, true)
