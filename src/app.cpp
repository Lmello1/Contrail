#include "app.hpp"

#include <ncurses.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <random>

#include "worldmap.hpp"

// ---------------------------------------------------------------------------
// Palette

namespace {
constexpr short P_TEXT = 1, P_DIM = 2, P_TITLE = 3, P_ACCENT = 4, P_LAND = 5, P_COAST = 6, P_HOME = 7, P_LABEL = 8, P_FADE = 9, P_SEL = 10, P_WARN = 11, P_GOOD = 12, P_BAR = 13, P_HEAD = 14, P_CAT = 20, P_CATDIM = 30;
int g_attr[64];  // extra attributes per pair (A_DIM/A_BOLD fallbacks on 8-colour terminals)

inline int A(short p) { return COLOR_PAIR(p) | g_attr[p]; }
inline short catPair(Category c, bool bright) { return (short)((bright ? P_CAT : P_CATDIM) + (int)c); }

constexpr double LAT_TOP = 84.0, LAT_BOT = -58.0;  // crop polar regions nobody routes through
constexpr double LINGER_S = 10.0;                  // closed connections stay listed this long
constexpr double HOST_FADE_S = 10.0;               // arcs fade out this long after the last connection closes
constexpr double STATS_S = 1.0;                    // bandwidth and history graphs sample this often
constexpr double DRAW_IN_S = 0.9;                  // arc "launch" animation
constexpr double GEO_WAIT_S = 20.0;                // keep a closed host this long while its location is looked up
constexpr size_t HIST = 120;

const uint8_t BR[4][2] = {{0x01, 0x08}, {0x02, 0x10}, {0x04, 0x20}, {0x40, 0x80}};

void putBraille(int y, int x, uint8_t bits, char ascii) {
    if (g_unicode) {
        char s[4] = {(char)0xE2, (char)(0xA0 | (bits >> 6)), (char)(0x80 | (bits & 0x3F)), 0};
        mvaddstr(y, x, s);
    } else {
        mvaddch(y, x, ascii);
    }
}

double hash01(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
    return (x & 0xFFFFFF) / (double)0xFFFFFF;
}

const char* U(const char* uni, const char* ascii) { return g_unicode ? uni : ascii; }

std::string spark(const std::deque<double>& h, int width) {
    static const char* blocks[] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
    static const char ascii[] = "_.-~=+*#";
    std::string out;
    if (width <= 0) return out;
    size_t start = h.size() > (size_t)width ? h.size() - width : 0;
    double mx = 0;
    for (size_t i = start; i < h.size(); i++) mx = std::max(mx, h[i]);
    for (int i = 0; i < width - (int)(h.size() - start); i++) out += ' ';
    for (size_t i = start; i < h.size(); i++) {
        int lvl = mx > 0 ? (int)std::lround(h[i] / mx * 7) : 0;
        lvl = std::clamp(lvl, 0, 7);
        if (g_unicode) out += blocks[lvl]; else out += ascii[lvl];
    }
    return out;
}

std::string bar(double v, double mx, int width) {
    static const char* part[] = {"", "▏", "▎", "▍", "▌", "▋", "▊", "▉"};
    std::string out;
    if (mx <= 0 || width <= 0) return std::string(std::max(0, width), ' ');
    double cells = std::clamp(v / mx, 0.0, 1.0) * width;
    int full = (int)cells;
    int frac = (int)((cells - full) * 8);
    int used = 0;
    for (int i = 0; i < full; i++, used++) out += U("█", "#");
    if (full < width && frac > 0 && g_unicode) { out += part[frac]; used++; }
    if (full == 0 && v > 0 && used == 0) { out += U("▏", "|"); used++; }
    out += std::string(width - used, ' ');
    return out;
}

void rule(int y, int x, int w) {
    for (int i = 0; i < w; i++) mvaddstr(y, x + i, U("─", "-"));
}
}  // namespace

void initColors() {
    for (int& a : g_attr) a = 0;
    if (!has_colors()) {
        g_attr[P_TITLE] = A_REVERSE; g_attr[P_SEL] = A_BOLD; g_attr[P_HOME] = A_BOLD; g_attr[P_HEAD] = A_BOLD;
        g_attr[P_DIM] = A_DIM; g_attr[P_FADE] = A_DIM; g_attr[P_LAND] = A_DIM;
        return;
    }
    start_color();
    use_default_colors();
    struct Def { short pair, c256, c8, bg256, bg8; int attr8; };
    const Def defs[] = {
        {P_TEXT, 252, COLOR_WHITE, -1, -1, 0},       {P_DIM, 244, COLOR_WHITE, -1, -1, A_DIM},
        {P_TITLE, 16, COLOR_BLACK, 37, COLOR_CYAN, 0}, {P_ACCENT, 81, COLOR_CYAN, -1, -1, A_BOLD},
        {P_LAND, 24, COLOR_BLUE, -1, -1, 0},          {P_COAST, 31, COLOR_CYAN, -1, -1, A_DIM},
        {P_HOME, 220, COLOR_YELLOW, -1, -1, A_BOLD},  {P_LABEL, 250, COLOR_WHITE, -1, -1, 0},
        {P_FADE, 239, COLOR_WHITE, -1, -1, A_DIM},    {P_SEL, 231, COLOR_WHITE, -1, -1, A_BOLD},
        {P_WARN, 203, COLOR_RED, -1, -1, 0},          {P_GOOD, 114, COLOR_GREEN, -1, -1, 0},
        {P_BAR, 38, COLOR_CYAN, -1, -1, 0},           {P_HEAD, 231, COLOR_WHITE, -1, -1, A_BOLD},
    };
    bool rich = COLORS >= 256;
    for (auto& d : defs) {
        init_pair(d.pair, rich ? d.c256 : d.c8, rich ? d.bg256 : d.bg8);
        if (!rich) g_attr[d.pair] = d.attr8;
    }
    // Category colours: bright for packets / markers, dim for the arc itself.
    const short cat256[][2] = {{51, 30}, {118, 28}, {226, 136}, {213, 127}, {208, 130}, {141, 97}, {252, 242}};
    const short cat8[] = {COLOR_CYAN, COLOR_GREEN, COLOR_YELLOW, COLOR_MAGENTA, COLOR_RED, COLOR_BLUE, COLOR_WHITE};
    for (int i = 0; i < (int)Category::COUNT; i++) {
        init_pair(P_CAT + i, rich ? cat256[i][0] : cat8[i], -1);
        init_pair(P_CATDIM + i, rich ? cat256[i][1] : cat8[i], -1);
        if (!rich) { g_attr[P_CAT + i] = A_BOLD; g_attr[P_CATDIM + i] = A_DIM; }
    }
}

