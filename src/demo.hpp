#pragma once
#include <random>
#include <string>
#include <vector>

#include "geo.hpp"
#include "net.hpp"

// Generates believable fake traffic so the map can be shown off without
// touching the network. Addresses come from the documentation ranges
// (192.0.2.0/24, 198.51.100.0/24, 203.0.113.0/24, 2001:db8::/32).
class Demo {
public:
    Demo(GeoService& geo, int interval_ms);
    bool tick(Snapshot& out);  // true when a new snapshot is ready

private:
    void addConnection();
    std::string makeHost();

    GeoService& geo_;
    int interval_ms_;
    std::mt19937 rng_;
    TimePoint last_{};
    std::vector<RawConn> conns_;
    std::vector<std::string> hosts_;
    int next_ip_ = 1;
    uint64_t rx_ = 0, tx_ = 0;
    uint64_t next_inode_ = 100000;
};
