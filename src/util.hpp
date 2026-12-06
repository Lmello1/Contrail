#pragma once
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>

using Clock = std::chrono::steady_clock;
using TimePoint = Clock::time_point;

// True when the terminal can show UTF-8 (braille, box drawing, arrows).
extern bool g_unicode;

inline double secondsSince(TimePoint t, TimePoint now) {
    return std::chrono::duration<double>(now - t).count();
}

// Number of code points in a UTF-8 string (good enough for display width
// of the Latin/Cyrillic/etc. place names we get back from geolocation).
inline int u8len(const std::string& s) {
    int n = 0;
    for (unsigned char c : s) if ((c & 0xC0) != 0x80) n++;
    return n;
}

// Fit a UTF-8 string into exactly `n` columns: truncate with an ellipsis,
// or pad with spaces when `pad` is set.
inline std::string u8fit(const std::string& s, int n, bool pad = true) {
    if (n <= 0) return "";
    int len = u8len(s);
    if (len <= n) return pad ? s + std::string(n - len, ' ') : s;
    std::string out;
    int cps = 0;
    for (size_t i = 0; i < s.size(); i++) {
        unsigned char c = (unsigned char)s[i];
        if ((c & 0xC0) != 0x80) {
            if (cps == n - 1) break;
            cps++;
        }
        out.push_back((char)c);
    }
    out += g_unicode ? "…" : "~";
    return out;
}

inline std::string humanBytes(double b) {
    const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    int u = 0;
    while (b >= 1000.0 && u < 4) { b /= 1000.0; u++; }
    char buf[32];
    if (u == 0) snprintf(buf, sizeof buf, "%.0f %s", b, units[u]);
    else snprintf(buf, sizeof buf, "%.1f %s", b, units[u]);
    return buf;
}

inline std::string humanAge(double secs) {
    char buf[32];
    long s = (long)secs;
    if (s < 60) snprintf(buf, sizeof buf, "%lds", s);
    else if (s < 3600) snprintf(buf, sizeof buf, "%ldm%02ld", s / 60, s % 60);
    else snprintf(buf, sizeof buf, "%ldh%02ld", s / 3600, (s % 3600) / 60);
    return buf;
}