// ---------------------------------------------------------------------------
// State

App::App(const Options& o, GeoService& geo) : opt_(o), geo_(geo) {
    t0_ = now_ = Clock::now();
    show_list_ = true;
}

void App::merge(const Snapshot& s) {
    auto now = Clock::now();

    // Connections are polled fast, but rates and graphs are sampled once per STATS_S so the numbers
    // stay readable and each graph column is still one second.
    bool stats_tick = !have_prev_;
    if (have_prev_) {
        double dt = secondsSince(prev_when_, s.when);
        if (dt >= STATS_S) {
            rx_rate_ = s.rx_bytes >= prev_rx_ ? (s.rx_bytes - prev_rx_) / dt : 0;
            tx_rate_ = s.tx_bytes >= prev_tx_ ? (s.tx_bytes - prev_tx_) / dt : 0;
            rx_hist_.push_back(rx_rate_);
            tx_hist_.push_back(tx_rate_);
            if (rx_hist_.size() > HIST) rx_hist_.pop_front();
            if (tx_hist_.size() > HIST) tx_hist_.pop_front();
            stats_tick = true;
        }
    }
    if (stats_tick) { prev_rx_ = s.rx_bytes; prev_tx_ = s.tx_bytes; prev_when_ = s.when; have_prev_ = true; }

    std::unordered_set<std::string> present, closing_now;
    std::vector<const RawConn*> brief;  // opened and closed between polls: first seen already closing
    present.reserve(s.conns.size() * 2);
    for (auto& c : s.conns) {
        std::string k = c.key();
        if (c.closing) {
            // Never counts as live. A connection we were tracking closes through its absence from
            // `present`; one we never saw open shows up once as an already-closed hit.
            closing_now.insert(k);
            if (!primed_ || conns_.count(k) || closing_seen_.count(k)) continue;
            Tracked t;
            t.c = c;
            t.first_seen = t.closed_at = now;
            t.alive = false;
            t.order = ++order_;
            conns_.emplace(k, std::move(t));
            if (!c.remote_private) { seen_conns_++; seen_hosts_.insert(c.remote_ip); brief.push_back(&c); }
            continue;
        }
        present.insert(k);
        auto it = conns_.find(k);
        if (it == conns_.end()) {
            Tracked t;
            t.c = c;
            t.first_seen = now;
            t.order = ++order_;
            conns_.emplace(k, std::move(t));
            if (!c.remote_private) { seen_conns_++; seen_hosts_.insert(c.remote_ip); }
        } else {
            Tracked& t = it->second;
            std::string proc = t.c.process;
            int pid = t.c.pid;
            t.c = c;
            if (t.c.process.empty()) { t.c.process = proc; t.c.pid = pid; }
            t.alive = true;
        }
    }
    for (auto it = conns_.begin(); it != conns_.end();) {
        Tracked& t = it->second;
        if (t.alive && !present.count(it->first)) { t.alive = false; t.closed_at = now; }
        if (!t.alive && secondsSince(t.closed_at, now) > LINGER_S) it = conns_.erase(it);
        else ++it;
    }

    closing_seen_ = std::move(closing_now);
    primed_ = true;

    // Aggregate live connections per remote host: one arc per host.
    for (auto& [ip, h] : hosts_) { h.live = 0; h.votes = 0; std::fill(std::begin(h.cats), std::end(h.cats), 0); }
    static std::mt19937 rng(12345);
    // A brief hit gets an arc that starts out closed, so it launches and fades without lingering.
    for (const RawConn* c : brief) {
        Host& h = hosts_[c->remote_ip];
        if (h.ip.empty()) {
            h.ip = c->remote_ip;
            h.first_seen = now;
            h.seed = std::uniform_real_distribution<double>(0, 1)(rng);
        }
        if (h.alive) continue;
        if (h.geo_ok && secondsSince(h.closed_at, now) > HOST_FADE_S) h.geo_at = now;  // relaunch
        h.closed_at = now;
        h.outgoing = c->outgoing;
        h.cat = categorize(c->servicePort(), c->proto);
    }
    int live_public = 0;
    for (auto& [k, t] : conns_) {
        if (!t.alive || t.c.remote_private) continue;
        live_public++;
        Host& h = hosts_[t.c.remote_ip];
        if (h.ip.empty()) {
            h.ip = t.c.remote_ip;
            h.first_seen = now;
            h.seed = std::uniform_real_distribution<double>(0, 1)(rng);
        }
        h.live++;
        h.votes += t.c.outgoing ? 1 : -1;
        h.cats[(int)categorize(t.c.servicePort(), t.c.proto)]++;
    }
    for (auto it = hosts_.begin(); it != hosts_.end();) {
        Host& h = it->second;
        bool was = h.alive;
        h.alive = h.live > 0;
        if (was && !h.alive) h.closed_at = now;
        if (!was && h.alive && h.geo_ok && secondsSince(h.closed_at, now) > HOST_FADE_S) h.geo_at = now;  // relaunch
        if (h.alive) {
            h.outgoing = h.votes >= 0;
            int best = 0;
            for (int i = 1; i < (int)Category::COUNT; i++) if (h.cats[i] > h.cats[best]) best = i;
            h.cat = (Category)best;
        }
        bool waiting_geo = !h.geo_ok && secondsSince(h.first_seen, now) < GEO_WAIT_S;
        if (!h.alive && !waiting_geo && secondsSince(h.closed_at, now) > HOST_FADE_S) it = hosts_.erase(it);
        else ++it;
    }
    live_peak_ = std::max(live_peak_, live_public);  // peak of the second, so short bursts still register
    if (stats_tick) {
        live_hist_.push_back(live_peak_);
        if (live_hist_.size() > HIST) live_hist_.pop_front();
        live_peak_ = 0;
    }
    resolveGeo();
}

