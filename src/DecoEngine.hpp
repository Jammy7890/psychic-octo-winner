// DecoEngine.hpp - turns a short AI-written "decoration script" into GD object strings.
// Pure C++ (std only, no Geode includes) so it can be unit-tested outside the game.
//
// The AI never writes objects. It writes ~30 lines of rules and this file expands them locally
// into hundreds or thousands of objects: gradients, silhouettes, clusters, particles, theme decor.
// One reply -> a whole decorated level, which keeps API usage tiny.
#pragma once

#include <algorithm>
#include <cctype>
#include <array>
#include <cmath>
#include <cstdint>
#include <random>
#include <set>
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
    int maxObjects = 5000;       // hard cap on generated deco objects
    int targetObjects = 0;       // 0 = auto (about 16 per block of level length)
    double boost = 1.0;          // "More" button multiplier on non-structural commands
    uint32_t seed = 1;           // same plan + new seed = new layout (free re-roll)
    int firstChannel = 990;      // palette slots 0-9 -> channels 990-999
    std::unordered_map<std::string, int> extraObjects;                 // user palette: name -> id
    std::unordered_map<std::string, std::vector<int>> themes;          // discovered from the game's own library
};

struct Report {
    std::string objects;   // ready for LevelEditorLayer::createObjectsFromString
    int placed = 0;        // deco objects
    int triggers = 0;      // color triggers
    int commands = 0;      // accepted script lines
    int objectCommands = 0; // accepted lines that place objects (everything except col)
    int fixups = 0;        // lenient substitutions (unknown object -> block, hex color as slot, ...)
    int lines = 0;         // non-empty lines in the AI reply
    int badLines = 0;
    bool scaledDown = false;
    bool boosted = false;  // plan was too timid and was scaled up automatically
    bool hitCap = false;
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

// shapes always available + user extras + themes discovered from the game
inline bool resolveObjects(const std::string& name, const Settings& S, std::vector<int>& ids) {
    ids.clear();
    auto ex = S.extraObjects.find(name);
    if (ex != S.extraObjects.end()) { ids.push_back(ex->second); return true; }
    if (name == "blk") ids.push_back(1);
    else if (name == "slab") ids.push_back(40);
    else if (name == "spk") ids.push_back(8);
    else if (name == "sml") ids.push_back(39);
    else {
        auto th = S.themes.find(name);
        if (th == S.themes.end() || th->second.empty()) return false;
        ids = th->second;
    }
    return true;
}

enum class Kind { Col, Scatter, Cluster, Fill, Line, Wave, Rect, Grad, Skyline, Hills };

struct Cmd {
    Kind kind = Kind::Scatter;
    std::vector<int> ids;
    int channel = 0, z = -3, zOrder = 0;
    int r = 255, g = 255, b = 255, r2 = 0, g2 = 0, b2 = 0;
    double n = 0, per = 1, x0 = 0, x1 = 0, y0 = 0, y1 = 0, smin = 1, smax = 1, density = 1, step = 1;
    double amp = 0, period = 8, width = 2, spread = 3, dur = 0, rot = 0, wmin = 2, wmax = 4;
    int steps = 8;
    bool randRot = false;
    bool essential = false;   // structural commands are never thinned or boosted
    double expected = 0;
};

// LLMs decorate their output ("**col** bg #070716", "1. scatter(blk, 5, ...)", "... // sky"): strip all of that.
inline std::vector<std::string> tokens(std::string line) {
    size_t cut = line.find("//");
    if (cut != std::string::npos) line.erase(cut);
    cut = line.find("# ");
    if (cut != std::string::npos) line.erase(cut);
    for (auto& c : line)
        if (c == ',' || c == '\t' || c == '`' || c == ';' || c == '*' || c == '(' || c == ')' || c == '[' || c == ']' ||
            c == '{' || c == '}' || c == '"' || c == '\'' || c == ':' || c == '|' || c == '>')
            c = ' ';
    std::istringstream in(line);
    std::vector<std::string> t;
    std::string w;
    while (in >> w) t.push_back(w);
    // drop list markers: "1." "2)" "-" "*" and a leading "•"
    while (!t.empty() && (t[0] == "-" || t[0] == "•" || (t[0].size() >= 2 && std::isdigit((unsigned char)t[0][0]) &&
                                                          (t[0].back() == '.' || t[0].back() == ')'))))
        t.erase(t.begin());
    return t;
}

inline const std::unordered_map<std::string, std::string>& aliasMap() {
    static const std::unordered_map<std::string, std::string> m = {
        {"block", "blk"}, {"square", "blk"}, {"box", "blk"}, {"cube", "blk"}, {"pixel", "blk"}, {"dot", "blk"},
        {"star", "blk"}, {"particle", "blk"}, {"circle", "blk"}, {"tile", "blk"}, {"spike", "spk"}, {"triangle", "spk"},
        {"thorn", "spk"}, {"smallspike", "sml"}, {"minispike", "sml"}, {"bar", "slab"}, {"plate", "slab"},
        {"stripe", "slab"}, {"half", "slab"}};
    return m;
}

inline const char* kDefaultColors[10] = {"ff4fd8", "00e5ff", "ffd166", "8338ec", "06d6a0",
                                         "ef476f", "118ab2", "f1faee", "adb5bd", "343a40"};

} // namespace detail

