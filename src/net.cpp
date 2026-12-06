#include "net.hpp"

#include <arpa/inet.h>
#include <dirent.h>
#include <netdb.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>

std::string RawConn::key() const {
    std::string k = proto == Proto::TCP ? "t|" : "u|";
    k += local_ip; k += '|'; k += std::to_string(local_port); k += '|';
    k += remote_ip; k += '|'; k += std::to_string(remote_port);
    return k;
}

bool isPrivateIP(const std::string& ip) {
    in_addr a4;
    if (inet_pton(AF_INET, ip.c_str(), &a4) == 1) {
        uint32_t v = ntohl(a4.s_addr);
        return (v >> 24) == 10 || (v >> 24) == 127 || (v >> 24) == 0 ||
               (v & 0xFFF00000u) == 0xAC100000u ||  // 172.16/12
               (v & 0xFFFF0000u) == 0xC0A80000u ||  // 192.168/16
               (v & 0xFFFF0000u) == 0xA9FE0000u ||  // 169.254/16
               (v & 0xFFC00000u) == 0x64400000u ||  // 100.64/10 (CGNAT)
               (v >> 28) >= 0xE;                    // multicast / reserved
    }
    in6_addr a6;
    if (inet_pton(AF_INET6, ip.c_str(), &a6) == 1) {
        return IN6_IS_ADDR_LOOPBACK(&a6) || IN6_IS_ADDR_UNSPECIFIED(&a6) || IN6_IS_ADDR_LINKLOCAL(&a6) ||
               IN6_IS_ADDR_MULTICAST(&a6) || (a6.s6_addr[0] & 0xFE) == 0xFC;  // fc00::/7 ULA
    }
    return true;
}

namespace {
struct Svc { const char* name; Category cat; };
const std::map<uint16_t, Svc>& serviceTable() {
    static const std::map<uint16_t, Svc> t = {
        {20, {"ftp-data", Category::Data}}, {21, {"ftp", Category::Data}}, {22, {"ssh", Category::Remote}},
        {23, {"telnet", Category::Remote}}, {25, {"smtp", Category::Mail}}, {53, {"dns", Category::Infra}},
        {67, {"dhcp", Category::Infra}}, {68, {"dhcp", Category::Infra}}, {80, {"http", Category::Web}},
        {110, {"pop3", Category::Mail}}, {123, {"ntp", Category::Infra}}, {143, {"imap", Category::Mail}},
        {179, {"bgp", Category::Infra}}, {389, {"ldap", Category::Data}}, {443, {"https", Category::Web}},
        {465, {"smtps", Category::Mail}}, {587, {"submission", Category::Mail}}, {631, {"ipp", Category::Other}},
        {636, {"ldaps", Category::Data}}, {853, {"dns-tls", Category::Infra}}, {873, {"rsync", Category::Data}},
        {993, {"imaps", Category::Mail}}, {995, {"pop3s", Category::Mail}}, {1194, {"openvpn", Category::Remote}},
        {1883, {"mqtt", Category::Data}}, {1935, {"rtmp", Category::Realtime}}, {3000, {"http-dev", Category::Web}},
        {3306, {"mysql", Category::Data}}, {3389, {"rdp", Category::Remote}}, {3478, {"stun", Category::Realtime}},
        {3479, {"stun", Category::Realtime}}, {3480, {"stun", Category::Realtime}}, {3481, {"stun", Category::Realtime}},
        {5060, {"sip", Category::Realtime}}, {5222, {"xmpp", Category::Mail}}, {5223, {"push", Category::Mail}},
        {5228, {"push", Category::Mail}}, {5353, {"mdns", Category::Infra}}, {5432, {"postgres", Category::Data}},
        {5900, {"vnc", Category::Remote}}, {6379, {"redis", Category::Data}}, {6667, {"irc", Category::Mail}},
        {6697, {"ircs", Category::Mail}}, {8000, {"http-alt", Category::Web}}, {8008, {"http-alt", Category::Web}},
        {8080, {"http-alt", Category::Web}}, {8443, {"https-alt", Category::Web}}, {9418, {"git", Category::Data}},
        {4070, {"spotify", Category::Realtime}}, {19302, {"stun", Category::Realtime}}, {22000, {"syncthing", Category::Data}}, {27015, {"game", Category::Realtime}},
        {27017, {"mongodb", Category::Data}}, {51820, {"wireguard", Category::Remote}},
    };
    return t;
}
}  // namespace