void App::resolveGeo() {
    for (auto& [ip, h] : hosts_) {
        if (h.geo_ok) continue;
        if (geo_.lookup(ip, h.geo)) {
            h.geo_ok = true;
            h.geo_at = Clock::now();
            if (!h.alive) h.closed_at = h.geo_at;  // closed before it could be drawn: fade from now
            if (!h.geo.cc.empty()) seen_countries_.insert(h.geo.cc);
        }
    }
}

GeoInfo App::geoFor(const std::string& ip) {
    auto it = hosts_.find(ip);
    if (it != hosts_.end() && it->second.geo_ok) return it->second.geo;
    GeoInfo g;
    geo_.peek(ip, g);
    return g;
}

std::string App::selectedIP() const {
    auto it = conns_.find(sel_key_);
    return it == conns_.end() ? std::string() : it->second.c.remote_ip;
}

void App::handleKey(int ch, bool& quit) {
    if (show_help_ && ch != ERR && ch != 'q' && ch != 'Q') { show_help_ = false; return; }  // any key closes help
    auto move = [&](int d) {
        if (row_keys_.empty()) return;
        int idx = -1;
        for (int i = 0; i < (int)row_keys_.size(); i++) if (row_keys_[i] == sel_key_) idx = i;
        idx = idx < 0 ? (d > 0 ? 0 : (int)row_keys_.size() - 1) : std::clamp(idx + d, 0, (int)row_keys_.size() - 1);
        sel_key_ = row_keys_[idx];
    };
    switch (ch) {
        case 'q': case 'Q': quit = true; break;
        case 's': show_sidebar_ = !show_sidebar_; break;
        case 'l': show_list_ = !show_list_; break;
        case 'p': case ' ': paused_ = !paused_; break;
        case 'a': opt_.show_local = !opt_.show_local; break;
        case '?': case 'h': show_help_ = true; break;
        case KEY_UP: case 'k': move(-1); break;
        case KEY_DOWN: case 'j': move(1); break;
        case KEY_PPAGE: move(-10); break;
        case KEY_NPAGE: move(10); break;
        case KEY_HOME: case 'g': if (!row_keys_.empty()) sel_key_ = row_keys_.front(); break;
        case KEY_END: case 'G': if (!row_keys_.empty()) sel_key_ = row_keys_.back(); break;
        case 27: case 'x': sel_key_.clear(); break;
        case 'r': clearok(curscr, TRUE); break;
        default: break;
    }
}

// ---------------------------------------------------------------------------
// Layout & map canvas

void App::layout(int W, int H) {
    body_y_ = 1;
    body_h_ = H - 2;
    sw_ = (show_sidebar_ && W >= 100) ? std::clamp(W / 5, 32, 40) : 0;
    int main_w = W - (sw_ ? sw_ + 1 : 0);
    sx_ = main_w + 1;

    // Rows that keep the equirectangular map undistorted (braille dots are ~square).
    double rows_per_col = (LAT_TOP - LAT_BOT) / 720.0;
    int ideal_h = std::max(6, (int)std::lround(main_w * rows_per_col));
    int map_h;
    if (show_list_) {
        int min_list = std::min(8, body_h_ / 3);
        map_h = std::min(ideal_h, body_h_ - min_list);
    } else {
        map_h = std::min(ideal_h, body_h_);
    }
    map_h = std::max(map_h, 4);
    int map_w = main_w;
    if (map_h * 1.35 < ideal_h) map_w = std::min(main_w, (int)std::lround(map_h * 1.35 / rows_per_col));

    mw_ = map_w;
    mh_ = map_h;
    mx_ = (main_w - map_w) / 2;
    my_ = show_list_ ? body_y_ : body_y_ + (body_h_ - map_h) / 2;
    lx_ = 0;
    ly_ = body_y_ + map_h;
    lw_ = main_w;
    lh_ = show_list_ ? body_y_ + body_h_ - ly_ : 0;
    if (mw_ != land_w_ || mh_ != land_h_) buildLand();
}

