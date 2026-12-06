#include "geo.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#include "json.hpp"

namespace {
const char* kFields = "status,message,country,countryCode,city,lat,lon,isp,org,as,query";
const char* kSelfKey = "@self";
constexpr time_t kTtlOk = 30L * 24 * 3600;  // IP locations rarely move
constexpr time_t kTtlSelf = 6L * 3600;      // but laptops do
constexpr time_t kRetryFailed = 30L * 60;

std::string clean(std::string s) {
    for (char& c : s) if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return s;
}

GeoInfo fromJson(const JVal& o) {
    GeoInfo g;
    g.ip = o.str("query");
    if (o.str("status") != "success") return g;
    g.lat = o.num("lat");
    g.lon = o.num("lon");
    g.cc = o.str("countryCode");
    g.country = o.str("country");
    g.city = o.str("city");
    g.org = o.str("org");
    if (g.org.empty()) g.org = o.str("isp");
    g.as = o.str("as");
    auto sp = g.as.find(' ');
    if (sp != std::string::npos) g.as = g.as.substr(0, sp);  // "AS15169 Google LLC" -> "AS15169"
    g.ok = g.lat >= -90 && g.lat <= 90 && g.lon >= -180 && g.lon <= 180;
    return g;
}

size_t onBody(char* p, size_t s, size_t n, void* u) {
    static_cast<std::string*>(u)->append(p, s * n);
    return s * n;
}
}  // namespace

GeoService::GeoService(bool enabled, std::string cache_path) : enabled_(enabled), path_(std::move(cache_path)) {
    load();
    need_self_ = enabled_ && !have_home_;
}

GeoService::~GeoService() { stop(); }

void GeoService::start() {
    if (!enabled_) { state_ = "off"; return; }
    stop_ = false;
    thread_ = std::thread([this] { run(); });
}

void GeoService::stop() {
    {
        std::lock_guard<std::mutex> lk(m_);
        if (stop_ && !thread_.joinable()) return;
        stop_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
    if (enabled_) save();
}

bool GeoService::lookup(const std::string& ip, GeoInfo& out) {
    std::lock_guard<std::mutex> lk(m_);
    auto it = cache_.find(ip);
    if (it != cache_.end()) {
        if (it->second.info.ok) { out = it->second.info; return true; }
        if (time(nullptr) - it->second.fetched < kRetryFailed) return false;
    }
    if (!enabled_) return false;
    if (pending_.insert(ip).second) {
        queue_.push_back(ip);
        cv_.notify_one();
    }
    return false;
}

bool GeoService::peek(const std::string& ip, GeoInfo& out) {
    std::lock_guard<std::mutex> lk(m_);
    auto it = cache_.find(ip);
    if (it == cache_.end() || !it->second.info.ok) return false;
    out = it->second.info;
    return true;
}

bool GeoService::home(GeoInfo& out) {
    std::lock_guard<std::mutex> lk(m_);
    if (!have_home_) return false;
    out = home_;
    return true;
}

void GeoService::setHome(const GeoInfo& g) {
    std::lock_guard<std::mutex> lk(m_);
    home_ = g;
    home_.ok = true;
    have_home_ = true;
    need_self_ = false;
}

void GeoService::inject(const std::string& ip, const GeoInfo& g) {
    std::lock_guard<std::mutex> lk(m_);
    cache_[ip] = {g, time(nullptr)};
}

GeoStats GeoService::stats() {
    std::lock_guard<std::mutex> lk(m_);
    GeoStats s;
    for (auto& kv : cache_) if (kv.second.info.ok) s.cached++;
    s.pending = pending_.size();
    s.requests = requests_;
    s.state = state_;
    if (enabled_ && Clock::now() < next_allowed_ && !queue_.empty()) {
        int secs = (int)std::chrono::duration_cast<std::chrono::seconds>(next_allowed_ - Clock::now()).count();
        if (secs >= 5) s.state = "waiting " + std::to_string(secs) + "s";
    }
    return s;
}

void GeoService::run() {
    curl_ = curl_easy_init();
    if (!curl_) { std::lock_guard<std::mutex> lk(m_); state_ = "no curl"; return; }
    while (true) {
        std::unique_lock<std::mutex> lk(m_);
        if (stop_) break;
        bool work = need_self_ || !queue_.empty();
        if (!work) { cv_.wait_for(lk, std::chrono::seconds(1)); continue; }
        if (Clock::now() < next_allowed_) { cv_.wait_until(lk, next_allowed_); continue; }
        if (need_self_) {
            lk.unlock();
            fetchSelf();
            continue;
        }
        // Give a burst of new connections a moment to arrive so they share one request.
        cv_.wait_for(lk, std::chrono::milliseconds(300), [this] { return stop_; });
        if (stop_) break;
        std::vector<std::string> batch;
        while (!queue_.empty() && batch.size() < 100) { batch.push_back(queue_.front()); queue_.pop_front(); }
        lk.unlock();
        fetchBatch(std::move(batch));
    }
    curl_easy_cleanup((CURL*)curl_);
    curl_ = nullptr;
}

GeoService::Http GeoService::request(const std::string& url, const std::string* post) {
    Http r;
    CURL* c = (CURL*)curl_;
    curl_easy_reset(c);
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, onBody);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &r.body);
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, +[](char* p, size_t s, size_t n, void* u) -> size_t {
        auto* h = static_cast<Http*>(u);
        std::string line(p, s * n);
        std::string lower = line;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
        if (lower.rfind("x-rl:", 0) == 0) h->rl = atoi(line.c_str() + 5);
        else if (lower.rfind("x-ttl:", 0) == 0) h->ttl = atoi(line.c_str() + 6);
        return s * n;
    });
    curl_easy_setopt(c, CURLOPT_HEADERDATA, &r);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "contrail/1.0");
    curl_slist* headers = nullptr;
    if (post) {
        headers = curl_slist_append(headers, "Content-Type: application/json");
        curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, post->c_str());
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long)post->size());
    }
    CURLcode rc = curl_easy_perform(c);
    if (rc != CURLE_OK) r.err = curl_easy_strerror(rc);
    else curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &r.code);
    if (headers) curl_slist_free_all(headers);
    return r;
}

