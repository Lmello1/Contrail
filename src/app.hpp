#pragma once
#include <deque>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "geo.hpp"
#include "net.hpp"

struct Options {
    bool demo = false;
    bool geo = true;
    bool ascii = false;
    bool show_local = false;
    int interval_ms = 100;
    bool have_home = false;
    double home_lat = 0, home_lon = 0;
};

class App {
public:
    App(const Options& o, GeoService& geo);
    void merge(const Snapshot& s);
    void handleKey(int ch, bool& quit);
    void render();
    bool paused() const { return paused_; }

private:
    struct Tracked {
        RawConn c;
        TimePoint first_seen{}, closed_at{};
        bool alive = true;
        uint64_t order = 0;
    };
    struct Host {
        std::string ip;
        GeoInfo geo;
        bool geo_ok = false;
        TimePoint first_seen{}, geo_at{}, closed_at{};
        bool alive = false;
        bool outgoing = true;
        int live = 0;
        int votes = 0;
        int cats[(int)Category::COUNT] = {0};
        Category cat = Category::Other;
        double seed = 0;
    };
    struct Cell {
        uint8_t bits = 0, prio = 0;
        short pair = 0;
        int attr = 0;
        char glyph[5] = {0};
        uint8_t gprio = 0;
        short gpair = 0;
        int gattr = 0;
    };

    // layout
    void layout(int W, int H);
    void buildLand();
    // map canvas
    void proj(double lat, double lon, double& x, double& y) const;
    void plot(double x, double y, short pair, int attr, uint8_t prio);
    void glyph(int cx, int cy, const char* g, short pair, int attr, uint8_t prio);
    bool label(int cx, int cy, const std::string& text, short pair, uint8_t prio);
    void drawHost(const Host& h, bool have_home, double hx, double hy, bool selected);
    // panels
    void drawHeader(int W);
    void drawMap();
    void drawSidebar();
    void drawList();
    void drawFooter(int W, int H);
    void drawHelp(int W, int H);
    void resolveGeo();
    std::string selectedIP() const;
    GeoInfo geoFor(const std::string& ip);

    Options opt_;
    GeoService& geo_;
    TimePoint t0_, now_;
    double now_s_ = 0;

    std::unordered_map<std::string, Tracked> conns_;
    std::unordered_map<std::string, Host> hosts_;
    uint64_t order_ = 0;

    // session stats
    std::unordered_set<std::string> seen_hosts_, seen_countries_;
    std::unordered_set<std::string> closing_seen_;  // closing sockets already accounted for
    int live_peak_ = 0;
    bool primed_ = false;  // first snapshot taken: closing sockets from before launch are not hits
    uint64_t seen_conns_ = 0;
    std::deque<double> rx_hist_, tx_hist_, live_hist_;
    double rx_rate_ = 0, tx_rate_ = 0;
    uint64_t prev_rx_ = 0, prev_tx_ = 0;
    TimePoint prev_when_{};
    bool have_prev_ = false;

    // ui state
    bool show_sidebar_ = true, show_list_ = true, show_help_ = false, paused_ = false;
    std::string sel_key_;
    std::vector<std::string> row_keys_;
    int scroll_ = 0;

    // geometry
    int body_y_ = 1, body_h_ = 0;
    int mx_ = 0, my_ = 0, mw_ = 0, mh_ = 0;  // map rect, in cells
    int lx_ = 0, ly_ = 0, lw_ = 0, lh_ = 0;  // list rect
    int sx_ = 0, sw_ = 0;                    // sidebar
    int land_w_ = -1, land_h_ = -1;
    std::vector<uint8_t> land_, coast_;
    std::vector<Cell> cells_;
};
