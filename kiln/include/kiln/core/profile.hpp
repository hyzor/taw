#pragma once

// Profiling hooks. Compiled to nothing unless the build enables Tracy (profile preset).

#if defined(TRACY_ENABLE)
#include <tracy/Tracy.hpp>

#define KILN_PROFILE_ZONE()          ZoneScoped
#define KILN_PROFILE_ZONE_N(name)    ZoneScopedN(name)
#define KILN_PROFILE_FRAME()         FrameMark
#else
#define KILN_PROFILE_ZONE()          static_cast<void>(0)
#define KILN_PROFILE_ZONE_N(name)    static_cast<void>(0)
#define KILN_PROFILE_FRAME()         static_cast<void>(0)
#endif
