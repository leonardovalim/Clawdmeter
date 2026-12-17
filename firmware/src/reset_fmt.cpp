#include "reset_fmt.h"
#include <stdio.h>
#include <time.h>

static bool format_at(const char* prefix, int mins, long local_epoch, int clock_fmt, char* buf, size_t len) {
    if (mins < 0 || local_epoch <= 0) return false;
    time_t now_t = (time_t)local_epoch;
    time_t tgt_t = now_t + (time_t)mins * 60;
    struct tm now, tgt;
    gmtime_r(&now_t, &now);   // epoch já é hora local → gmtime mantém
    gmtime_r(&tgt_t, &tgt);

    char hm[12];
    if (clock_fmt == 12) {
        int h12 = tgt.tm_hour % 12;
        if (h12 == 0) h12 = 12;
        snprintf(hm, sizeof hm, "%d:%02d %s", h12, tgt.tm_min, tgt.tm_hour < 12 ? "AM" : "PM");
    } else {
        snprintf(hm, sizeof hm, "%02d:%02d", tgt.tm_hour, tgt.tm_min);
    }

    static const char* const DOW[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    const bool same_day = now.tm_year == tgt.tm_year && now.tm_yday == tgt.tm_yday;
    if (same_day) snprintf(buf, len, "%s%s", prefix, hm);
    else          snprintf(buf, len, "%s%s %s", prefix, DOW[tgt.tm_wday], hm);
    return true;
}

bool format_reset_at(int mins, long local_epoch, int clock_fmt, char* buf, size_t len) {
    return format_at("Resets ", mins, local_epoch, clock_fmt, buf, len);
}

bool format_limit_at(int mins, long local_epoch, int clock_fmt, char* buf, size_t len) {
    return format_at("Limit ~", mins, local_epoch, clock_fmt, buf, len);
}
