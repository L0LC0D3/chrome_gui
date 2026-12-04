#pragma once

#include <cstddef>
#include <cstdint>

namespace chrome
{
    // The kinds of value a property grid row can show. A quat is four floats and is edited as euler angles in degrees. A
    // choice is one byte, the place of the value in a list of names, such as an enum of one byte. A text is a string of the
    // owner's own type, read and written through a text_access.
    enum class field_type : std::uint8_t
    {
        f32,
        u32,
        boolean,
        vec3,
        quat,
        color3,
        choice,
        text
    };

    // Largest value a field holds. A grid keeps the before and after bytes of an edit inline.
    inline constexpr std::uint32_t k_max_field_bytes = 16;

    // The longest text a grid edits, in bytes with the terminator. A longer one is shown, cut, and cannot be changed.
    inline constexpr std::uint32_t k_max_field_text = 1024;

    // How a text field is read and written: the grid knows nothing of the type that holds the string.
    struct text_access
    {
        // Copies the string at field into out as UTF-8 with a terminator, cut to capacity bytes, which is at least 1.
        // Returns the length of the whole string in bytes, so a result of capacity or more says that it was cut.
        std::size_t (*read)(const void* field, char* out, std::size_t capacity) noexcept {nullptr};
        // Stores a UTF-8 string at field. false when it cannot.
        bool (*write)(void* field, const char* text) noexcept {nullptr};
    };

    // The bytes of a value in the struct, which a grid copies. 0 for a text, which it never copies.
    [[nodiscard]] constexpr std::uint32_t field_size(field_type type) noexcept
    {
        switch (type)
        {
        case field_type::f32:
        case field_type::u32:
            return 4;
        case field_type::boolean:
        case field_type::choice:
            return 1;
        case field_type::vec3:
        case field_type::color3:
            return 12;
        case field_type::quat:
            return 16;
        case field_type::text:
            return 0;
        }

        return 0;
    }

    // One field of a struct in memory: where it is and how to show it.
    struct field_desc
    {
        const char* name{nullptr};
        field_type type{field_type::f32};
        // Byte offset inside the struct.
        std::uint32_t offset{0};
        // A choice: the names of its values from 0 on, which have to stay. At most 32 are shown.
        const char* const* choices{nullptr};
        std::uint32_t choice_count{0};
        // A text: how to get at it, which has to stay.
        const text_access* access{nullptr};
        // A colour: stored as linear light, and shown and picked as a display shows it. Otherwise it is stored as shown.
        bool linear{false};
        // A float: an angle stored in radians, and shown, typed and dragged in degrees.
        bool degrees{false};
    };

    [[nodiscard]] constexpr field_desc make_field(const char* name, field_type type, std::size_t offset) noexcept
    {
        return {name, type, static_cast<std::uint32_t>(offset)};
    }

    template <std::size_t N>
    [[nodiscard]] constexpr field_desc make_choice_field(const char* name, std::size_t offset, const char* const (&names)[N]) noexcept
    {
        static_assert(N <= 32);
        return {name, field_type::choice, static_cast<std::uint32_t>(offset), names, static_cast<std::uint32_t>(N)};
    }

    // A colour of three floats. linear says it is stored as linear light, such as the colour of a light.
    [[nodiscard]] constexpr field_desc make_color_field(const char* name, std::size_t offset, bool linear) noexcept
    {
        return {name, field_type::color3, static_cast<std::uint32_t>(offset), nullptr, 0, nullptr, linear};
    }

    // A float that is an angle in radians, which a grid shows in degrees.
    [[nodiscard]] constexpr field_desc make_angle_field(const char* name, std::size_t offset) noexcept
    {
        return {name, field_type::f32, static_cast<std::uint32_t>(offset), nullptr, 0, nullptr, false, true};
    }

    [[nodiscard]] constexpr field_desc make_text_field(const char* name, std::size_t offset, const text_access& access) noexcept
    {
        return {name, field_type::text, static_cast<std::uint32_t>(offset), nullptr, 0, &access};
    }
}
