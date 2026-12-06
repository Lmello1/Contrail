#pragma once
#include <condition_variable>
#include <ctime>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "util.hpp"

struct GeoInfo {
    bool ok = false;
    double lat = 0, lon = 0;
    std::string ip, cc, country, city, org, as;

    std::string place() const {
        if (!city.empty() && !cc.empty()) return city + ", " + cc;
        if (!country.empty()) return country;
        return cc;
    }
};

struct GeoStats {
    size_t cached = 0, pending = 0, requests = 0;
    std::string state;
};

// Resolves IPs to locations through ip-api.com on a background thread.
// Lookups never block: unknown IPs are queued and show up on a later frame.
// Results are cached on disk so restarts don't re-query.
class GeoService {
public:
    GeoService(bool enabled, std::string cache_path);
    ~GeoService();
    void start();
    void stop();

    bool lookup(const std::string& ip, GeoInfo& out);  // queues the IP if unknown
    bool peek(const std::string& ip, GeoInfo& out);    // cache only
    bool home(GeoInfo& out);
    void setHome(const GeoInfo& g);                    // manual override, skips self-lookup
    void inject(const std::string& ip, const GeoInfo& g);  // demo mode
    GeoStats stats();
    bool enabled() const { return enabled_; }

private:
    struct Entry { GeoInfo info; time_t fetched = 0; };
    struct Http { long code = 0; std::string body, err; int rl = -1, ttl = -1; };

    void run();
    Http request(const std::string& url, const std::string* post);
    void applyRate(const Http& r);
    void fetchSelf();
    void fetchBatch(std::vector<std::string> ips);
    void load();
    void save();

    bool enabled_;
    std::string path_;
    std::thread thread_;
    std::mutex m_;
    std::condition_variable cv_;
    bool stop_ = false;

    std::unordered_map<std::string, Entry> cache_;
    std::deque<std::string> queue_;
    std::unordered_set<std::string> pending_;
    GeoInfo home_;
    bool have_home_ = false;
    bool need_self_ = false;
    TimePoint next_allowed_{};
    size_t requests_ = 0;
    std::string state_ = "idle";
    void* curl_ = nullptr;
};