// ---- prompt side ----------------------------------------------------------

inline int suggestedBudget(const LevelInfo& L, const Settings& S) {
    int len = std::max(20, L.maxX - L.minX);
    int t = S.targetObjects > 0 ? S.targetObjects : len * 16;
    return std::min(std::max(t, 600), S.maxObjects);
}

inline std::string describeLevel(const LevelInfo& L, const Settings& S) {
    std::string s = "length " + std::to_string(std::max(1, L.maxX - L.minX)) + " blocks (x " + std::to_string(L.minX) +
                    ".." + std::to_string(L.maxX) + "), ground y=0, tallest solid y=" + std::to_string(L.topY) + ", " +
                    std::to_string(L.objectCount) + " existing objects. Solid y-range per equal section: ";
    for (size_t i = 0; i < L.secTop.size(); ++i) {
        if (i) s += ' ';
        s += (L.secTop[i] < 0) ? std::string("-") : std::to_string(L.secBot[i]) + "-" + std::to_string(L.secTop[i]);
    }
    s += ". Object budget: about " + std::to_string(suggestedBudget(L, S)) + ".";
    return s;
}

// "cloud(14) gear(9) ..." biggest themes first (deterministic order)
inline std::string themeList(const Settings& S, size_t maxThemes = 40) {
    std::vector<std::pair<std::string, size_t>> v;
    for (auto& kv : S.themes) v.push_back({kv.first, kv.second.size()});
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
    std::string out;
    for (size_t i = 0; i < v.size() && i < maxThemes; ++i) out += (i ? " " : "") + v[i].first + "(" + std::to_string(v[i].second) + ")";
    return out.empty() ? std::string("(none found; use shapes)") : out;
}

