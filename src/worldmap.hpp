#pragma once
#include <cstdint>
#include <vector>

// 0.5-degree land/water mask decoded from the embedded Natural Earth raster.
class WorldMask {
public:
    static const WorldMask& get();
    bool land(double lat, double lon) const;

private:
    WorldMask();
    int w_ = 0, h_ = 0;
    std::vector<uint8_t> px_;
};