// Call with m_ held.
void GeoService::applyRate(const Http& r) {
    auto now = Clock::now();
    using std::chrono::milliseconds;
    using std::chrono::seconds;
    if (!r.err.empty()) { next_allowed_ = now + seconds(20); state_ = "offline"; return; }
    if (r.code == 429) { next_allowed_ = now + seconds(r.ttl > 0 ? r.ttl + 1 : 60); state_ = "rate limited"; return; }
    if (r.rl == 0) next_allowed_ = now + seconds((r.ttl > 0 ? r.ttl : 60) + 1);
    else if (r.rl > 0 && r.ttl > 0) next_allowed_ = now + milliseconds(std::max(1000, r.ttl * 1000 / r.rl));
    else next_allowed_ = now + milliseconds(4500);
    state_ = r.code == 200 ? "ok" : "http " + std::to_string(r.code);
}

void GeoService::fetchSelf() {
    { std::lock_guard<std::mutex> lk(m_); state_ = "locating you"; }
    Http r = request(std::string("http://ip-api.com/json/?fields=") + kFields, nullptr);
    JVal v;
    GeoInfo g;
    if (r.err.empty() && r.code == 200 && JParser(r.body).parse(v)) g = fromJson(v);
    std::lock_guard<std::mutex> lk(m_);
    requests_++;
    applyRate(r);
    if (g.ok) {
        home_ = g;
        have_home_ = true;
        need_self_ = false;
        cache_[kSelfKey] = {g, time(nullptr)};
    }
}

void GeoService::fetchBatch(std::vector<std::string> ips) {
    { std::lock_guard<std::mutex> lk(m_); state_ = "querying"; }
    std::string body = "[";
    for (size_t i = 0; i < ips.size(); i++) {
        if (i) body += ',';
        body += '"' + ips[i] + '"';  // addresses come from inet_ntop: no quoting needed
    }
    body += ']';
    Http r = request(std::string("http://ip-api.com/batch?fields=") + kFields, &body);
    JVal v;
    bool parsed = r.err.empty() && r.code == 200 && JParser(r.body).parse(v) && v.type == JVal::Arr;

    std::lock_guard<std::mutex> lk(m_);
    requests_++;
    applyRate(r);
    if (!parsed) {
        // Put them back at the front to retry after the backoff.
        for (auto it = ips.rbegin(); it != ips.rend(); ++it) queue_.push_front(*it);
        if (r.err.empty() && r.code == 200) state_ = "bad reply";
        return;
    }
    time_t now = time(nullptr);
    std::unordered_set<std::string> answered;
    for (auto& o : v.arr) {
        GeoInfo g = fromJson(o);
        if (g.ip.empty()) continue;
        answered.insert(g.ip);
        cache_[g.ip] = {g, now};
        pending_.erase(g.ip);
    }
    for (auto& ip : ips) {
        if (!answered.count(ip)) { cache_[ip] = {GeoInfo{}, now}; pending_.erase(ip); }
    }
}

void GeoService::load() {
    std::ifstream f(path_);
    if (!f) return;
    std::string line;
    time_t now = time(nullptr);
    while (std::getline(f, line)) {
        std::vector<std::string> col;
        std::stringstream ss(line);
        std::string c;
        while (std::getline(ss, c, '\t')) col.push_back(c);
        if (col.size() < 10) continue;
        Entry e;
        e.fetched = (time_t)atoll(col[1].c_str());
        bool self = col[0] == kSelfKey;
        if (now - e.fetched > (self ? kTtlSelf : kTtlOk)) continue;
        e.info.ok = true;
        e.info.ip = col[2];
        e.info.lat = atof(col[3].c_str());
        e.info.lon = atof(col[4].c_str());
        e.info.cc = col[5];
        e.info.country = col[6];
        e.info.city = col[7];
        e.info.org = col[8];
        e.info.as = col[9];
        cache_[col[0]] = e;
        if (self) { home_ = e.info; have_home_ = true; }
    }
}

void GeoService::save() {
    std::lock_guard<std::mutex> lk(m_);
    std::error_code ec;
    std::filesystem::path p(path_);
    std::filesystem::create_directories(p.parent_path(), ec);
    std::string tmp = path_ + ".tmp";
    {
        std::ofstream f(tmp, std::ios::trunc);
        if (!f) return;
        for (auto& [key, e] : cache_) {
            if (!e.info.ok) continue;
            const GeoInfo& g = e.info;
            f << clean(key) << '\t' << (long long)e.fetched << '\t' << clean(g.ip) << '\t' << g.lat << '\t' << g.lon
              << '\t' << clean(g.cc) << '\t' << clean(g.country) << '\t' << clean(g.city) << '\t' << clean(g.org)
              << '\t' << clean(g.as) << '\n';
        }
    }
    std::filesystem::rename(tmp, p, ec);
}
