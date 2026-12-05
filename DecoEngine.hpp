// DecoEngine.hpp - turns a tiny AI-written "decoration plan" into GD object strings.
// Pure C++ (std only, no Geode includes) so it can be unit-tested outside the game.
//
// WHY THIS EXISTS: the AI never writes objects. It writes a handful of short rules
// ("scatter 200 small blocks in the sky"), and this file expands them locally into
// hundreds or thousands of objects. One ~300-token reply -> a whole decorated level,
// which is what keeps API usage (and cost) tiny.
#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <random>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace deco {

struct LevelInfo {
    int minX = 0;                // blocks
    int maxX = 60;               // blocks
    int topY = 12;               // tallest solid/hazard, blocks
    std::vector<int> secTop;     // per-section highest solid (blocks), -1 = none
    std::vector<int> secBot;     // per-section lowest solid (blocks), -1 = none
    size_t objectCount = 0;
};

struct Settings {
    int maxObjects = 800;                              // hard cap on generated deco objects
    uint32_t seed = 1;                                 // same plan + new seed = new layout (free re-roll)
    int firstChannel = 990;                            // palette slots 0-9 -> channels 990-999
    std::unordered_map<std::string, int> extraObjects; // user palette: name -> object id
};

struct Report {
    std::string objects;   // ready for LevelEditorLayer::createObjectsFromString
    int placed = 0;        // deco objects
    int triggers = 0;      // color triggers
    int badLines = 0;
    bool scaledDown = false;
    std::vector<std::string> notes;
};

namespace detail {

inline std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// Locale-independent number parsing/formatting (some systems use "," as decimal point).
inline bool parseNum(const std::string& s, double& out) {
    size_t i = 0, n = s.size();
    if (n == 0) return false;
    bool neg = false;
    if (s[i] == '+' || s[i] == '-') { neg = (s[i] == '-'); ++i; }
    double v = 0;
    bool digits = false;
    while (i < n && std::isdigit((unsigned char)s[i])) { v = v * 10 + (s[i] - '0'); ++i; digits = true; }
    if (i < n && s[i] == '.') {
        ++i;
        double f = 0.1;
        while (i < n && std::isdigit((unsigned char)s[i])) { v += (s[i] - '0') * f; f *= 0.1; ++i; digits = true; }
    }
    if (!digits || i != n) return false;
    out = neg ? -v : v;
    return std::isfinite(out);
}

inline std::string fmtNum(double v) {
    long long scaled = std::llround(v * 100.0);
    bool neg = scaled < 0;
    if (neg) scaled = -scaled;
    long long whole = scaled / 100, frac = scaled % 100;
    std::string s = neg ? "-" : "";
    s += std::to_string(whole);
    if (frac) {
        s += '.';
        s += (char)('0' + frac / 10);
        if (frac % 10) s += (char)('0' + frac % 10);
    }
    return s;
}

inline bool parseHex(std::string t, int& r, int& g, int& b) {
    if (!t.empty() && t[0] == '#') t.erase(0, 1);
    if (t.size() == 3) t = std::string{t[0], t[0], t[1], t[1], t[2], t[2]};
    if (t.size() != 6) return false;
    for (char c : t) if (!std::isxdigit((unsigned char)c)) return false;
    auto h = [&](int i) { return (int)std::stoi(t.substr(i, 2), nullptr, 16); };
    r = h(0); g = h(2); b = h(4);
    return true;
}

inline bool slotChannel(const std::string& t, int first, int& ch) {
    if (t == "bg") ch = 1000;
    else if (t == "gnd" || t == "ground") ch = 1001;
    else if (t == "line") ch = 1002;
    else if (t == "obj") ch = 1004;
    else if (t.size() == 1 && std::isdigit((unsigned char)t[0])) ch = first + (t[0] - '0');
    else return false;
    return true;
}

inline bool zLayer(const std::string& t, int& z) {
    if (t == "z=b5") z = -5;
    else if (t == "z=b4") z = -3;
    else if (t == "z=b3") z = -1;
    else if (t == "z=b2") z = 1;
    else if (t == "z=b1") z = 3;
    else if (t == "z=t1") z = 5;
    else return false;
    return true;
}

inline bool objectId(const std::string& name, const Settings& S, int& id) {
    auto it = S.extraObjects.find(name);
    if (it != S.extraObjects.end()) { id = it->second; return true; }
    if (name == "blk") id = 1;
    else if (name == "slab") id = 40;
    else if (name == "spk") id = 8;
    else if (name == "sml") id = 39;
    else return false;
    return true;
}

enum class Kind { Col, Scatter, Fill, Line, Wave };

struct Cmd {
    Kind kind = Kind::Scatter;
    int id = 0, channel = 0, z = -3;
    int r = 255, g = 255, b = 255;
    double n = 0, x0 = 0, x1 = 0, y0 = 0, y1 = 0;
    double smin = 1, smax = 1, density = 1, step = 1, amp = 0, period = 8, dur = 0;
    double rot = 0;
    bool randRot = false;
    double expected = 0;
};

inline std::vector<std::string> tokens(std::string line) {
    for (auto& c : line) if (c == ',' || c == '\t' || c == '`' || c == ';') c = ' ';
    std::istringstream in(line);
    std::vector<std::string> t;
    std::string w;
    while (in >> w) t.push_back(w);
    return t;
}

} // namespace detail

