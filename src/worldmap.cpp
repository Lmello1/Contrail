#include "worldmap.hpp"

#include <cmath>
#include <cstdlib>

#include "worldmap_data.h"

const WorldMask& WorldMask::get() {
    static const WorldMask m;
    return m;
}

WorldMask::WorldMask() : w_(worldmap::W), h_(worldmap::H), px_((size_t)worldmap::W * worldmap::H, 0) {
    for (int y = 0; y < h_; y++) {
        const char* p = worldmap::ROWS[y];
        int x = 0;
        uint8_t v = 0;  // runs start with water
        while (*p && x < w_) {
            char* end;
            long run = strtol(p, &end, 10);
            if (end == p) break;
            for (long i = 0; i < run && x < w_; i++) px_[(size_t)y * w_ + x++] = v;
            v ^= 1;
            p = *end == ',' ? end + 1 : end;
        }
    }
}

bool WorldMask::land(double lat, double lon) const {
    int x = (int)std::floor((lon + 180.0) / 360.0 * w_);
    int y = (int)std::floor((90.0 - lat) / 180.0 * h_);
    x = ((x % w_) + w_) % w_;
    if (y < 0 || y >= h_) return false;
    return px_[(size_t)y * w_ + x] != 0;
}