void App::buildLand() {
    land_w_ = mw_;
    land_h_ = mh_;
    land_.assign((size_t)mw_ * mh_, 0);
    coast_.assign((size_t)mw_ * mh_, 0);
    const WorldMask& M = WorldMask::get();
    int DW = mw_ * 2, DH = mh_ * 4;
    for (int dy = 0; dy < DH; dy++) {
        double lat = LAT_TOP - (dy + 0.5) / DH * (LAT_TOP - LAT_BOT);
        for (int dx = 0; dx < DW; dx++) {
            double lon = -180.0 + (dx + 0.5) / DW * 360.0;
            if (M.land(lat, lon)) land_[(size_t)(dy / 4) * mw_ + dx / 2] |= BR[dy & 3][dx & 1];
        }
    }
    for (size_t i = 0; i < land_.size(); i++) coast_[i] = land_[i] && land_[i] != 0xFF;
}

void App::proj(double lat, double lon, double& x, double& y) const {
    lat = std::clamp(lat, LAT_BOT, LAT_TOP);
    x = (lon + 180.0) / 360.0 * (mw_ * 2);
    y = (LAT_TOP - lat) / (LAT_TOP - LAT_BOT) * (mh_ * 4);
}

void App::plot(double x, double y, short pair, int attr, uint8_t prio) {
    int ix = (int)std::floor(x), iy = (int)std::floor(y);
    int DW = mw_ * 2;
    ix = ((ix % DW) + DW) % DW;  // arcs may cross the date line and wrap around
    if (iy < 0 || iy >= mh_ * 4) return;
    Cell& c = cells_[(size_t)(iy >> 2) * mw_ + (ix >> 1)];
    c.bits |= BR[iy & 3][ix & 1];
    if (prio >= c.prio) { c.prio = prio; c.pair = pair; c.attr = attr; }
}

void App::glyph(int cx, int cy, const char* g, short pair, int attr, uint8_t prio) {
    if (cx < 0 || cy < 0 || cx >= mw_ || cy >= mh_) return;
    Cell& c = cells_[(size_t)cy * mw_ + cx];
    if (prio < c.gprio) return;
    snprintf(c.glyph, sizeof c.glyph, "%s", g);
    c.gprio = prio; c.gpair = pair; c.gattr = attr;
}

// Places a text label beside a marker if the space is free.
bool App::label(int cx, int cy, const std::string& text, short pair, uint8_t prio) {
    std::vector<std::string> cps;
    for (size_t i = 0; i < text.size();) {
        size_t n = 1;
        unsigned char c = (unsigned char)text[i];
        if (c >= 0xF0) n = 4; else if (c >= 0xE0) n = 3; else if (c >= 0xC0) n = 2;
        cps.push_back(text.substr(i, n));
        i += n;
    }
    int len = (int)cps.size();
    if (cy < 0 || cy >= mh_) return false;
    for (int x0 : {cx + 2, cx - 1 - len}) {
        if (x0 < 0 || x0 + len > mw_) continue;
        bool free = true;
        for (int i = -1; i <= len && free; i++) {
            int x = x0 + i;
            if (x >= 0 && x < mw_ && cells_[(size_t)cy * mw_ + x].gprio >= prio) free = false;
        }
        if (!free) continue;
        for (int i = 0; i < len; i++) glyph(x0 + i, cy, cps[i].c_str(), pair, 0, prio);
        return true;
    }
    return false;
}