// Static prefix first (providers that cache prompt prefixes bill it cheaper / faster).
inline std::string systemPrompt(const Settings& S) {
    std::string shapes = "blk slab spk sml";
    for (auto& kv : S.extraObjects) shapes += " " + kv.first;
    return
        "You are a Geometry Dash level artist. You design decoration as a short script. Reply with script lines only: "
        "no prose, no markdown, no comments. Write 25-45 lines.\n\n"
        "COORDINATES: units are blocks. x=0 is the level start, y=0 is the ground, +y is up. The camera shows about 11 blocks "
        "above the ground, so put most decoration at y 0..16 (behind the player's path) and a few sky details up to y 28.\n\n"
        "COMMANDS (<slot> is bg gnd line or 0-9; <obj> is a shape or theme; any command may end with z=b5|b4|b3|b2|t1):\n"
        "col <slot> <hex> [x] [dur]            set a color from x onward (default x=0)\n"
        "grad <hexTop> <hexBottom> <x0> <x1> <y0> <y1> <steps 2-24>   smooth vertical gradient (sky, haze)\n"
        "rect <x0> <x1> <y0> <y1> <slot>       one big stretched block\n"
        "hills <x0> <x1> <base> <amp> <period> <width> <slot>      rolling silhouette from the ground up\n"
        "skyline <x0> <x1> <ymin> <ymax> <wmin> <wmax> <slot>      random building silhouettes from the ground up\n"
        "scatter <obj> <n> <x0> <x1> <y0> <y1> <slot> <smin> <smax> [rot|rand]\n"
        "cluster <obj> <groups> <per> <x0> <x1> <y0> <y1> <spread> <slot> <smin> <smax> [rot|rand]   natural clumps\n"
        "fill <obj> <x0> <x1> <y0> <y1> <slot> <density 0-1> <scale>   grid fill (windows, stars, texture)\n"
        "line <obj> <x0> <y0> <x1> <y1> <step> <slot> <scale>\n"
        "wave <obj> <x0> <x1> <y> <amp> <period> <step> <slot> <scale>\n\n"
        "SHAPES: " + shapes + "\n"
        "THEMES (real game decorations; each placement picks a random variant, sizes vary so use scale 0.3-1.2): " + themeList(S) + "\n\n"
        "RECIPE - build in layers and cover the WHOLE level length:\n"
        "1. col bg, col gnd, then define 6-8 palette slots with col.\n"
        "2. Backdrop: grad for the sky, then hills and/or skyline silhouettes for depth.\n"
        "3. Midground: cluster/fill with themes, spread across the level.\n"
        "4. Details: scatter small particles (scale 0.15-0.4), line/wave accents, trim along the ground (y 0-2).\n"
        "5. Shift colors with col at later x (every ~100 blocks) so sections feel different.\n"
        "Use varied scales and rot=rand for natural looks. Spend roughly the object budget you are given.\n\n"
        "EXAMPLE (neon night city, 300 blocks long):\n"
        "col bg 070716\n"
        "col gnd 120a2e\n"
        "col 0 ff2e97\n"
        "col 1 00e5ff\n"
        "col 2 1b1040\n"
        "col 3 ffd166\n"
        "grad 2a0f5c 070716 0 300 0 30 14 z=b5\n"
        "skyline 0 300 4 16 2 4 2\n"
        "fill sml 0 300 0 2 0 0.35 0.7\n"
        "fill blk 0 300 3 14 3 0.05 0.25\n"
        "scatter blk 400 0 300 14 28 1 0.12 0.3 rand\n"
        "wave slab 0 300 20 3 40 1.5 0 0.5\n"
        "col 0 8338ec 150 2\n"
        "col 2 24103f 150 2";
}

// ---- generation side ------------------------------------------------------