// ---- prompt side ----------------------------------------------------------

inline std::string describeLevel(const LevelInfo& L) {
    std::string s = "x " + std::to_string(L.minX) + ".." + std::to_string(L.maxX) +
                    ", tallest solid y=" + std::to_string(L.topY) +
                    ", " + std::to_string(L.objectCount) + " objects. Solid y-range per section: ";
    for (size_t i = 0; i < L.secTop.size(); ++i) {
        if (i) s += ' ';
        s += (L.secTop[i] < 0) ? std::string("-")
                               : std::to_string(L.secBot[i]) + "-" + std::to_string(L.secTop[i]);
    }
    return s;
}

// Static prefix first (providers that cache prompt prefixes bill it cheaper / faster).
inline std::string systemPrompt(const Settings& S) {
    std::string objs = "blk slab spk sml";
    for (auto& kv : S.extraObjects) objs += " " + kv.first;
    return
        "You decorate Geometry Dash levels. Reply with commands only: one per line, no prose, no markdown, max 24 lines.\n"
        "Units are blocks (1 grid square). x=0 is the level start, y=0 is the ground, +y is up.\n"
        "Commands:\n"
        "col <slot> <hex> [x] [dur]  - set a color from x onward (default x=0). slot: bg gnd line or 0-9\n"
        "scatter <obj> <n> <x0> <x1> <y0> <y1> <slot> <smin> <smax> [rot|rand]\n"
        "fill <obj> <x0> <x1> <y0> <y1> <slot> <density 0-1> <scale>\n"
        "line <obj> <x0> <y0> <x1> <y1> <step> <slot> <scale>\n"
        "wave <obj> <x0> <x1> <y> <amp> <period> <step> <slot> <scale>\n"
        "Optional last token z=b5|b4|b3|b2|b1|t1 sets depth (default b4 = behind everything).\n"
        "Objects: " + objs + ". Slots 0-9 are your palette: define each with col before using it.\n"
        "Use col again at later x to shift colors across the level. Scale 0.2-0.5 makes small particles.\n"
        "Cover the whole level length. Keep decoration varied and layered (backdrop, midground, details).";
}

// ---- generation side ------------------------------------------------------