void App::drawHost(const Host& h, bool have_home, double hx, double hy, bool sel) {
    double rx, ry;
    proj(h.geo.lat, h.geo.lon, rx, ry);
    double age = secondsSince(h.geo_at, now_);
    double fade = 1.0;
    if (!h.alive) {
        fade = 1.0 - secondsSince(h.closed_at, now_) / HOST_FADE_S;
        if (fade <= 0) return;
    }
    short bright = sel ? P_SEL : catPair(h.cat, true);
    short dim = sel ? P_SEL : (h.alive ? catPair(h.cat, false) : P_FADE);
    uint8_t boost = sel ? 6 : 0;

    // Shockwave ring when a new host lights up.
    if (age < 1.0 && (h.alive || h.closed_at >= h.geo_at)) {
        double r = 1.5 + age * 10;
        int n = (int)(r * 7) + 8;
        for (int i = 0; i < n; i++) {
            double a = 2 * M_PI * i / n;
            plot(rx + std::cos(a) * r, ry + std::sin(a) * r, bright, 0, 2);
        }
    }

    if (have_home) {
        // Take the short way round: across the Pacific rather than over Europe.
        double DW = mw_ * 2.0;
        if (rx - hx > DW / 2) rx -= DW;
        else if (hx - rx > DW / 2) rx += DW;
        // Quadratic Bezier, bowed upward like a flight path.
        double dx = rx - hx, dy = ry - hy, len = std::hypot(dx, dy);
        if (len >= 3) {
            double mxp = (hx + rx) / 2, myp = (hy + ry) / 2;
            double px = -dy / len, py = dx / len;
            if (py > 0) { px = -px; py = -py; }
            double lift = std::min(len * 0.28, (double)mh_ * 4 * 0.45);
            double cx = mxp + px * lift, cy = std::max(myp + py * lift, -(hy + ry) / 2 + 1);
            auto pt = [&](double t, double& x, double& y) {
                double u = 1 - t;
                x = u * u * hx + 2 * u * t * cx + t * t * rx;
                y = u * u * hy + 2 * u * t * cy + t * t * ry;
            };
            int n = std::max(16, (int)(len * 1.4));
            bool out = h.outgoing;
            double pin = std::min(1.0, age / DRAW_IN_S);
            pin = 1 - std::pow(1 - pin, 3);  // ease-out
            // `s` runs along the direction of travel (us -> them for outgoing).
            auto at = [&](double s, double& x, double& y) { pt(out ? s : 1 - s, x, y); };

            for (int i = 0; i <= n; i++) {
                double s = (double)i / n;
                if (s > pin) break;
                if (!h.alive && hash01((uint32_t)(i * 2654435761u) ^ (uint32_t)(h.seed * 1e6)) > fade) continue;
                double x, y;
                at(s, x, y);
                plot(x, y, dim, sel ? A_BOLD : 0, (uint8_t)(1 + boost));
            }
            double step = 1.0 / n;
            if (pin < 1.0) {
                for (int j = 0; j < 4; j++) {
                    double x, y;
                    at(std::max(0.0, pin - j * step), x, y);
                    plot(x, y, j == 0 ? P_HEAD : bright, j == 0 ? A_BOLD : 0, (uint8_t)(5 + boost));
                }
            } else if (h.alive) {
                int packets = std::min(4, 1 + h.live / 3);
                double speed = 1.0 / (1.2 + len / 110.0);  // laps per second
                for (int k = 0; k < packets; k++) {
                    double ph = std::fmod(now_s_ * speed + h.seed + (double)k / packets, 1.0);
                    for (int j = 0; j < 5; j++) {
                        double s = ph - j * step * 1.3;
                        if (s < 0) break;
                        double x, y;
                        at(s, x, y);
                        plot(x, y, j == 0 ? P_HEAD : bright, j == 0 ? A_BOLD : 0, (uint8_t)((j == 0 ? 5 : 4) + boost));
                    }
                }
            }
        }
    }

    proj(h.geo.lat, h.geo.lon, rx, ry);  // undo any date-line shift
    int cx = (int)(rx / 2), cy = (int)(ry / 4);
    const char* g;
    if (!h.alive) g = U("○", "o");
    else if (age < 1.5) g = U("◉", "@");
    else g = U("●", "O");
    glyph(cx, cy, g, h.alive ? bright : P_FADE, sel ? A_BOLD : 0, (uint8_t)(sel ? 20 : 3 + std::min(h.live, 8)));
}

void App::drawMap() {
    cells_.assign((size_t)mw_ * mh_, Cell{});
    GeoInfo home;
    bool have_home = geo_.home(home);
    double hx = 0, hy = 0;
    if (have_home) proj(home.lat, home.lon, hx, hy);

    std::string sel_ip = selectedIP();
    const Host* sel = nullptr;
    for (auto& [ip, h] : hosts_) {
        if (!h.geo_ok) continue;
        if (ip == sel_ip) { sel = &h; continue; }
        drawHost(h, have_home, hx, hy, false);
    }
    if (sel) drawHost(*sel, have_home, hx, hy, true);

    if (have_home) {
        int cx = (int)(hx / 2), cy = (int)(hy / 4);
        glyph(cx, cy, U("◈", "#"), P_HOME, A_BOLD, 30);
    }

    // Labels: selected host, home, then the busiest locations.
    if (sel) {
        double x, y;
        proj(sel->geo.lat, sel->geo.lon, x, y);
        label((int)(x / 2), (int)(y / 4), sel->geo.place(), P_SEL, 25);
    }
    if (have_home) label((int)(hx / 2), (int)(hy / 4), home.city.empty() ? "you" : home.city, P_HOME, 24);
    if (mw_ >= 70) {
        std::map<int, std::pair<int, const Host*>> spots;  // cell -> (live, host)
        for (auto& [ip, h] : hosts_) {
            if (!h.geo_ok || !h.alive) continue;
            double x, y;
            proj(h.geo.lat, h.geo.lon, x, y);
            int key = (int)(y / 4) * mw_ + (int)(x / 2);
            auto& s = spots[key];
            s.first += h.live;
            if (!s.second) s.second = &h;
        }
        std::vector<std::pair<int, const Host*>> ranked;
        for (auto& kv : spots) ranked.push_back(kv.second);
        std::sort(ranked.begin(), ranked.end(), [](auto& a, auto& b) { return a.first > b.first; });
        int budget = mw_ / 22;
        for (auto& [live, h] : ranked) {
            if (budget <= 0) break;
            double x, y;
            proj(h->geo.lat, h->geo.lon, x, y);
            std::string text = h->geo.city.empty() ? h->geo.cc : h->geo.city;
            if (text.empty()) continue;
            if (live > 1) text += " " + std::to_string(live);
            if (label((int)(x / 2), (int)(y / 4), text, P_LABEL, 12)) budget--;
        }
    }

    // Flush to the screen.
    for (int y = 0; y < mh_; y++) {
        for (int x = 0; x < mw_; x++) {
            size_t i = (size_t)y * mw_ + x;
            const Cell& c = cells_[i];
            if (c.glyph[0]) {
                attrset(A(c.gpair) | c.gattr);
                mvaddstr(my_ + y, mx_ + x, c.glyph);
            } else if (c.bits) {
                attrset(A(c.pair) | c.attr);
                putBraille(my_ + y, mx_ + x, c.bits, c.prio >= 4 ? '*' : (c.prio >= 2 ? '+' : '.'));
            } else if (land_[i]) {
                attrset(A(coast_[i] ? P_COAST : P_LAND));
                putBraille(my_ + y, mx_ + x, land_[i], coast_[i] ? '.' : ':');
            }
        }
    }
    attrset(A_NORMAL);

    if (!have_home && mh_ > 2) {
        attrset(A(P_DIM));
        const char* msg = geo_.enabled() ? " locating you... " : " no home location: use --home LAT,LON ";
        mvaddstr(my_ + mh_ - 1, mx_ + 1, msg);
        attrset(A_NORMAL);
    }
}