inline Report generate(const std::string& dsl, const LevelInfo& L, const Settings& S) {
    using namespace detail;
    Report rep;

    const double xmin = L.minX - 10.0, xmax = L.maxX + 30.0;
    const double ymax = std::max(L.topY, 12) + 45.0;
    auto cx = [&](double v) { return std::min(std::max(v, xmin), xmax); };
    auto cy = [&](double v) { return std::min(std::max(v, 0.0), ymax); };
    auto chunks = [](double len) { return std::max(1, (int)std::ceil(len / 60.0)); };

    // 1) parse
    std::vector<Cmd> cmds;
    // lenient object lookup: exact name > alias > plural > theme prefix > plain block (never drop the whole line)
    auto resolveLoose = [&](const std::string& name, std::vector<int>& ids) {
        double tmp;
        if (parseNum(name, tmp)) return false;            // a number where an object name should be: malformed line
        if (resolveObjects(name, S, ids)) return true;
        auto al = aliasMap().find(name);
        if (al != aliasMap().end() && resolveObjects(al->second, S, ids)) { ++rep.fixups; return true; }
        if (name.size() > 3 && name.back() == 's' && resolveObjects(name.substr(0, name.size() - 1), S, ids)) { ++rep.fixups; return true; }
        if (name.size() >= 3)
            for (auto& kv : S.themes)
                if (kv.first.size() >= 3 && (kv.first.rfind(name, 0) == 0 || name.rfind(kv.first, 0) == 0) && !kv.second.empty()) {
                    ids = kv.second; ++rep.fixups; return true;
                }
        ids = {1};
        ++rep.fixups;
        if (rep.notes.size() < 4) rep.notes.push_back("unknown object '" + name + "' -> block");
        return true;
    };
    // a palette slot, or a bare hex color (becomes its own auto-colored channel 800-899)
    std::unordered_map<std::string, int> hexChannels;
    std::vector<std::array<int, 4>> hexColors; // channel, r, g, b
    int nextHexCh = 800;
    auto slotLoose = [&](const std::string& tok, int& ch) {
        if (slotChannel(tok, S.firstChannel, ch)) return true;
        int r, g, b;
        bool looksHex = (tok.size() == 3 || tok.size() == 6 || (tok.size() >= 4 && tok[0] == '#')) && parseHex(tok, r, g, b);
        if (looksHex) {
            std::string key = std::to_string(r * 65536 + g * 256 + b);
            auto it = hexChannels.find(key);
            if (it == hexChannels.end()) {
                if (nextHexCh > 899) { ch = S.firstChannel; ++rep.fixups; return true; }
                it = hexChannels.emplace(key, nextHexCh++).first;
                hexColors.push_back({it->second, r, g, b});
            }
            ch = it->second;
            ++rep.fixups;
            return true;
        }
        double v = 0;
        ch = S.firstChannel + (parseNum(tok, v) ? ((int)std::fabs(v)) % 10 : 0);
        ++rep.fixups;
        return true;
    };
    std::istringstream lines(dsl);
    std::string raw;
    while (std::getline(lines, raw)) {
        auto t = tokens(lower(raw));
        if (t.empty()) continue;
        ++rep.lines;
        const std::string name = t[0];
        if (name.rfind("//", 0) == 0 || name[0] == '#') continue; // comment / markdown heading
        static const std::set<std::string> known = {"col", "scatter", "cluster", "fill", "line", "wave", "rect", "grad", "skyline", "hills"};
        if (!known.count(name)) {
            if (name.size() > 2 && std::isalpha((unsigned char)name[0])) {
                ++rep.badLines;
                if (rep.notes.size() < 3) rep.notes.push_back("ignored line: " + raw.substr(0, 60));
            }
            continue;
        }
        Cmd c;
        bool zSet = false;
        for (size_t i = 1; i < t.size();) {
            int z;
            if (zLayer(t[i], z)) { c.z = z; zSet = true; t.erase(t.begin() + i); } else ++i;
        }
        auto num = [&](size_t i, double& v) { return i < t.size() && parseNum(t[i], v); };
        auto rotArg = [&](size_t i) { if (i < t.size()) { if (t[i] == "rand") c.randRot = true; else num(i, c.rot); } };
        bool ok = false;
        if (name == "col" && t.size() >= 3) {
            c.kind = Kind::Col;
            ok = slotChannel(t[1], S.firstChannel, c.channel) && parseHex(t[2], c.r, c.g, c.b);
            c.x0 = 0;
            if (ok && t.size() > 3) ok = num(3, c.x0);
            if (ok && t.size() > 4) ok = num(4, c.dur);
        } else if (name == "scatter" && t.size() >= 10) {
            c.kind = Kind::Scatter;
            ok = resolveLoose(t[1], c.ids) && num(2, c.n) && num(3, c.x0) && num(4, c.x1) && num(5, c.y0) && num(6, c.y1) &&
                 slotLoose(t[7], c.channel) && num(8, c.smin) && num(9, c.smax);
            rotArg(10);
        } else if (name == "cluster" && t.size() >= 12) {
            c.kind = Kind::Cluster;
            ok = resolveLoose(t[1], c.ids) && num(2, c.n) && num(3, c.per) && num(4, c.x0) && num(5, c.x1) && num(6, c.y0) &&
                 num(7, c.y1) && num(8, c.spread) && slotLoose(t[9], c.channel) && num(10, c.smin) && num(11, c.smax);
            rotArg(12);
        } else if (name == "fill" && t.size() >= 9) {
            c.kind = Kind::Fill;
            ok = resolveLoose(t[1], c.ids) && num(2, c.x0) && num(3, c.x1) && num(4, c.y0) && num(5, c.y1) &&
                 slotLoose(t[6], c.channel) && num(7, c.density) && num(8, c.smin);
        } else if (name == "line" && t.size() >= 9) {
            c.kind = Kind::Line;
            ok = resolveLoose(t[1], c.ids) && num(2, c.x0) && num(3, c.y0) && num(4, c.x1) && num(5, c.y1) && num(6, c.step) &&
                 slotLoose(t[7], c.channel) && num(8, c.smin);
        } else if (name == "wave" && t.size() >= 10) {
            c.kind = Kind::Wave;
            ok = resolveLoose(t[1], c.ids) && num(2, c.x0) && num(3, c.x1) && num(4, c.y0) && num(5, c.amp) && num(6, c.period) &&
                 num(7, c.step) && slotLoose(t[8], c.channel) && num(9, c.smin);
        } else if (name == "rect" && t.size() >= 6) {
            c.kind = Kind::Rect; c.essential = true; c.ids = {1};
            ok = num(1, c.x0) && num(2, c.x1) && num(3, c.y0) && num(4, c.y1) && slotLoose(t[5], c.channel);
            if (!zSet) { c.z = -5; c.zOrder = -10; }
        } else if (name == "grad" && t.size() >= 8) {
            c.kind = Kind::Grad; c.essential = true; c.ids = {1};
            double st = 8;
            ok = parseHex(t[1], c.r, c.g, c.b) && parseHex(t[2], c.r2, c.g2, c.b2) && num(3, c.x0) && num(4, c.x1) && num(5, c.y0) &&
                 num(6, c.y1) && num(7, st);
            c.steps = (int)std::min(std::max(st, 2.0), 24.0);
            if (!zSet) { c.z = -5; c.zOrder = -10; }
        } else if (name == "skyline" && t.size() >= 8) {
            c.kind = Kind::Skyline; c.essential = true; c.ids = {1};
            ok = num(1, c.x0) && num(2, c.x1) && num(3, c.y0) && num(4, c.y1) && num(5, c.wmin) && num(6, c.wmax) &&
                 slotLoose(t[7], c.channel);
            if (!zSet) { c.z = -3; c.zOrder = -5; }
        } else if (name == "hills" && t.size() >= 8) {
            c.kind = Kind::Hills; c.essential = true; c.ids = {1};
            ok = num(1, c.x0) && num(2, c.x1) && num(3, c.y0) && num(4, c.amp) && num(5, c.period) && num(6, c.width) &&
                 slotLoose(t[7], c.channel);
            if (!zSet) { c.z = -3; c.zOrder = -5; }
        }
        if (!ok) {
            ++rep.badLines;
            if (rep.notes.size() < 3) rep.notes.push_back("bad line: " + raw.substr(0, 60));
            continue;
        }
        // sanitize
        c.smin = std::min(std::max(c.smin, 0.1), 6.0);
        c.smax = std::min(std::max((c.kind == Kind::Scatter || c.kind == Kind::Cluster) ? c.smax : c.smin, 0.1), 6.0);
        if (c.smax < c.smin) std::swap(c.smin, c.smax);
        c.density = std::min(std::max(c.density, 0.0), 1.0);
        c.step = std::max(c.step, 0.25);
        c.amp = std::min(std::max(c.amp, -40.0), 40.0);
        c.period = std::max(c.period, 1.0);
        c.width = std::min(std::max(c.width, 0.5), 6.0);
        c.spread = std::min(std::max(c.spread, 0.5), 20.0);
        c.n = std::min(std::max(c.n, 0.0), 20000.0);
        c.per = std::min(std::max(c.per, 1.0), 60.0);
        c.wmin = std::min(std::max(c.wmin, 0.5), 20.0);
        c.wmax = std::min(std::max(c.wmax, c.wmin), 40.0);
        if (c.kind == Kind::Col) {
            c.x0 = cx(c.x0);
            c.dur = std::min(std::max(c.dur, 0.0), 30.0);
        } else {
            if (c.x0 > c.x1) std::swap(c.x0, c.x1);
            if (c.y0 > c.y1 && c.kind != Kind::Line && c.kind != Kind::Wave && c.kind != Kind::Hills) std::swap(c.y0, c.y1);
            c.x0 = cx(c.x0); c.x1 = cx(c.x1); c.y0 = cy(c.y0); c.y1 = cy(c.y1);
        }
        if (c.kind == Kind::Skyline) { c.wmin = std::max(c.wmin, 1.0); }
        // expected object count
        switch (c.kind) {
            case Kind::Scatter: c.expected = c.n; break;
            case Kind::Cluster: c.expected = c.n * c.per; break;
            case Kind::Fill: c.expected = (std::floor(c.x1) - std::floor(c.x0) + 1) * (std::floor(c.y1) - std::floor(c.y0) + 1) * c.density; break;
            case Kind::Line: c.expected = std::floor(std::hypot(c.x1 - c.x0, c.y1 - c.y0) / c.step) + 1; break;
            case Kind::Wave: c.expected = std::floor((c.x1 - c.x0) / c.step) + 1; break;
            case Kind::Rect: c.expected = chunks(c.x1 - c.x0) * chunks(c.y1 - c.y0); break;
            case Kind::Grad: c.expected = c.steps * chunks(c.x1 - c.x0); break;
            case Kind::Skyline: c.expected = (c.x1 - c.x0) / ((c.wmin + c.wmax) / 2) + 1; break;
            case Kind::Hills: c.expected = (c.x1 - c.x0) / c.width + 1; break;
            case Kind::Col: c.expected = 0; break;
        }
        cmds.push_back(c);
        ++rep.commands;
        if (c.kind != Kind::Col) ++rep.objectCommands;
        if (cmds.size() >= 120) break;
    }

    // 2) decide how much to scale the free-form commands (structural ones are never thinned)
    double ess = 0, freeSum = 0;
    for (auto& c : cmds) (c.essential ? ess : freeSum) += c.expected;
    const double boost = std::min(std::max(S.boost, 1.0), 12.0);
    const double target = suggestedBudget(L, S);
    const double avail = std::max(0.0, (double)S.maxObjects - ess);
    double f = boost;
    if (freeSum > 0) {
        double want = std::max(0.0, target - ess);
        if (freeSum * f < want * 0.6) { // timid plan: scale it up so the level doesn't look empty
            f = std::min(f * 8.0, want * 0.85 / freeSum);
            f = std::max(f, boost);
            if (f > 1.05) rep.boosted = true;
        }
        if (freeSum * f > avail * 0.95) { // too big: thin evenly to fit the cap
            f = avail * 0.95 / freeSum;
            rep.scaledDown = true;
        }
    }
    if (rep.scaledDown) rep.notes.push_back("thinned to fit the object cap");

    // 3) expand: structural commands first so the hard cap never starves them
    std::set<int> usedCh, definedCh;
    int nextGrad = 900, trigRow = 0;
    const int trigBase = std::max(L.topY, 12) + 1;
    auto colorTrigger = [&](double xb, int ch, int r, int g, int b, double dur) {
        if (rep.triggers >= 160) return;
        rep.objects += "1,899,2," + fmtNum((xb + 0.5) * 30.0) + ",3," + fmtNum((trigBase + (trigRow++ % 12) + 0.5) * 30.0) +
                       ",7," + std::to_string(r) + ",8," + std::to_string(g) + ",9," + std::to_string(b) +
                       ",10," + fmtNum(dur) + ",23," + std::to_string(ch) + ",35,1;";
        ++rep.triggers;
        if (xb <= L.minX + 5) definedCh.insert(ch);
    };
    auto emit = [&](int id, double bx, double by, int ch, double sx, double sy, double rot, int z, int zo) {
        if (rep.placed >= S.maxObjects) { rep.hitCap = true; return; }
        rep.objects += "1," + std::to_string(id) + ",2," + fmtNum(bx * 30.0) + ",3," + fmtNum(by * 30.0) + ",21," + std::to_string(ch) +
                       ",22," + std::to_string(ch) + ",24," + std::to_string(z);
        if (zo) rep.objects += ",25," + std::to_string(zo);
        if (std::fabs(sx - sy) < 0.001) { if (std::fabs(sx - 1.0) > 0.001) rep.objects += ",32," + fmtNum(sx); }
        else rep.objects += ",128," + fmtNum(sx) + ",129," + fmtNum(sy);
        if (std::fabs(rot) > 0.001) rep.objects += ",6," + fmtNum(rot);
        rep.objects += ",121,1,134,1;"; // no-touch + passable: pure decoration, can't affect gameplay
        if (ch >= 800 && ch <= 999) usedCh.insert(ch);
        ++rep.placed;
    };
    // one stretched block covering [x0,x1] x [y0,y1] (in blocks), tiled so each piece stays <= 60 blocks
    auto emitRect = [&](double x0, double x1, double y0, double y1, int ch, int z, int zo) {
        double w = std::max(0.2, x1 - x0), h = std::max(0.2, y1 - y0);
        int nx = chunks(w), ny = chunks(h);
        for (int iy = 0; iy < ny; ++iy)
            for (int ix = 0; ix < nx; ++ix) {
                double cw = w / nx, chh = h / ny;
                emit(1, x0 + cw * (ix + 0.5), y0 + chh * (iy + 0.5), ch, cw, chh, 0, z, zo);
            }
    };

    for (auto& hc : hexColors) colorTrigger(L.minX, hc[0], hc[1], hc[2], hc[3], 0);
    for (int pass = 0; pass < 2; ++pass) {
        for (size_t idx = 0; idx < cmds.size(); ++idx) {
            const Cmd& c = cmds[idx];
            if ((pass == 0) != (c.essential || c.kind == Kind::Col)) continue;
            std::mt19937 rng(S.seed * 2654435761u + (uint32_t)idx * 7919u);
            auto U = [&](double a, double b) { return a + (b - a) * (double)(rng() - rng.min()) / (double)(rng.max() - rng.min()); };
            auto pick = [&]() { return c.ids[rng() % c.ids.size()]; };
            switch (c.kind) {
                case Kind::Col:
                    colorTrigger(c.x0, c.channel, c.r, c.g, c.b, c.dur);
                    break;
                case Kind::Rect:
                    emitRect(c.x0, c.x1, c.y0, c.y1, c.channel, c.z, c.zOrder);
                    break;
                case Kind::Grad: {
                    double h = (c.y1 - c.y0) / c.steps;
                    for (int i = 0; i < c.steps && nextGrad <= 989; ++i) {
                        double t = c.steps > 1 ? (double)i / (c.steps - 1) : 0;
                        int ch = nextGrad++;
                        colorTrigger(0, ch, (int)std::lround(c.r2 + (c.r - c.r2) * t), (int)std::lround(c.g2 + (c.g - c.g2) * t),
                                     (int)std::lround(c.b2 + (c.b - c.b2) * t), 0);
                        usedCh.insert(ch);
                        emitRect(c.x0, c.x1, c.y0 + i * h, c.y0 + (i + 1) * h + 0.06, ch, c.z, c.zOrder);
                    }
                    break;
                }
                case Kind::Skyline: {
                    double x = c.x0;
                    while (x < c.x1) {
                        double w = U(c.wmin, c.wmax), hgt = std::max(1.0, U(c.y0, c.y1));
                        emitRect(x, x + w + 0.05, 0, hgt, c.channel, c.z, c.zOrder);
                        x += w;
                    }
                    break;
                }
                case Kind::Hills:
                    for (double x = c.x0; x <= c.x1 + 1e-9; x += c.width) {
                        double hgt = std::max(0.6, c.y0 + c.amp * std::sin(6.283185307 * (x - c.x0) / c.period));
                        emitRect(x, x + c.width + 0.05, 0, hgt, c.channel, c.z, c.zOrder);
                    }
                    break;
                case Kind::Scatter: {
                    int n = (int)std::floor(c.n * f);
                    for (int i = 0; i < n; ++i) {
                        double sc = U(c.smin, c.smax), r = c.randRot ? U(0, 360) : c.rot;
                        emit(pick(), U(c.x0, c.x1 + 1), U(c.y0, c.y1 + 1), c.channel, sc, sc, r, c.z, c.zOrder);
                    }
                    break;
                }
                case Kind::Cluster: {
                    int groups = (int)std::floor(c.n * f);
                    for (int g = 0; g < groups; ++g) {
                        double gx = U(c.x0, c.x1 + 1), gy = U(c.y0, c.y1 + 1);
                        for (int k = 0; k < (int)c.per; ++k) {
                            double sc = U(c.smin, c.smax), r = c.randRot ? U(0, 360) : c.rot;
                            emit(pick(), cx(gx + U(-c.spread, c.spread)), cy(gy + U(-c.spread * 0.6, c.spread * 0.6)), c.channel, sc, sc, r,
                                 c.z, c.zOrder);
                        }
                    }
                    break;
                }
                case Kind::Fill: {
                    double d = std::min(1.0, c.density * f);
                    for (int y = (int)std::floor(c.y0); y <= (int)std::floor(c.y1); ++y)
                        for (int x = (int)std::floor(c.x0); x <= (int)std::floor(c.x1); ++x)
                            if (U(0, 1) < d) emit(pick(), x + 0.5, y + 0.5, c.channel, c.smin, c.smin, 0, c.z, c.zOrder);
                    break;
                }
                case Kind::Line: {
                    double len = std::hypot(c.x1 - c.x0, c.y1 - c.y0), step = std::max(0.25, c.step / f);
                    int n = (int)std::floor(len / step) + 1;
                    for (int i = 0; i < n; ++i) {
                        double t = len > 0 ? (i * step) / len : 0;
                        emit(pick(), c.x0 + (c.x1 - c.x0) * t + 0.5, c.y0 + (c.y1 - c.y0) * t + 0.5, c.channel, c.smin, c.smin, 0, c.z,
                             c.zOrder);
                    }
                    break;
                }
                case Kind::Wave: {
                    double step = std::max(0.25, c.step / f);
                    for (double x = c.x0; x <= c.x1 + 1e-9; x += step)
                        emit(pick(), x + 0.5, cy(c.y0 + c.amp * std::sin(6.283185307 * (x - c.x0) / c.period)) + 0.5, c.channel, c.smin,
                             c.smin, 0, c.z, c.zOrder);
                    break;
                }
                default: break;
            }
        }
    }
    // a palette slot the AI used but never defined near the start would render default white: give it a nice color
    for (int ch : usedCh) {
        if (!definedCh.count(ch) && ch >= S.firstChannel && ch < S.firstChannel + 10) {
            int r = 255, g = 255, b = 255;
            parseHex(kDefaultColors[ch - S.firstChannel], r, g, b);
            colorTrigger(L.minX, ch, r, g, b, 0);
        }
    }
    return rep;
}

} // namespace deco
