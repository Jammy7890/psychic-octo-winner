// Feeds the engine realistic AI replies (good, sloppy, truncated, hostile) and checks the outcome the mod's UI relies on:
//   usable   = objectCommands > 0 && placed > 0   -> applied
//   unusable = anything else                       -> rejected, never cached, next model tried
#include "../src/DecoEngine.hpp"
#include <chrono>
#include <cstdio>
#include <random>
#include <set>
#include <algorithm>

struct Sample { const char* name; std::string text; bool usable; };

int main() {
    deco::LevelInfo L; L.minX = 0; L.maxX = 300; L.topY = 12; L.objectCount = 700;
    L.secTop.assign(16, 6); L.secBot.assign(16, 0);
    deco::Settings S; S.seed = 3;
    S.themes["cloud"] = {1001, 1002, 1003}; S.themes["gear"] = {1011, 1012}; S.themes["bush"] = {1021};

    std::vector<Sample> corpus = {
        {"clean script", "col bg 070716\ncol gnd 120a2e\ncol 0 ff2e97\ngrad 3a1470 070716 0 300 0 30 12\nskyline 0 300 4 14 2 4 0\nscatter blk 300 0 300 10 28 0 0.1 0.3 rand\ncluster cloud 10 5 0 300 14 26 5 0 0.4 1 rand\n", true},
        {"prose + fenced + prose", "Sure! Here is a neon city script:\n```\ncol bg 070716\nscatter blk 200 0 300 5 25 0 0.2 0.4\nfill slab 0 300 0 2 0 0.5 0.6\n```\nHope you like it!", true},
        {"numbered list", "1. col bg 070716\n2. col 0 ff2e97\n3. scatter blk 250 0 300 4 24 0 0.2 0.5\n4) fill blk 0 300 0 3 0 0.4 0.5\n", true},
        {"markdown bold + bullets", "- **col** bg #070716\n- **grad** 3a1470 070716 0 300 0 30 10\n* **scatter** blk 200 0 300 4 24 0 0.2 0.5 rand\n", true},
        {"function-call style", "col(bg, 070716)\nscatter(blk, 200, 0, 300, 4, 24, 0, 0.2, 0.5)\nfill(slab, 0, 300, 0, 2, 0, 0.5, 0.6)\n", true},
        {"inline comments", "col bg 070716 // night sky\nscatter blk 200 0 300 4 24 0 0.2 0.5 # stars\nfill slab 0 300 0 2 0 0.5 0.6 // ground trim\n", true},
        {"hex colors as slots", "scatter blk 200 0 300 4 24 #ff2e97 0.2 0.5\nfill slab 0 300 0 2 00e5ff 0.5 0.6\nrect 0 300 0 3 1b1040\n", true},
        {"unknown theme names", "scatter stars 200 0 300 4 24 0 0.2 0.5\nscatter bubbles 100 0 300 4 24 1 0.2 0.5\ncluster mountains 8 6 0 300 3 12 6 2 0.5 1\n", true},
        {"plurals/aliases", "scatter clouds 40 0 300 14 26 0 0.4 1\nscatter spikes 40 0 300 0 3 1 0.4 0.6\nfill squares 0 300 0 2 2 0.3 0.4\nscatter gears 30 0 300 4 20 3 0.3 0.6\n", true},
        {"UPPERCASE", "COL BG 070716\nSCATTER BLK 200 0 300 4 24 0 0.2 0.5 RAND\nFILL SLAB 0 300 0 2 0 0.5 0.6\n", true},
        {"CRLF + tabs + extra spaces", "col  bg   070716\r\nscatter\tblk\t200\t0\t300\t4\t24\t0\t0.2\t0.5\r\n\r\n   fill   slab 0 300 0 2 0 0.5 0.6   \r\n", true},
        {"absurd numbers", "scatter blk 99999999 -5000 99999 -500 99999 0 100 100\nfill blk -9999 99999 -9999 99999 0 5 50\nwave blk 0 300 20 999 0 0 0 9\n", true},
        {"truncated mid-line", "col bg 070716\nscatter blk 200 0 300 4 24 0 0.2 0.5\nfill slab 0 300 0 2 0 0.", true},
        // ---- must be rejected (and so never cached / applied) ----
        {"ONLY col lines (v2 cached this as success)", "col bg 070716\ncol gnd 120a2e\ncol 0 ff2e97\ncol 1 00e5ff\ngrad 3a1470 0707", false},
        {"refusal prose", "I'm sorry, but I can't help with that request.", false},
        {"JSON instead of script", "{\"commands\": [{\"type\": \"scatter\", \"obj\": \"blk\", \"n\": 200}]}", false},
        {"empty", "", false},
        {"only comments/headings", "# Neon city\n// plan below\n## Colors\n", false},
        {"binary junk", std::string("\x01\x02\xff\xfe nan inf 1e999 \x00 scatter", 24), false},
    };

    int fails = 0;
    std::printf("%-44s %5s %6s %5s %5s %6s  %s\n", "sample", "lines", "objcmd", "bad", "fix", "placed", "verdict");
    for (auto& s : corpus) {
        auto r = deco::generate(s.text, L, S);
        bool usable = r.objectCommands > 0 && r.placed > 0;
        bool ok = usable == s.usable;
        if (!ok) ++fails;
        std::printf("%-44s %5d %6d %5d %5d %6d  %s\n", s.name, r.lines, r.objectCommands, r.badLines, r.fixups, r.placed,
                    ok ? (usable ? "applied (expected)" : "rejected (expected)") : "*** WRONG ***");
        if (usable && r.placed > S.maxObjects) { std::puts("*** cap violated"); ++fails; }
    }

    // fuzz: random token soup built from real vocabulary must never crash or exceed the cap
    std::mt19937 rng(12345);
    const char* vocab[] = {"col", "scatter", "cluster", "fill", "line", "wave", "rect", "grad", "skyline", "hills", "blk", "slab", "spk",
                           "sml", "cloud", "gear", "bg", "gnd", "0", "1", "9", "ff00aa", "#123", "0.5", "-3", "300", "9999", "rand", "z=b5", "z=t1", "x", "..", "NaN"};
    int fuzzApplied = 0;
    for (int i = 0; i < 4000; ++i) {
        std::string text;
        int nl = 1 + rng() % 12;
        for (int l = 0; l < nl; ++l) {
            int nt = 1 + rng() % 14;
            for (int k = 0; k < nt; ++k) text += std::string(vocab[rng() % (sizeof vocab / sizeof *vocab)]) + (rng() % 7 ? " " : ", ");
            text += "\n";
        }
        deco::Settings F = S; F.maxObjects = 500 + rng() % 4000; F.seed = rng();
        auto r = deco::generate(text, L, F);
        if (r.placed > F.maxObjects) { std::puts("*** fuzz cap violation"); ++fails; }
        if ((int)std::count(r.objects.begin(), r.objects.end(), ';') != r.placed + r.triggers) { std::puts("*** fuzz count mismatch"); ++fails; }
        fuzzApplied += r.placed > 0;
    }
    std::printf("fuzz: 4000 random scripts, no crash, caps respected (%d produced objects)\n", fuzzApplied);

    // grammar fuzz: syntactically valid random commands with extreme numbers. Invariants must always hold.
    {
        const char* objs[] = {"blk", "slab", "spk", "sml", "cloud", "gear", "bush", "clouds", "star", "weird"};
        const char* slots[] = {"bg", "gnd", "line", "0", "1", "5", "9", "ff00aa", "#0af", "42", "sky"};
        auto num = [&](bool wild) {
            static const char* wildv[] = {"-99999", "99999", "0", "-0.5", "1e3", "0.001", "7", "300", "12.5", "-1"};
            return std::string(wild && rng() % 3 == 0 ? wildv[rng() % 10] : std::to_string((int)(rng() % 400)) + "." + std::to_string(rng() % 10));
        };
        std::set<int> allowed = {1, 8, 39, 40, 1001, 1002, 1003, 1011, 1012, 1021};
        int bad = 0;
        for (int i = 0; i < 3000; ++i) {
            std::string text;
            int nl = 1 + rng() % 25;
            for (int l = 0; l < nl; ++l) {
                std::string o = objs[rng() % 10], sl = slots[rng() % 11];
                switch (rng() % 10) {
                    case 0: text += "col " + sl + " " + (rng() % 2 ? "ff8800" : "12") + " " + num(true) + " " + num(true) + "\n"; break;
                    case 1: text += "scatter " + o + " " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + sl + " " + num(true) + " " + num(true) + (rng() % 2 ? " rand" : "") + "\n"; break;
                    case 2: text += "cluster " + o + " " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + sl + " " + num(true) + " " + num(true) + "\n"; break;
                    case 3: text += "fill " + o + " " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + sl + " " + num(true) + " " + num(true) + "\n"; break;
                    case 4: text += "line " + o + " " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + sl + " " + num(true) + "\n"; break;
                    case 5: text += "wave " + o + " " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + sl + " " + num(true) + "\n"; break;
                    case 6: text += "rect " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + sl + "\n"; break;
                    case 7: text += "grad ff00aa 001133 " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + "\n"; break;
                    case 8: text += "skyline " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + sl + "\n"; break;
                    default: text += "hills " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + num(true) + " " + sl + "\n"; break;
                }
            }
            deco::Settings F = S; F.maxObjects = 200 + rng() % 6000; F.seed = rng(); F.boost = 1 + (rng() % 50) / 10.0;
            auto r = deco::generate(text, L, F);
            if (r.placed > F.maxObjects) { ++bad; std::puts("*** grammar-fuzz cap violation"); }
            if ((int)std::count(r.objects.begin(), r.objects.end(), ';') != r.placed + r.triggers) { ++bad; std::puts("*** grammar-fuzz count mismatch"); }
            if (r.objects.find("nan") != std::string::npos || r.objects.find("inf") != std::string::npos) { ++bad; std::puts("*** grammar-fuzz NaN/inf in output"); }
            if (r.triggers > 160) { ++bad; std::puts("*** grammar-fuzz trigger cap"); }
            // every object id must come from the palette (never a portal, trigger, hazard we didn't intend)
            for (size_t p = 0; (p = r.objects.find(";1,", p)) != std::string::npos; ++p) {
                size_t e = r.objects.find(',', p + 3);
                int id = std::atoi(r.objects.substr(p + 3, e - p - 3).c_str());
                if (id != 899 && !allowed.count(id)) { ++bad; std::printf("*** grammar-fuzz bad id %d\n", id); break; }
            }
            fuzzApplied += r.placed > 0;
        }
        if (bad) ++fails;
        std::printf("grammar fuzz: 3000 random valid scripts, %d invariant violations\n", bad);
    }

    // scale: a big, dense plan on a long level must hit thousands of objects quickly
    deco::LevelInfo big = L; big.maxX = 1500;
    deco::Settings B = S; B.maxObjects = 30000;
    std::string plan =
        "col bg 070716\ngrad 3a1470 070716 0 1500 0 30 20\nskyline 0 1500 4 16 2 4 2\nhills 0 1500 6 2 70 1 4\n"
        "scatter blk 20000 0 1500 8 30 0 0.1 0.3 rand\ncluster cloud 200 12 0 1500 14 26 6 1 0.4 1 rand\nfill slab 0 1500 0 2 3 0.8 0.5\n"
        "fill blk 0 1500 3 15 1 0.15 0.3\nwave slab 0 1500 21 3 40 0.5 1 0.5\n";
    auto t0 = std::chrono::steady_clock::now();
    auto br = deco::generate(plan, big, B);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("scale: %d objects + %d triggers in %.0f ms, string %.1f MB (cap %d)\n", br.placed, br.triggers, ms, br.objects.size() / 1e6, B.maxObjects);
    if (br.placed < 15000 || br.placed > B.maxObjects) { std::puts("*** scale test failed"); ++fails; }

    std::puts(fails ? "CORPUS TESTS FAILED" : "CORPUS TESTS PASSED");
    return fails ? 1 : 0;
}