// ---------------------------------------------------------------------------
// Panels

void App::drawHeader(int W) {
    attrset(A(P_TITLE) | A_BOLD);
    mvhline(0, 0, ' ', W);
    mvaddstr(0, 1, U("◆ CONTRAIL", "* CONTRAIL"));
    attrset(A(P_TITLE));
    addstr("  live network map");
    if (opt_.demo) { attrset(A(P_TITLE) | A_BOLD); addstr("  [DEMO]"); }

    int live = 0, hosts = 0;
    for (auto& [k, t] : conns_) if (t.alive && !t.c.remote_private) live++;
    for (auto& [ip, h] : hosts_) if (h.alive) hosts++;
    char buf[160];
    time_t tt = time(nullptr);
    char clk[16];
    strftime(clk, sizeof clk, "%H:%M:%S", localtime(&tt));
    snprintf(buf, sizeof buf, "%s%d conns  %d hosts  %s%s  %s%s  %s ", paused_ ? "PAUSED  " : "", live, hosts,
             U("↓", "rx "), (humanBytes(rx_rate_) + "/s").c_str(), U("↑", "tx "), (humanBytes(tx_rate_) + "/s").c_str(),
             clk);
    std::string s = buf;
    int x = W - u8len(s);
    if (x <= 30) {  // narrow terminal: drop the throughput figures
        snprintf(buf, sizeof buf, "%s%d conns  %d hosts ", paused_ ? "PAUSED " : "", live, hosts);
        s = buf;
        x = W - u8len(s);
    }
    if (x > 20) { attrset(A(P_TITLE)); mvaddstr(0, x, s.c_str()); }
    attrset(A_NORMAL);
}

void App::drawSidebar() {
    int x = sx_ + 1, y = body_y_, w = sw_ - 2, ymax = body_y_ + body_h_;
    attrset(A(P_DIM));
    for (int yy = body_y_; yy < ymax; yy++) mvaddstr(yy, sx_ - 1, U("│", "|"));

    auto line = [&](short pair, int attr, const std::string& s) {
        if (y >= ymax) return;
        attrset(A(pair) | attr);
        mvaddstr(y++, x, u8fit(s, w, false).c_str());
    };
    auto heading = [&](const std::string& s) {
        if (y + 1 >= ymax) { y = ymax; return; }
        if (y > body_y_) y++;
        line(P_ACCENT, A_BOLD, s);
    };

    GeoInfo home;
    heading("YOU");
    if (geo_.home(home)) {
        line(P_TEXT, 0, home.place().empty() ? "home set manually" : home.place());
        if (!home.ip.empty()) line(P_DIM, 0, home.ip + (home.org.empty() ? "" : "  " + home.org));
    } else {
        line(P_DIM, 0, geo_.enabled() ? "locating..." : "unknown (--home)");
    }

    int live = 0, local = 0, out = 0, in = 0;
    std::map<std::string, int> countries, orgs, procs;
    int cats[(int)Category::COUNT] = {0};
    for (auto& [k, t] : conns_) {
        if (!t.alive) continue;
        if (t.c.remote_private) { local++; continue; }
        live++;
        (t.c.outgoing ? out : in)++;
        procs[t.c.process.empty() ? "?" : t.c.process]++;
        cats[(int)categorize(t.c.servicePort(), t.c.proto)]++;
        GeoInfo g = geoFor(t.c.remote_ip);
        if (g.ok) {
            countries[g.cc.empty() ? g.country : g.cc + " " + g.country]++;
            if (!g.org.empty()) orgs[g.org]++;
        }
    }

    heading("TRAFFIC");
    int sw = std::max(4, w - 13);
    {
        char b[64];
        snprintf(b, sizeof b, "%s %9s ", U("↓", "v"), (humanBytes(rx_rate_) + "/s").c_str());
        if (y < ymax) { attrset(A(P_TEXT)); mvaddstr(y, x, b); attrset(A(P_GOOD)); addstr(spark(rx_hist_, sw).c_str()); y++; }
        snprintf(b, sizeof b, "%s %9s ", U("↑", "^"), (humanBytes(tx_rate_) + "/s").c_str());
        if (y < ymax) { attrset(A(P_TEXT)); mvaddstr(y, x, b); attrset(A(P_WARN)); addstr(spark(tx_hist_, sw).c_str()); y++; }
        snprintf(b, sizeof b, "%s %4d conns ", U("↔", "="), live);
        if (y < ymax) { attrset(A(P_TEXT)); mvaddstr(y, x, b); attrset(A(P_BAR)); addstr(spark(live_hist_, sw).c_str()); y++; }
        snprintf(b, sizeof b, "out %d  in %d  lan %d", out, in, local);
        line(P_DIM, 0, b);
        snprintf(b, sizeof b, "session: %zu hosts, %zu countries", seen_hosts_.size(), seen_countries_.size());
        line(P_DIM, 0, b);
    }

    auto top = [&](const char* title, const std::map<std::string, int>& m, short pair) {
        if (m.empty()) return;
        std::vector<std::pair<std::string, int>> v(m.begin(), m.end());
        std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
        heading(title);
        int bw = std::max(3, w / 3);
        int nw = w - bw - 5;
        for (size_t i = 0; i < v.size() && i < 5 && y < ymax; i++) {
            attrset(A(P_TEXT));
            mvaddstr(y, x, u8fit(v[i].first, nw).c_str());
            attrset(A(pair));
            addstr((" " + bar(v[i].second, v[0].second, bw)).c_str());
            attrset(A(P_DIM));
            char n[16];
            snprintf(n, sizeof n, "%4d", v[i].second);
            addstr(n);
            y++;
        }
    };
    top("COUNTRIES", countries, P_BAR);
    top("NETWORKS", orgs, P_BAR);
    top("PROCESSES", procs, P_GOOD);

    heading("SERVICES");
    for (int i = 0; i < (int)Category::COUNT && y < ymax; i++) {
        attrset(A(catPair((Category)i, true)));
        mvaddstr(y, x, U("● ", "o "));
        attrset(A(cats[i] ? P_TEXT : P_DIM));
        char b[48];
        snprintf(b, sizeof b, "%-14s %4d", categoryName((Category)i), cats[i]);
        addstr(b);
        y++;
    }

    GeoStats gs = geo_.stats();
    heading("GEOLOCATION");
    if (!geo_.enabled()) line(P_DIM, 0, opt_.demo ? "simulated" : "off (cache only)");
    else {
        char b[96];
        snprintf(b, sizeof b, "%s  %zu cached  %zu queued", gs.state.c_str(), gs.cached, gs.pending);
        bool bad = gs.state == "offline" || gs.state == "rate limited" || gs.state.rfind("http", 0) == 0;
        line(bad ? P_WARN : P_DIM, 0, b);
    }
    attrset(A_NORMAL);
}

