#include "demo.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {
struct City { double lat, lon; const char* city; const char* cc; const char* country; int weight; };
const City kCities[] = {
    {39.04, -77.49, "Ashburn", "US", "United States", 14},   {37.39, -122.08, "Mountain View", "US", "United States", 6},
    {47.61, -122.33, "Seattle", "US", "United States", 6},   {40.71, -74.01, "New York", "US", "United States", 5},
    {41.88, -87.63, "Chicago", "US", "United States", 3},     {32.78, -96.80, "Dallas", "US", "United States", 3},
    {33.75, -84.39, "Atlanta", "US", "United States", 2},     {45.50, -73.57, "Montreal", "CA", "Canada", 2},
    {43.65, -79.38, "Toronto", "CA", "Canada", 2},            {19.43, -99.13, "Mexico City", "MX", "Mexico", 1},
    {-23.55, -46.63, "São Paulo", "BR", "Brazil", 2},         {-34.60, -58.38, "Buenos Aires", "AR", "Argentina", 1},
    {-33.45, -70.67, "Santiago", "CL", "Chile", 1},           {51.51, -0.13, "London", "GB", "United Kingdom", 5},
    {50.11, 8.68, "Frankfurt", "DE", "Germany", 7},           {52.37, 4.90, "Amsterdam", "NL", "Netherlands", 6},
    {48.86, 2.35, "Paris", "FR", "France", 3},                {53.35, -6.26, "Dublin", "IE", "Ireland", 4},
    {59.33, 18.07, "Stockholm", "SE", "Sweden", 2},           {60.17, 24.94, "Helsinki", "FI", "Finland", 2},
    {52.23, 21.01, "Warsaw", "PL", "Poland", 1},              {41.90, 12.50, "Rome", "IT", "Italy", 1},
    {40.42, -3.70, "Madrid", "ES", "Spain", 1},               {47.37, 8.54, "Zurich", "CH", "Switzerland", 1},
    {55.76, 37.62, "Moscow", "RU", "Russia", 1},              {41.01, 28.98, "Istanbul", "TR", "Türkiye", 1},
    {25.20, 55.27, "Dubai", "AE", "United Arab Emirates", 1}, {19.08, 72.88, "Mumbai", "IN", "India", 2},
    {12.97, 77.59, "Bengaluru", "IN", "India", 1},            {1.35, 103.82, "Singapore", "SG", "Singapore", 4},
    {22.32, 114.17, "Hong Kong", "HK", "Hong Kong", 2},       {35.68, 139.69, "Tokyo", "JP", "Japan", 4},
    {37.57, 126.98, "Seoul", "KR", "South Korea", 2},         {25.03, 121.57, "Taipei", "TW", "Taiwan", 1},
    {-33.87, 151.21, "Sydney", "AU", "Australia", 2},         {-36.85, 174.76, "Auckland", "NZ", "New Zealand", 1},
    {-26.20, 28.05, "Johannesburg", "ZA", "South Africa", 1}, {6.52, 3.38, "Lagos", "NG", "Nigeria", 1},
    {30.04, 31.24, "Cairo", "EG", "Egypt", 1},                {-1.29, 36.82, "Nairobi", "KE", "Kenya", 1},
    {64.15, -21.94, "Reykjavík", "IS", "Iceland", 1},
};
const char* kOrgs[] = {"Edge CDN Network", "Cloud Compute Inc", "Streaming Media Co", "Object Storage Ltd",
                       "Telecom Backbone",  "Game Network Svc",  "Research & Edu Net", "Hosting Collective",
                       "Chat Platform",     "Mail Relay Service", "Package Mirror",     "Analytics Cloud"};

struct Profile { const char* process; uint16_t port; Proto proto; bool incoming; int weight; };
const Profile kProfiles[] = {
    {"firefox", 443, Proto::TCP, false, 30}, {"firefox", 443, Proto::UDP, false, 8},
    {"chromium", 443, Proto::TCP, false, 12}, {"spotify", 443, Proto::TCP, false, 5},
    {"discord", 443, Proto::TCP, false, 5},  {"discord", 50007, Proto::UDP, false, 2},
    {"steam", 27017, Proto::UDP, false, 2},   {"steam", 443, Proto::TCP, false, 2},
    {"thunderbird", 993, Proto::TCP, false, 2}, {"ssh", 22, Proto::TCP, false, 2},
    {"git", 22, Proto::TCP, false, 1},       {"pacman", 80, Proto::TCP, false, 2},
    {"chronyd", 123, Proto::UDP, false, 1},  {"systemd-resolve", 853, Proto::TCP, false, 1},
    {"sshd", 22, Proto::TCP, true, 1},       {"syncthing", 22000, Proto::TCP, false, 1},
};

