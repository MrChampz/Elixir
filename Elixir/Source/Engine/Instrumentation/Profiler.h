#pragma once

#ifdef EE_PROFILE
#include <tracy/Tracy.hpp>

#define EE_PROFILE_FRAME_MARK()                     FrameMark;
#define EE_PROFILE_FRAME_MARK_NAMED(name)           FrameMarkNamed(name);
#define EE_PROFILE_FRAME_MARK_START(name)           FrameMarkStart(name);
#define EE_PROFILE_FRAME_MARK_END(name)             FrameMarkEnd(name);
#define EE_PROFILE_ZONE_SCOPED()                    ZoneScoped;
#define EE_PROFILE_ZONE_SCOPED_NAMED(name)          ZoneScopedN(name);
#define EE_PROFILE_ZONE_SCOPED_COLOR(name, color)   ZoneScopedNC(name, color);
#define EE_PROFILE_ZONE_SCOPED_TRANSIENT(name) \
    ZoneTransientN(___tracy_scoped_zone, name, true);
#define EE_PROFILE_ZONE_VALUE(value)                ZoneValue(value);
#define EE_PROFILE_SET_THREAD_NAME(name)            tracy::SetThreadName(name);
#define EE_PROFILE_LOG(text, size)                  TracyMessage(text, size);
#define EE_PROFILE_MEMORY_ALLOC(ptr, size)          TracyAlloc(ptr, size);
#define EE_PROFILE_MEMORY_FREE(ptr)                 TracyFree(ptr);
#define EE_PROFILE_PLOT(name, value)                TracyPlot(name, value);
#define EE_PROFILE_PLOT_MEMORY(name) \
    TracyPlotConfig(name, tracy::PlotFormatType::Memory, false, true, 0);
#define EE_PROFILE_PLOT_NUMBER(name) \
    TracyPlotConfig(name, tracy::PlotFormatType::Number, false, true, 0);

#else

#define EE_PROFILE_FRAME_MARK()
#define EE_PROFILE_FRAME_MARK_NAMED(name)
#define EE_PROFILE_FRAME_MARK_START(name)
#define EE_PROFILE_FRAME_MARK_END(name)
#define EE_PROFILE_ZONE_SCOPED()
#define EE_PROFILE_ZONE_SCOPED_NAMED(name)
#define EE_PROFILE_ZONE_SCOPED_COLOR(name, color)
#define EE_PROFILE_ZONE_SCOPED_TRANSIENT(name)
#define EE_PROFILE_ZONE_VALUE(value)
#define EE_PROFILE_SET_THREAD_NAME(name)
#define EE_PROFILE_LOG(text, size)
#define EE_PROFILE_MEMORY_ALLOC(ptr, size)
#define EE_PROFILE_MEMORY_FREE(ptr)
#define EE_PROFILE_PLOT(name, value)
#define EE_PROFILE_PLOT_MEMORY(name)
#define EE_PROFILE_PLOT_NUMBER(name)

#endif