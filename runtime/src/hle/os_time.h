#pragma once
#include <cstdint>
#include <ctime>

namespace os_time {

constexpr int64_t kTicksPerSec = 62156250;  // = timebase::kTicksPerSec (Espresso bus clock / 4)
constexpr int64_t kSecondsPerDay = 86400;

// OSCalendarTime (coreinit): ten big-endian int32 in this order
struct Calendar {
    int32_t sec, min, hour, mday, mon /* 0-11 */, year, wday /* 0 = Sunday */, yday /* 0-365 */, msec, usec;
};

// days from 2000-01-01 to y-m-d (proleptic Gregorian, m 1-12; negative before 2000)
int64_t days_from_2000(int64_t y, int m, int d);
// OSTicksToCalendarTime: OSTime -> calendar fields (no time zone: OSTime is already local time)
Calendar to_calendar(int64_t ticks);
// OSTime of a broken-down local time (tm_year since 1900, tm_mon 0-11) plus nanoseconds
int64_t from_local_tm(const std::tm& t, int64_t nanoseconds = 0);
// OSTime of a host time stamp (seconds since 1970 UTC + nanoseconds), in the host's time zone
int64_t from_unix(int64_t unix_seconds, int64_t nanoseconds = 0);
// OSTime of the host's wall clock now
int64_t host_now();

constexpr int64_t kUnixTo2000 = 946684800;  // 2000-01-01 00:00:00 UTC in seconds since 1970
constexpr int64_t kFixedOSTime = (9497 * kSecondsPerDay + 12 * 3600) * kTicksPerSec;  // 2026-01-01 12:00
int64_t start_bias(const char* env, bool fixed_seed, int64_t host_ostime, uint64_t guest, const char** why = nullptr);
inline int64_t restored_bias(int64_t current, bool state_has_bias, int64_t state_bias) {
    return state_has_bias && state_bias > current ? state_bias : current;
}

// the guest clock (threads.cpp): the bias, OSGetTime, and an OSTime back on the guest timebase
// (alarm starts)
int64_t bias();
void set_bias(int64_t bias);  // a full save state's (restored_bias)
uint64_t now();
uint64_t to_guest(uint64_t os_ticks);

}  // namespace os_time
