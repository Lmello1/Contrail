// CONTRAIL - a live, animated world map of this machine's network connections.
#include <curl/curl.h>
#include <langinfo.h>
#include <ncurses.h>

#include <csignal>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>

#include "app.hpp"
#include "demo.hpp"
#include "geo.hpp"
#include "net.hpp"

bool g_unicode = true;
void initColors();

static volatile sig_atomic_t g_quit = 0;
static void onSignal(int) { g_quit = 1; }

static void usage(const char* argv0) {
    std::cout <<
        "CONTRAIL - live world map of your network connections\n\n"
        "usage: " << argv0 << " [options]\n\n"
        "  --demo             simulated traffic (no network access at all)\n"
        "  --no-geo           never send addresses to ip-api.com (uses the local cache only)\n"
        "  --home LAT,LON     pin your location instead of looking up your public IP\n"
        "  --interval MS      how often to poll connections (default 100)\n"
        "  --ascii            plain ASCII rendering for terminals without UTF-8\n"
        "  --lan              list LAN / loopback connections too\n"
        "  -h, --help         show this help\n\n"
        "By default the public IPs you connect to are sent to ip-api.com (free, plain HTTP)\n"
        "to find their locations. Results are cached in ~/.cache/contrail/geo.tsv.\n"
        "Run as root to see process names for every connection.\n";
}

static std::string cachePath() {
    if (const char* x = getenv("XDG_CACHE_HOME"); x && *x) return std::string(x) + "/contrail/geo.tsv";
    if (const char* h = getenv("HOME"); h && *h) return std::string(h) + "/.cache/contrail/geo.tsv";
    return "/tmp/contrail-geo.tsv";
}

int main(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) { std::cerr << a << " needs a value\n"; exit(2); }
            return argv[++i];
        };
        if (a == "--demo") o.demo = true;
        else if (a == "--no-geo") o.geo = false;
        else if (a == "--ascii") o.ascii = true;
        else if (a == "--lan") o.show_local = true;
        else if (a == "--interval") o.interval_ms = std::max(20, atoi(next().c_str()));
        else if (a == "--home") {
            std::string v = next();
            if (sscanf(v.c_str(), "%lf,%lf", &o.home_lat, &o.home_lon) != 2 || o.home_lat < -90 || o.home_lat > 90 ||
                o.home_lon < -180 || o.home_lon > 180) {
                std::cerr << "--home expects LAT,LON e.g. --home 51.5,-0.12\n";
                return 2;
            }
            o.have_home = true;
        } else if (a == "-h" || a == "--help") { usage(argv[0]); return 0; }
        else { std::cerr << "unknown option " << a << " (try --help)\n"; return 2; }
    }

    setlocale(LC_ALL, "");
    g_unicode = !o.ascii && strcmp(nl_langinfo(CODESET), "UTF-8") == 0;
    curl_global_init(CURL_GLOBAL_DEFAULT);

    GeoService geo(o.geo && !o.demo, cachePath());
    if (o.have_home) {
        GeoInfo h;
        h.lat = o.home_lat;
        h.lon = o.home_lon;
        geo.setHome(h);
    } else if (o.demo) {
        GeoInfo h;
        h.lat = 37.77; h.lon = -122.42; h.city = "San Francisco"; h.cc = "US"; h.country = "United States";
        geo.setHome(h);
    }
    geo.start();

    std::unique_ptr<Scanner> scanner;
    std::unique_ptr<Demo> demo;
    if (o.demo) demo = std::make_unique<Demo>(geo, 1000);  // simulated churn has its own pace
    else { scanner = std::make_unique<Scanner>(o.interval_ms); scanner->start(); }

    signal(SIGINT, onSignal);
    signal(SIGTERM, onSignal);
    signal(SIGHUP, onSignal);

    initscr();
    cbreak();
    noecho();
    curs_set(0);
    keypad(stdscr, TRUE);
    set_escdelay(25);
    timeout(33);  // ~30 fps; getch doubles as the frame timer
    initColors();

    {
        App app(o, geo);
        Snapshot snap;
        uint64_t seq = 0;
        bool quit = false;
        while (!quit && !g_quit) {
            int ch = getch();
            if (ch != ERR) app.handleKey(ch, quit);
            if (!app.paused()) {
                bool fresh = demo ? demo->tick(snap) : scanner->latest(snap, seq);
                if (fresh) app.merge(snap);
            }
            app.render();
        }
    }

    endwin();
    if (scanner) scanner->stop();
    geo.stop();
    curl_global_cleanup();
    return 0;
}