std::string serviceName(uint16_t port, Proto p) {
    if (port == 443 && p == Proto::UDP) return "quic";
    auto& t = serviceTable();
    auto it = t.find(port);
    if (it != t.end()) return it->second.name;
    if (port >= 27000 && port <= 27050) return "game";
    // getservbyport is not thread-safe; only the UI thread calls this.
    static std::unordered_map<uint32_t, std::string> memo;
    uint32_t mk = port | (p == Proto::UDP ? 0x10000u : 0u);
    auto m = memo.find(mk);
    if (m != memo.end()) return m->second;
    std::string name;
    if (servent* se = getservbyport(htons(port), p == Proto::TCP ? "tcp" : "udp"); se && se->s_name)
        name = se->s_name;
    else
        name = std::to_string(port);
    memo[mk] = name;
    return name;
}

Category categorize(uint16_t port, Proto p) {
    (void)p;
    auto& t = serviceTable();
    auto it = t.find(port);
    if (it != t.end()) return it->second.cat;
    if (port >= 27000 && port <= 27050) return Category::Realtime;  // game servers
    if (port >= 50000 && p == Proto::UDP) return Category::Realtime;  // voice/video media
    return Category::Other;
}

const char* categoryName(Category c) {
    switch (c) {
        case Category::Web: return "web";
        case Category::Remote: return "ssh / remote";
        case Category::Infra: return "dns / infra";
        case Category::Mail: return "mail / chat";
        case Category::Realtime: return "voice / game";
        case Category::Data: return "data / dev";
        default: return "other";
    }
}

// ---------------------------------------------------------------------------

void Scanner::start() {
    stop_ = false;
    thread_ = std::thread([this] { run(); });
}

