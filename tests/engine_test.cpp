#include "../src/DecoEngine.hpp"
#include "../src/Util.hpp"
#include <cassert>
#include <cstdio>
static int cnt(const std::string& s, const std::string& needle) { int n = 0; for (size_t p = 0; (p = s.find(needle, p)) != std::string::npos; p += needle.size()) ++n; return n; }

int main() {
    deco::LevelInfo L; L.minX = 0; L.maxX = 400; L.topY = 14; L.objectCount = 1234;
    L.secTop = {5, 9, 14, -1, 3, 8, 8, 6}; L.secBot = {0, 0, 2, -1, 0, 0, 1, 0};
    deco::Settings S; S.seed = 42; S.maxObjects = 2500;
    S.extraObjects["tree"] = 1011;
    S.themes["cloud"] = {901, 902, 903};      // fake ids, just to test resolution
    S.themes["gear"] = {911};

    const std::string plan =
        "```\n"
        "col bg 0b0620\n"
        "col 0 ff4fd8\n"
        "col 1, 00e5ff, 0, 0\n"
        "COL 0 ffaa00 200 2.5\n"
        "grad 2a0f5c 070716 0 400 0 30 14 z=b5\n"
        "rect 0 400 0 3 3\n"
        "hills 0 400 6 3 60 2 2\n"
        "skyline 0 400 4 14 2 5 4\n"
        "scatter blk 150 0 400 18 40 0 0.2 0.5 rand\n"
        "cluster cloud 12 6 0 400 14 26 5 5 0.4 1.1 rand\n"
        "fill slab 0 400 16 20 1 0.3 0.5 z=b5\n"
        "line spk 0 3 400 3 1 0 0.5\n"
        "wave gear 0 400 20 3 24 2 1 0.4\n"
        "scatter tree 20 0 400 0 6 0 1 1.5\n"
        "this line is prose and should be ignored\n"
        "scatter portal 5 0 10 0 10 0 1 1\n"
        "```\n";
    auto r = deco::generate(plan, L, S);
    std::printf("placed=%d triggers=%d cmds=%d bad=%d boosted=%d scaled=%d cap=%d len=%zu\n", r.placed, r.triggers, r.commands,
                r.badLines, r.boosted, r.scaledDown, r.hitCap, r.objects.size());
    for (auto& n : r.notes) std::printf("  note: %s\n", n.c_str());
    std::fflush(stdout);

    // every object/trigger terminated, counts agree
    assert(cnt(r.objects, ";") == r.placed + r.triggers);
    assert(r.badLines == 1 && r.commands == 15);           // prose rejected; unknown 'portal' falls back to a plain block
    assert(r.placed <= S.maxObjects);
    // gradient: 14 strips, each with its own color trigger; 400 wide -> 7 tiles per strip
    assert(cnt(r.objects, ",23,9") >= 14);
    assert(r.objects.find(",128,") != std::string::npos && r.objects.find(",129,") != std::string::npos); // stretched blocks
    // safety flags on every placed object
    assert(cnt(r.objects, ",121,1,134,1;") == r.placed);
    // base AND detail channel are both set
    assert(cnt(r.objects, ",21,") >= r.placed && cnt(r.objects, ",22,") >= r.placed);
    // themes + extras resolve to real ids; unknown object never emitted
    assert(r.objects.find("1,901,") != std::string::npos || r.objects.find("1,902,") != std::string::npos || r.objects.find("1,903,") != std::string::npos);
    assert(r.objects.find("1,911,") != std::string::npos);
    assert(r.objects.find("1,1011,") != std::string::npos);
    assert(r.objects.find("1,12,") == std::string::npos && r.objects.find("1,13,") == std::string::npos);   // never a portal id
    // z-layers / z-order: sky gradient at the back
    assert(r.objects.find(",24,-5,25,-10") != std::string::npos);
    // palette slots used but not defined near the start get auto colors (slot 5 used by cluster, slot 3/4 by rect/skyline)
    assert(cnt(r.objects, "1,899,") == r.triggers);
    assert(r.triggers >= 4 + 14 + 3);                      // 4 col + 14 grad + auto-colored slots 3,4,5 (+slot 2)
    std::printf("%s\n", r.objects.substr(0, 300).c_str());

    // determinism, re-roll
    auto r2 = deco::generate(plan, L, S); assert(r2.objects == r.objects);
    S.seed = 43; auto r3 = deco::generate(plan, L, S); assert(r3.objects != r.objects);

    // a timid plan gets scaled up so the level isn't empty
    deco::Settings S2; S2.seed = 7;
    auto t = deco::generate("col bg 000000\nscatter blk 20 0 400 4 20 0 0.2 0.4\n", L, S2);
    std::printf("timid plan: placed=%d boosted=%d (budget %d)\n", t.placed, t.boosted, deco::suggestedBudget(L, S2));
    assert(t.boosted && t.placed >= 60 && t.placed <= 20 * 8 + 1);   // up to 8x of 20

    // "More" button
    auto u = deco::generate("scatter blk 100 0 400 4 20 0 0.2 0.4\n", L, S2);
    S2.boost = 1.6;
    auto m = deco::generate("scatter blk 100 0 400 4 20 0 0.2 0.4\n", L, S2);
    std::printf("More button: %d -> %d objects\n", u.placed, m.placed);
    assert(m.placed > u.placed && m.placed <= S2.maxObjects);

    // hard cap + even thinning
    deco::Settings S3; S3.maxObjects = 200; S3.seed = 1;
    auto c = deco::generate("scatter blk 5000 0 400 0 40 0 0.3 0.6\nfill blk 0 400 0 40 0 1 1\nhills 0 400 6 3 60 2 2\n", L, S3);
    std::printf("capped: placed=%d scaled=%d\n", c.placed, c.scaledDown);
    assert(c.scaledDown && c.placed <= 200);
    // structural commands survive the cap (hills = 201 strips here but cap=200 -> exactly capped, not starved by scatter)
    assert(cnt(c.objects, ",128,") >= 150);

    // garbage / hostile input
    deco::Settings S4;
    assert(deco::generate("", L, S4).placed == 0);
    assert(deco::generate("\x01\x02 nan inf 1e999 scatter blk x y z\n\n", L, S4).placed == 0);
    auto h = deco::generate("scatter blk 10 -99999 99999 -99999 99999 0 99 99", L, S4);
    assert(h.placed >= 10 || h.boosted);
    auto many = std::string(); for (int i = 0; i < 200; ++i) many += "col 0 ffffff " + std::to_string(i) + "\n";
    assert(deco::generate(many, L, S4).triggers <= 160);
    auto bigGrad = deco::generate("grad ffffff 000000 0 400 0 400 24\ngrad ffffff 000000 0 400 0 400 24\ngrad ffffff 000000 0 400 0 400 24\ngrad ffffff 000000 0 400 0 400 24\ngrad ffffff 000000 0 400 0 400 24\n", L, S4);
    assert(bigGrad.triggers <= 160);

    // prompt/summary
    auto sp = deco::systemPrompt(S);
    assert(sp.find("cloud(3)") != std::string::npos && sp.find("tree") != std::string::npos && sp.find("grad <hexTop>") != std::string::npos);
    std::printf("PROMPT chars=%zu  SUMMARY: %s\n", sp.size(), deco::describeLevel(L, S).c_str());

    // util additions
    std::string th;
    assert(util::themeFromFrame("d_cloud_01_001.png", th) && th == "cloud");
    assert(util::themeFromFrame("d_01_001.png", th) && th == "misc");
    assert(util::themeFromFrame("d_CogWheel_02_001.png", th) && th == "cogwheel");
    assert(!util::themeFromFrame("block001_01_001.png", th) && !util::themeFromFrame(nullptr, th) && !util::themeFromFrame("d", th));
    auto ms = util::splitModels(" a , b;c ,, d, e");
    assert(ms.size() == 4 && ms[0] == "a" && ms[3] == "d");
    std::puts("ENGINE TESTS PASSED");
}