template <class T, size_t N, class R>
const T& weighted(const T (&arr)[N], R& rng) {
    int total = 0;
    for (auto& a : arr) total += a.weight;
    int r = std::uniform_int_distribution<int>(0, total - 1)(rng);
    for (auto& a : arr) { if (r < a.weight) return a; r -= a.weight; }
    return arr[0];
}
}  // namespace

Demo::Demo(GeoService& geo, int interval_ms) : geo_(geo), interval_ms_(interval_ms), rng_(std::random_device{}()) {
    for (int i = 0; i < 14; i++) addConnection();
}

std::string Demo::makeHost() {
    int n = next_ip_++;
    char buf[64];
    static const char* nets[] = {"192.0.2.", "198.51.100.", "203.0.113."};
    if (n % 7 == 0) snprintf(buf, sizeof buf, "2001:db8:%x::%x", n % 0xffff, (n * 37) % 0xffff);
    else snprintf(buf, sizeof buf, "%s%d", nets[n % 3], 1 + (n / 3) % 254);
    std::string ip = buf;

    const City& c = weighted(kCities, rng_);
    std::uniform_real_distribution<double> jitter(-0.6, 0.6);
    GeoInfo g;
    g.ok = true;
    g.ip = ip;
    g.lat = c.lat + jitter(rng_);
    g.lon = c.lon + jitter(rng_);
    g.city = c.city;
    g.cc = c.cc;
    g.country = c.country;
    int o = std::uniform_int_distribution<int>(0, (int)(sizeof kOrgs / sizeof *kOrgs) - 1)(rng_);
    g.org = kOrgs[o];
    g.as = "AS" + std::to_string(64496 + o);  // documentation ASNs
    geo_.inject(ip, g);
    hosts_.push_back(ip);
    return ip;
}

void Demo::addConnection() {
    const Profile& p = weighted(kProfiles, rng_);
    RawConn c;
    c.proto = p.proto;
    // Reuse a known host now and then, like real browsing does.
    bool reuse = !hosts_.empty() && std::uniform_int_distribution<int>(0, 99)(rng_) < 35;
    c.remote_ip = reuse ? hosts_[std::uniform_int_distribution<size_t>(0, hosts_.size() - 1)(rng_)] : makeHost();
    c.v6 = c.remote_ip.find(':') != std::string::npos;
    c.local_ip = c.v6 ? "2001:db8:1::23" : "192.168.1.23";
    c.outgoing = !p.incoming;
    uint16_t ephemeral = (uint16_t)std::uniform_int_distribution<int>(32768, 60999)(rng_);
    if (c.outgoing) { c.local_port = ephemeral; c.remote_port = p.port; }
    else { c.local_port = p.port; c.remote_port = ephemeral; }
    c.process = p.process;
    c.pid = 1000 + (int)(std::hash<std::string>{}(p.process) % 30000);
    c.inode = next_inode_++;
    conns_.push_back(c);
    if (hosts_.size() > 400) hosts_.erase(hosts_.begin());
}

bool Demo::tick(Snapshot& out) {
    auto now = Clock::now();
    if (secondsSince(last_, now) * 1000 < interval_ms_) return false;
    last_ = now;

    std::uniform_int_distribution<int> pct(0, 99);
    // Long-lived sessions (ssh, sshd) stick around; the rest churn.
    conns_.erase(std::remove_if(conns_.begin(), conns_.end(),
                                [&](const RawConn& c) {
                                    int keep = (c.remote_port == 22 || c.local_port == 22) ? 99 : 90;
                                    return pct(rng_) >= keep;
                                }),
                 conns_.end());
    int target = 22 + (int)(10 * std::sin(secondsSince(TimePoint{}, now) / 20.0));
    int adds = std::poisson_distribution<int>(conns_.size() < (size_t)target ? 3.0 : 1.0)(rng_);
    if (pct(rng_) < 4) adds += 6;  // occasional burst, e.g. opening a heavy web page
    for (int i = 0; i < adds; i++) addConnection();

    rx_ += (uint64_t)std::uniform_int_distribution<int>(20000, 900000)(rng_) * (adds + 1);
    tx_ += (uint64_t)std::uniform_int_distribution<int>(5000, 120000)(rng_) * (adds + 1);
    out.conns = conns_;
    out.rx_bytes = rx_;
    out.tx_bytes = tx_;
    out.when = now;
    return true;
}