void App::drawList() {
    if (lh_ < 3) return;
    int y = ly_;
    std::vector<const Tracked*> rows;
    for (auto& [k, t] : conns_) if (opt_.show_local || !t.c.remote_private) rows.push_back(&t);
    std::sort(rows.begin(), rows.end(), [](const Tracked* a, const Tracked* b) {
        if (a->alive != b->alive) return a->alive;
        return a->order > b->order;
    });
    row_keys_.clear();
    for (auto* t : rows) row_keys_.push_back(t->c.key());

    int live = 0;
    for (auto* t : rows) live += t->alive;

    // Title rule, doubling as the detail line for the selected connection.
    attrset(A(P_DIM));
    rule(y, lx_, lw_);
    std::string title = " CONNECTIONS " + std::to_string(live) + " ";
    auto selit = conns_.find(sel_key_);
    if (selit != conns_.end()) {
        const RawConn& c = selit->second.c;
        GeoInfo g = geoFor(c.remote_ip);
        title += U("─ ", "- ");
        std::string d = (c.process.empty() ? "?" : c.process + "(" + std::to_string(c.pid) + ")") + " " +
                        (c.outgoing ? U("→", "->") : U("←", "<-")) + " " + (c.v6 ? "[" + c.remote_ip + "]" : c.remote_ip) + ":" +
                        std::to_string(c.remote_port) + "  " + serviceName(c.servicePort(), c.proto);
        if (g.ok) {
            d += "  " + (g.city.empty() ? g.country : g.city + ", " + g.country);
            if (!g.org.empty()) d += "  " + g.org;
            if (!g.as.empty()) d += "  " + g.as;
        }
        d += "  " + humanAge(secondsSince(selit->second.first_seen, now_)) + " ";
        attrset(A(P_ACCENT) | A_BOLD);
        mvaddstr(y, lx_ + 2, u8fit(title, lw_ - 4, false).c_str());
        attrset(A(P_SEL));
        int used = 2 + u8len(title);
        if (lw_ - used - 2 > 10) addstr(u8fit(d, lw_ - used - 2, false).c_str());
    } else {
        attrset(A(P_ACCENT) | A_BOLD);
        mvaddstr(y, lx_ + 2, title.c_str());
        if (opt_.show_local) { attrset(A(P_DIM)); addstr("(including LAN) "); }
    }
    y++;

    // Column widths
    int W = lw_ - 1;
    int c_proto = 5, c_dir = 2, c_proc = std::clamp(W / 9, 8, 16), c_svc = 10, c_age = 6;
    int rest = W - (2 + c_proto + c_dir + c_proc + c_svc + c_age + 6);
    int c_remote = std::max(15, rest * 34 / 100), c_loc = std::max(8, rest * 30 / 100);
    int c_org = std::max(0, rest - c_remote - c_loc);
    auto fmt = [&](const std::string& mark, const std::string& proto, const std::string& dir, const std::string& proc,
                   const std::string& remote, const std::string& svc, const std::string& loc, const std::string& org,
                   const std::string& age) {
        std::string s = u8fit(mark, 2) + u8fit(proto, c_proto) + u8fit(dir, c_dir) + " " + u8fit(proc, c_proc) + " " +
                        u8fit(remote, c_remote) + " " + u8fit(svc, c_svc) + " " + u8fit(loc, c_loc) + " " +
                        u8fit(org, c_org) + " ";
        std::string a = age;
        if ((int)a.size() < c_age) a = std::string(c_age - a.size(), ' ') + a;
        return s + a;
    };
    attrset(A(P_DIM) | A_BOLD);
    mvaddstr(y++, lx_, fmt("", "PROTO", "", "PROCESS", "REMOTE", "SERVICE", "LOCATION", "NETWORK", "AGE").c_str());

    int visible = ly_ + lh_ - y;
    if (visible <= 0) return;
    int sel = -1;
    for (int i = 0; i < (int)rows.size(); i++) if (row_keys_[i] == sel_key_) sel = i;
    if (sel >= 0) {
        if (sel < scroll_) scroll_ = sel;
        if (sel >= scroll_ + visible) scroll_ = sel - visible + 1;
    }
    scroll_ = std::clamp(scroll_, 0, std::max(0, (int)rows.size() - visible));

    for (int i = scroll_; i < (int)rows.size() && y < ly_ + lh_; i++) {
        const Tracked& t = *rows[i];
        const RawConn& c = t.c;
        GeoInfo g = c.remote_private ? GeoInfo{} : geoFor(c.remote_ip);
        double age = secondsSince(t.first_seen, now_);
        bool fresh = age < 2.0 && t.alive;
        std::string mark = !t.alive ? U("×", "x") : (fresh ? U("✦", "*") : (c.connecting ? U("…", ".") : ""));
        std::string remote = c.v6 ? "[" + c.remote_ip + "]:" + std::to_string(c.remote_port)
                                  : c.remote_ip + ":" + std::to_string(c.remote_port);
        std::string loc = c.remote_private ? "local network" : (g.ok ? g.place() : (geo_.enabled() ? "..." : ""));
        std::string proto = std::string(c.proto == Proto::TCP ? "tcp" : "udp") + (c.v6 ? "6" : "");
        std::string line = fmt(mark, proto, c.outgoing ? U("→", ">") : U("←", "<"),
                               c.process.empty() ? "?" : c.process, remote, serviceName(c.servicePort(), c.proto), loc,
                               g.org, humanAge(age));
        Category cat = categorize(c.servicePort(), c.proto);
        int attr;
        if (i == sel) attr = A(P_SEL) | A_REVERSE;
        else if (!t.alive) attr = A(P_FADE);
        else if (fresh) attr = A(catPair(cat, true)) | A_BOLD;
        else attr = A(P_TEXT);
        attrset(attr);
        mvaddstr(y, lx_, line.c_str());
        y++;
    }
    if (rows.empty()) {
        attrset(A(P_DIM));
        mvaddstr(y, lx_ + 2, opt_.show_local ? "no connections" : "no internet connections yet (press 'a' to include LAN)");
    }
    attrset(A_NORMAL);
}

