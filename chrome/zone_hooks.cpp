#include <chrome/zone_hooks.hpp>

namespace chrome
{
    namespace
    {
        zone_hooks g_zone_hooks{};
    }

    void set_zone_hooks(const zone_hooks& hooks) noexcept
    {
        g_zone_hooks = hooks;
    }

    const zone_hooks& get_zone_hooks() noexcept
    {
        return g_zone_hooks;
    }
}