void Scanner::stop() {
    {
        std::lock_guard<std::mutex> lk(m_);
        stop_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

bool Scanner::latest(Snapshot& out, uint64_t& seq) {
    std::lock_guard<std::mutex> lk(m_);
    if (seq_ == seq) return false;
    out = latest_;
    seq = seq_;
    return true;
}

void Scanner::run() {
    while (true) {
        Snapshot s = scanOnce();
        std::unique_lock<std::mutex> lk(m_);
        latest_ = std::move(s);
        seq_++;
        if (cv_.wait_for(lk, std::chrono::milliseconds(interval_ms_), [this] { return stop_; })) break;
    }
}

static bool parseAddr(const std::string& tok, bool v6, std::string& ip, uint16_t& port, bool& is_v6) {
    auto colon = tok.find(':');
    if (colon == std::string::npos) return false;
    std::string hex = tok.substr(0, colon);
    port = (uint16_t)strtoul(tok.c_str() + colon + 1, nullptr, 16);
    char buf[INET6_ADDRSTRLEN];
    if (!v6) {
        if (hex.size() != 8) return false;
        in_addr a;
        a.s_addr = (uint32_t)strtoul(hex.c_str(), nullptr, 16);  // kernel prints the raw word in host order
        inet_ntop(AF_INET, &a, buf, sizeof buf);
        ip = buf;
        is_v6 = false;
        return true;
    }
    if (hex.size() != 32) return false;
    in6_addr a;
    for (int i = 0; i < 4; i++) {
        uint32_t w = (uint32_t)strtoul(hex.substr(i * 8, 8).c_str(), nullptr, 16);
        memcpy(&a.s6_addr[i * 4], &w, 4);
    }
    if (IN6_IS_ADDR_V4MAPPED(&a)) {
        in_addr a4;
        memcpy(&a4, &a.s6_addr[12], 4);
        inet_ntop(AF_INET, &a4, buf, sizeof buf);
        is_v6 = false;
    } else {
        inet_ntop(AF_INET6, &a, buf, sizeof buf);
        is_v6 = true;
    }
    ip = buf;
    return true;
}

void Scanner::scanTable(const char* path, Proto proto, bool v6, std::vector<RawConn>& out,
                        std::unordered_set<uint16_t>& listen_tcp, std::unordered_set<uint16_t>& listen_udp) {
    std::ifstream f(path);
    if (!f) return;
    std::string line;
    std::getline(f, line);  // header
    std::vector<std::string> tok;
    while (std::getline(f, line)) {
        tok.clear();
        std::istringstream iss(line);
        std::string t;
        while (iss >> t) tok.push_back(t);
        if (tok.size() < 10) continue;
        int st = (int)strtol(tok[3].c_str(), nullptr, 16);
        RawConn c;
        c.proto = proto;
        bool lv6 = false, rv6 = false;
        if (!parseAddr(tok[1], v6, c.local_ip, c.local_port, lv6)) continue;
        if (!parseAddr(tok[2], v6, c.remote_ip, c.remote_port, rv6)) continue;
        if (proto == Proto::TCP && st == 0x0A) { listen_tcp.insert(c.local_port); continue; }
        if (proto == Proto::UDP && st == 0x07) { listen_udp.insert(c.local_port); continue; }
        bool established = st == 0x01;
        bool syn_sent = proto == Proto::TCP && st == 0x02;
        // SYN_RECV (03) through LAST_ACK (09), and CLOSING (0B). A short request, or a port scan that
        // never finishes the handshake, can open and close between two polls. TIME_WAIT keeps the
        // socket listed for about a minute, so these states are how such connections get seen.
        bool closing = proto == Proto::TCP && ((st >= 0x03 && st <= 0x09) || st == 0x0B);
        if (!established && !syn_sent && !closing) continue;
        if (c.remote_port == 0 || c.remote_ip == "0.0.0.0" || c.remote_ip == "::") continue;
        c.v6 = rv6;
        c.connecting = syn_sent;
        c.closing = closing;
        c.inode = strtoull(tok[9].c_str(), nullptr, 10);
        c.remote_private = isPrivateIP(c.remote_ip);
        out.push_back(std::move(c));
    }
}

void Scanner::refreshProcesses() {
    inode_proc_.clear();
    DIR* proc = opendir("/proc");
    if (!proc) return;
    while (dirent* e = readdir(proc)) {
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        int pid = atoi(e->d_name);
        std::string base = std::string("/proc/") + e->d_name;
        DIR* fds = opendir((base + "/fd").c_str());
        if (!fds) continue;  // not ours (needs root) or gone
        std::string name;
        bool have_name = false;
        while (dirent* f = readdir(fds)) {
            if (f->d_name[0] == '.') continue;
            char link[64];
            ssize_t n = readlinkat(dirfd(fds), f->d_name, link, sizeof link - 1);
            if (n <= 8) continue;
            link[n] = 0;
            if (strncmp(link, "socket:[", 8) != 0) continue;
            if (!have_name) {
                std::ifstream comm(base + "/comm");
                std::getline(comm, name);
                have_name = true;
            }
            inode_proc_[strtoull(link + 8, nullptr, 10)] = {pid, name};
        }
        closedir(fds);
    }
    closedir(proc);
}

void Scanner::readNetDev(uint64_t& rx, uint64_t& tx) {
    rx = tx = 0;
    std::ifstream f("/proc/net/dev");
    std::string line;
    std::getline(f, line);
    std::getline(f, line);
    while (std::getline(f, line)) {
        auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string ifname = line.substr(0, colon);
        ifname.erase(0, ifname.find_first_not_of(' '));
        if (ifname == "lo") continue;
        std::istringstream iss(line.substr(colon + 1));
        uint64_t v[16] = {0};
        for (int i = 0; i < 16 && (iss >> v[i]); i++) {}
        rx += v[0];
        tx += v[8];
    }
}

Snapshot Scanner::scanOnce() {
    Snapshot s;
    std::unordered_set<uint16_t> listen_tcp, listen_udp;
    scanTable("/proc/net/tcp", Proto::TCP, false, s.conns, listen_tcp, listen_udp);
    scanTable("/proc/net/tcp6", Proto::TCP, true, s.conns, listen_tcp, listen_udp);
    scanTable("/proc/net/udp", Proto::UDP, false, s.conns, listen_tcp, listen_udp);
    scanTable("/proc/net/udp6", Proto::UDP, true, s.conns, listen_tcp, listen_udp);

    auto now = Clock::now();
    bool unknown = false;
    for (auto& c : s.conns) if (c.inode && !inode_proc_.count(c.inode)) { unknown = true; break; }
    double since = secondsSince(last_proc_refresh_, now);
    if ((unknown && since > 2.0) || since > 10.0) {
        refreshProcesses();
        last_proc_refresh_ = now;
    }

    // Hide our own geolocation requests.
    static const int self = getpid();
    for (auto& c : s.conns) {
        auto& listeners = c.proto == Proto::TCP ? listen_tcp : listen_udp;
        c.outgoing = !listeners.count(c.local_port);
        auto it = inode_proc_.find(c.inode);
        if (it != inode_proc_.end()) { c.pid = it->second.pid; c.process = it->second.name; }
    }
    s.conns.erase(std::remove_if(s.conns.begin(), s.conns.end(), [](const RawConn& c) { return c.pid == self; }),
                  s.conns.end());
    readNetDev(s.rx_bytes, s.tx_bytes);
    s.when = Clock::now();
    return s;
}