void App::drawFooter(int W, int H) {
    attrset(A(P_DIM));
    mvhline(H - 1, 0, ' ', W);
    std::string keys = std::string(" q quit  ") + U("↑↓", "j/k") + " select  esc clear  s sidebar  l list  "
                       "p pause  a lan  ? help";
    mvaddstr(H - 1, 0, u8fit(keys, W, false).c_str());
    attrset(A_NORMAL);
}

void App::drawHelp(int W, int H) {
    const char* lines[] = {
        "CONTRAIL - live map of this machine's network connections",
        "",
        "Every arc is a remote host your computer is talking to right now.",
        "Packets travel away from you for outgoing connections and",
        "toward you for incoming ones. New hosts flash; closed ones fade.",
        "Arc colour = kind of service (see SERVICES in the sidebar).",
        "",
        "  up/down j/k   select a connection (highlights its arc)",
        "  esc / x       clear selection",
        "  s             toggle sidebar",
        "  l             toggle connection list",
        "  p / space     pause updates",
        "  a             include LAN / loopback connections in the list",
        "  q             quit",
        "",
        "Locations come from ip-api.com (cached in ~/.cache/contrail).",
        "Run with --no-geo to keep addresses on this machine.",
        "",
        "press any key",
    };
    int n = sizeof lines / sizeof *lines;
    int bw = 0;
    for (auto* l : lines) bw = std::max(bw, (int)strlen(l));
    bw += 4;
    int bh = n + 2;
    int x0 = std::max(0, (W - bw) / 2), y0 = std::max(0, (H - bh) / 2);
    attrset(A(P_TEXT));
    for (int y = 0; y < bh && y0 + y < H; y++) mvhline(y0 + y, x0, ' ', std::min(bw, W - x0));
    attrset(A(P_ACCENT));
    for (int y = 0; y < bh && y0 + y < H; y++) {  // frame
        bool edge = y == 0 || y == bh - 1;
        for (int x = 0; x < bw && x0 + x < W; x++) {
            bool side = x == 0 || x == bw - 1;
            const char* ch = nullptr;
            if (edge && side) ch = y == 0 ? (x == 0 ? U("\u256D", "+") : U("\u256E", "+")) : (x == 0 ? U("\u2570", "+") : U("\u256F", "+"));
            else if (edge) ch = U("\u2500", "-");
            else if (side) ch = U("\u2502", "|");
            if (ch) mvaddstr(y0 + y, x0 + x, ch);
        }
    }
    for (int i = 0; i < n && y0 + 1 + i < H; i++) {
        attrset(i == 0 ? A(P_ACCENT) | A_BOLD : A(P_TEXT));
        mvaddstr(y0 + 1 + i, x0 + 2, lines[i]);
    }
    attrset(A_NORMAL);
}

void App::render() {
    now_ = Clock::now();
    now_s_ = secondsSince(t0_, now_);
    int H = LINES, W = COLS;
    erase();
    if (W < 50 || H < 14) {
        mvaddstr(0, 0, "CONTRAIL needs at least 50x14");
        refresh();
        return;
    }
    resolveGeo();
    layout(W, H);
    drawHeader(W);
    drawMap();
    if (sw_) drawSidebar();
    if (show_list_) drawList();
    drawFooter(W, H);
    if (show_help_) drawHelp(W, H);
    refresh();
}