inline Report generate(const std::string& dsl, const LevelInfo& L, const Settings& S) {
    using namespace detail;
    Report rep;

    const double xmin = L.minX - 10.0, xmax = L.maxX + 30.0;
    const double ymax = std::max(L.topY, 12) + 45.0;
    auto cx = [&](double v) { return std::min(std::max(v, xmin), xmax); };
    auto cy = [&](double v) { return std::min(std::max(v, 0.0), ymax); };

    // 1) parse
    std::vector<Cmd> cmds;
    std::istringstream lines(dsl);
    std::string raw;
    while (std::getline(lines, raw)) {
        auto t = tokens(lower(raw));
        if (t.empty()) continue;
        if (t[0] == "-" || t[0] == "*") t.erase(t.begin());
        if (t.empty()) continue;
        const std::string cmdName = t[0];
        if (cmdName.rfind("//", 0) == 0 || cmdName[0] == '#') continue; // comment / markdown heading
        if (cmdName != "col" && cmdName != "scatter" && cmdName != "fill" && cmdName != "line" && cmdName != "wave") {
            if (cmdName.size() > 2 && std::isalpha((unsigned char)cmdName[0])) {
                ++rep.badLines;
                if (rep.notes.size() < 3) rep.notes.push_back("ignored line: " + raw.substr(0, 60));
            }
            continue;
        }
        Cmd c;
        // optional z=
        for (size_t i = 1; i < t.size();) {
            int z;
            if (zLayer(t[i], z)) { c.z = z; t.erase(t.begin() + i); } else ++i;
        }
        auto num = [&](size_t i, double& v) { return i < t.size() && parseNum(t[i], v); };
        bool ok = false;
        if (cmdName == "col" && t.size() >= 3) {
            c.kind = Kind::Col;
            ok = slotChannel(t[1], S.firstChannel, c.channel) && parseHex(t[2], c.r, c.g, c.b);
            c.x0 = 0; c.dur = 0;
            if (ok && t.size() > 3) ok = num(3, c.x0);
            if (ok && t.size() > 4) ok = num(4, c.dur);
        } else if (cmdName == "scatter" && t.size() >= 10) {
            c.kind = Kind::Scatter;
            ok = objectId(t[1], S, c.id) && num(2, c.n) && num(3, c.x0) && num(4, c.x1) && num(5, c.y0) &&
                 num(6, c.y1) && slotChannel(t[7], S.firstChannel, c.channel) && num(8, c.smin) && num(9, c.smax);
            if (ok && t.size() > 10) {
                if (t[10] == "rand") c.randRot = true; else num(10, c.rot);
            }
        } else if (cmdName == "fill" && t.size() >= 9) {
            c.kind = Kind::Fill;
            ok = objectId(t[1], S, c.id) && num(2, c.x0) && num(3, c.x1) && num(4, c.y0) && num(5, c.y1) &&
                 slotChannel(t[6], S.firstChannel, c.channel) && num(7, c.density) && num(8, c.smin);
        } else if (cmdName == "line" && t.size() >= 9) {
            c.kind = Kind::Line;
            ok = objectId(t[1], S, c.id) && num(2, c.x0) && num(3, c.y0) && num(4, c.x1) && num(5, c.y1) &&
                 num(6, c.step) && slotChannel(t[7], S.firstChannel, c.channel) && num(8, c.smin);
        } else if (cmdName == "wave" && t.size() >= 10) {
            c.kind = Kind::Wave;
            ok = objectId(t[1], S, c.id) && num(2, c.x0) && num(3, c.x1) && num(4, c.y0) && num(5, c.amp) &&
                 num(6, c.period) && num(7, c.step) && slotChannel(t[8], S.firstChannel, c.channel) && num(9, c.smin);
        }
        if (!ok) {
            ++rep.badLines;
            if (rep.notes.size() < 3) rep.notes.push_back("bad line: " + raw.substr(0, 60));
            continue;
        }
        // sanitize
        c.smin = std::min(std::max(c.smin, 0.1), 6.0);
        c.smax = std::min(std::max(c.kind == Kind::Scatter ? c.smax : c.smin, 0.1), 6.0);
        if (c.smax < c.smin) std::swap(c.smin, c.smax);
        c.density = std::min(std::max(c.density, 0.0), 1.0);
        c.step = std::max(c.step, 0.25);
        c.amp = std::min(std::max(c.amp, -40.0), 40.0);
        c.period = std::max(c.period, 1.0);
        c.n = std::min(std::max(c.n, 0.0), 5000.0);
        if (c.kind != Kind::Col) {
            if (c.x0 > c.x1) std::swap(c.x0, c.x1);
            if (c.y0 > c.y1 && (c.kind == Kind::Scatter || c.kind == Kind::Fill)) std::swap(c.y0, c.y1);
            c.x0 = cx(c.x0); c.x1 = cx(c.x1); c.y0 = cy(c.y0); c.y1 = cy(c.y1);
        } else {
            c.x0 = cx(c.x0);
            c.dur = std::min(std::max(c.dur, 0.0), 30.0);
        }
        // expected object count (for budget scaling)
        switch (c.kind) {
            case Kind::Scatter: c.expected = c.n; break;
            case Kind::Fill: {
                double cells = (std::floor(c.x1) - std::floor(c.x0) + 1) * (std::floor(c.y1) - std::floor(c.y0) + 1);
                c.expected = cells * c.density; break;
            }
            case Kind::Line:
                c.expected = std::floor(std::hypot(c.x1 - c.x0, c.y1 - c.y0) / c.step) + 1; break;
            case Kind::Wave:
                c.expected = std::floor((c.x1 - c.x0) / c.step) + 1; break;
            case Kind::Col: c.expected = 0; break;
        }
        cmds.push_back(c);
        if (cmds.size() >= 64) break;
    }

    // 2) fit into the object budget by thinning every command equally
    double sum = 0;
    for (auto& c : cmds) sum += c.expected;
    // 0.95 margin: fill() is probabilistic, so leave headroom; emit() below enforces the hard cap.
    double f = (sum > S.maxObjects * 0.95 && sum > 0) ? (double)S.maxObjects * 0.95 / sum : 1.0;
    if (f < 1.0) { rep.scaledDown = true; rep.notes.push_back("thinned to fit the object cap"); }

    // 3) expand
    auto emit = [&](const Cmd& c, double bx, double by, double scale, double rot) {
        if (rep.placed >= S.maxObjects) return; // hard cap
        rep.objects += "1," + std::to_string(c.id) + ",2," + fmtNum(bx * 30.0) + ",3," + fmtNum(by * 30.0) +
                       ",21," + std::to_string(c.channel) + ",24," + std::to_string(c.z);
        if (std::fabs(scale - 1.0) > 0.001) rep.objects += ",32," + fmtNum(scale);
        if (std::fabs(rot) > 0.001) rep.objects += ",6," + fmtNum(rot);
        rep.objects += ",121,1,134,1;"; // no-touch + passable: pure decoration, can't affect gameplay
        ++rep.placed;
    };

    const int trigBase = std::max(L.topY, 12) + 1;
    for (size_t idx = 0; idx < cmds.size(); ++idx) {
        const Cmd& c = cmds[idx];
        std::mt19937 rng(S.seed * 2654435761u + (uint32_t)idx * 7919u);
        auto U = [&](double a, double b) { return a + (b - a) * (double)(rng() - rng.min()) / (double)(rng.max() - rng.min()); };

        switch (c.kind) {
            case Kind::Col: {
                if (rep.triggers >= 64) break;
                int row = rep.triggers % 10;
                rep.objects += "1,899,2," + fmtNum((c.x0 + 0.5) * 30.0) + ",3," + fmtNum((trigBase + row + 0.5) * 30.0) +
                               ",7," + std::to_string(c.r) + ",8," + std::to_string(c.g) + ",9," + std::to_string(c.b) +
                               ",10," + fmtNum(c.dur) + ",23," + std::to_string(c.channel) + ",35,1;";
                ++rep.triggers;
                break;
            }
            case Kind::Scatter: {
                int n = (int)std::floor(c.n * f);
                for (int i = 0; i < n; ++i) {
                    double r = c.randRot ? U(0, 360) : c.rot;
                    emit(c, U(c.x0, c.x1 + 1), U(c.y0, c.y1 + 1), U(c.smin, c.smax), r);
                }
                break;
            }
            case Kind::Fill: {
                double d = c.density * f;
                for (int y = (int)std::floor(c.y0); y <= (int)std::floor(c.y1); ++y)
                    for (int x = (int)std::floor(c.x0); x <= (int)std::floor(c.x1); ++x)
                        if (U(0, 1) < d) emit(c, x + 0.5, y + 0.5, c.smin, 0);
                break;
            }
            case Kind::Line: {
                double len = std::hypot(c.x1 - c.x0, c.y1 - c.y0);
                double step = c.step / f;
                int n = (int)std::floor(len / step) + 1;
                for (int i = 0; i < n; ++i) {
                    double t = (len > 0) ? (i * step) / len : 0;
                    emit(c, c.x0 + (c.x1 - c.x0) * t + 0.5, c.y0 + (c.y1 - c.y0) * t + 0.5, c.smin, 0);
                }
                break;
            }
            case Kind::Wave: {
                double step = c.step / f;
                for (double x = c.x0; x <= c.x1 + 1e-9; x += step)
                    emit(c, x + 0.5, cy(c.y0 + c.amp * std::sin(6.283185307 * (x - c.x0) / c.period)) + 0.5, c.smin, 0);
                break;
            }
        }
    }
    return rep;
}

} // namespace deco
