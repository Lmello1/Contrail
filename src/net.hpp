#pragma once
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "util.hpp"

enum class Proto : uint8_t { TCP, UDP };

// Rough service families, used for colour-coding arcs on the map.
enum class Category : uint8_t { Web, Remote, Infra, Mail, Realtime, Data, Other, COUNT };

struct RawConn {
    Proto proto = Proto::TCP;
    bool v6 = false;
    bool connecting = false;      // TCP SYN_SENT
    bool closing = false;         // TCP half-open or shutting down (SYN_RECV, FIN_WAIT, TIME_WAIT, ...)
    bool outgoing = true;         // we initiated it (local port is not a listener)
    bool remote_private = false;  // LAN / loopback / link-local peer
    std::string local_ip, remote_ip;
    uint16_t local_port = 0, remote_port = 0;
    uint64_t inode = 0;
    int pid = 0;
    std::string process;

    std::string key() const;
    // The port that identifies the service: theirs if we dialed out, ours if they dialed in.
    uint16_t servicePort() const { return outgoing ? remote_port : local_port; }
};

struct Snapshot {
    std::vector<RawConn> conns;
    uint64_t rx_bytes = 0, tx_bytes = 0;  // all non-loopback interfaces
    TimePoint when;
};

bool isPrivateIP(const std::string& ip);
std::string serviceName(uint16_t port, Proto p);
Category categorize(uint16_t port, Proto p);
const char* categoryName(Category c);

// Polls /proc on a background thread and publishes snapshots.
class Scanner {
public:
    explicit Scanner(int interval_ms) : interval_ms_(interval_ms) {}
    ~Scanner() { stop(); }
    void start();
    void stop();
    // Copies the newest snapshot into `out` if it is newer than `seq`.
    bool latest(Snapshot& out, uint64_t& seq);

private:
    struct ProcInfo { int pid; std::string name; };

    void run();
    Snapshot scanOnce();
    void scanTable(const char* path, Proto proto, bool v6, std::vector<RawConn>& out,
                   std::unordered_set<uint16_t>& listen_tcp, std::unordered_set<uint16_t>& listen_udp);
    void refreshProcesses();
    static void readNetDev(uint64_t& rx, uint64_t& tx);

    int interval_ms_;
    std::thread thread_;
    std::mutex m_;
    std::condition_variable cv_;
    bool stop_ = false;
    Snapshot latest_;
    uint64_t seq_ = 0;

    std::unordered_map<uint64_t, ProcInfo> inode_proc_;
    TimePoint last_proc_refresh_{};
};
