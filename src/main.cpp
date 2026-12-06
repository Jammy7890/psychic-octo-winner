// AI Decorator - Geode glue: editor button, popup, HTTP, budget, cache, undo.
// Target: Geode v6 / GD 2.2091 (also written to stay close to the v5 API).
// All "thinking" lives in DecoEngine.hpp / Util.hpp, which are unit-tested outside the game.

#include <Geode/Geode.hpp>
#include <Geode/modify/EditorPauseLayer.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/web.hpp>

#include <chrono>
#include <random>
#include <unordered_set>

#include "DecoEngine.hpp"
#include "Util.hpp"

using namespace geode::prelude;

namespace {

// ---- last batch (for Undo / Re-roll) --------------------------------------
Ref<CCArray> g_lastBatch;
LevelEditorLayer* g_lastLayer = nullptr; // compared only, never dereferenced

// ---- settings ---------------------------------------------------------------
// The game's own decoration library, grouped by theme ("cloud", "gear", ...). Discovered at runtime from the
// sprite names ("d_cloud_01_001.png"), so no object IDs are hard-coded and it adapts to any game version.
std::unordered_map<std::string, std::vector<int>> const& discoverThemes() {
    static std::unordered_map<std::string, std::vector<int>> themes;
    static bool done = false;
    if (done) return themes;
    done = true;
    auto tb = ObjectToolbox::sharedState();
    if (!tb) return themes;
    for (int id = 1; id < 6000; ++id) {
        char const* frame = tb->intKeyToFrame(id);
        std::string theme;
        if (util::themeFromFrame(frame, theme)) themes[theme].push_back(id);
    }
    return themes;
}

deco::Settings engineSettings() {
    auto mod = Mod::get();
    deco::Settings s;
    s.maxObjects = (int)mod->getSettingValue<int64_t>("max-objects");
    s.extraObjects = util::parseExtras(mod->getSettingValue<std::string>("extra-objects"));
    s.themes = discoverThemes();
    s.seed = std::random_device{}();
    return s;
}

// ---- daily budget (hosted providers only; a local model is unlimited) --------
int64_t today() {
    using namespace std::chrono;
    return duration_cast<hours>(system_clock::now().time_since_epoch()).count() / 24;
}
int64_t usedToday() {
    auto mod = Mod::get();
    if (mod->getSavedValue<int64_t>("usage-day", 0) != today()) return 0;
    return mod->getSavedValue<int64_t>("usage-count", 0);
}
void spendOne() {
    auto mod = Mod::get();
    int64_t used = usedToday();
    mod->setSavedValue<int64_t>("usage-day", today());
    mod->setSavedValue<int64_t>("usage-count", used + 1);
}

// ---- plan cache: identical request = free ----------------------------------------
std::string cacheId(std::string const& s) { return std::to_string(std::hash<std::string>{}(s)); }

std::string cacheGet(std::string const& id) {
    return Mod::get()->getSavedValue<std::string>("plan2-" + id, std::string());
}
void cachePut(std::string const& id, std::string const& plan) {
    auto mod = Mod::get();
    std::vector<std::string> keys;
    std::string idx = mod->getSavedValue<std::string>("plan2-index", std::string()), cur;
    for (char c : idx + ",") {
        if (c == ',') { if (!cur.empty() && cur != id) keys.push_back(cur); cur.clear(); }
        else cur += c;
    }
    keys.push_back(id);
    while (keys.size() > 40) { // keep only the 40 newest plans
        mod->setSavedValue<std::string>("plan2-" + keys.front(), std::string());
        keys.erase(keys.begin());
    }
    std::string out;
    for (auto& k : keys) out += k + ",";
    mod->setSavedValue<std::string>("plan2-" + id, plan);
    mod->setSavedValue<std::string>("plan2-index", out);
}

// ---- read the open level into a compact summary --------------------------------------
deco::LevelInfo gatherLevel(LevelEditorLayer* lel, CCArray* exclude = nullptr) {
    std::unordered_set<GameObject*> skip;
    if (exclude) for (auto o : CCArrayExt<GameObject*>(exclude)) skip.insert(o);
    struct P { float x, y; bool solid; };
    std::vector<P> pts;
    if (lel && lel->m_objects) {
        for (auto obj : CCArrayExt<GameObject*>(lel->m_objects)) {
            if (skip.count(obj)) continue;
            auto t = obj->m_objectType;
            pts.push_back({obj->getPositionX(), obj->getPositionY(),
                           t == GameObjectType::Solid || t == GameObjectType::Hazard});
        }
    }
    deco::LevelInfo info;
    info.objectCount = pts.size();
    if (pts.empty()) return info;

    float minX = 1e9f, maxX = -1e9f;
    for (auto& p : pts) { minX = std::min(minX, p.x); maxX = std::max(maxX, p.x); }
    info.minX = std::max(0, (int)std::floor(minX / 30.f));
    info.maxX = std::max(info.minX + 20, (int)std::floor(maxX / 30.f));

    constexpr int kSections = 16;
    info.secTop.assign(kSections, -1);
    info.secBot.assign(kSections, -1);
    int top = 0;
    float span = std::max(1.f, (float)(info.maxX - info.minX + 1));
    for (auto& p : pts) {
        if (!p.solid) continue;
        int by = (int)std::floor(p.y / 30.f);
        int sec = std::clamp((int)(((p.x / 30.f) - info.minX) / span * kSections), 0, kSections - 1);
        info.secTop[sec] = std::max(info.secTop[sec], by);
        info.secBot[sec] = (info.secBot[sec] < 0) ? by : std::min(info.secBot[sec], by);
        top = std::max(top, by);
    }
    info.topY = std::max(top, 1);
    return info;
}

// ---- the popup --------------------------------------------------------------------------
class DecoratePopup : public Popup {
public:
    static DecoratePopup* create(LevelEditorLayer* lel) {
        auto ret = new DecoratePopup();
        if (ret->init(lel)) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

protected:
    // everything needed to (re)send a request, possibly to a fallback model
    struct Pending {
        std::string url, key, system, user, cacheId, effort;
        int maxTokens = 4000, truncRetries = 0;
        double temperature = 0.8;
        std::vector<std::string> models;
        size_t idx = 0;
        bool useEffort = true;
    };

    LevelEditorLayer* m_lel = nullptr;
    TextInput* m_input = nullptr;
    CCLabelBMFont* m_status = nullptr;
    CCLabelBMFont* m_info = nullptr;
    async::TaskHolder<web::WebResponse> m_task; // destroyed with the popup => cancels a pending request
    Pending m_pending;
    std::string m_lastPlan, m_lastReply, m_meta;
    double m_boost = 1.0;
    bool m_busy = false;

    bool init(LevelEditorLayer* lel) {
        if (!Popup::init(470.f, 250.f)) return false;
        m_lel = lel;
        this->setTitle("AI Decorator");
        auto size = m_mainLayer->getContentSize();

        m_input = TextInput::create(430.f, "e.g. neon cyberpunk city at night, rain, glowing signs", "chatFont.fnt");
        m_input->setMaxCharCount(240);
        m_input->setPosition({size.width / 2, size.height - 70.f});
        m_mainLayer->addChild(m_input);

        m_status = CCLabelBMFont::create("Describe the look you want, then press Decorate.", "chatFont.fnt");
        m_status->setScale(0.7f);
        m_status->setPosition({size.width / 2, size.height - 128.f});
        m_mainLayer->addChild(m_status);

        auto menu = CCMenu::create();
        menu->setPosition({0.f, 0.f});
        m_mainLayer->addChild(menu);

        auto addBtn = [&](char const* label, float x, SEL_MenuHandler cb) {
            auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create(label), this, cb);
            btn->setScale(0.62f);
            btn->setPosition({x, 62.f});
            menu->addChild(btn);
        };
        addBtn("Decorate", size.width / 2 - 180.f, menu_selector(DecoratePopup::onGo));
        addBtn("Re-roll", size.width / 2 - 90.f, menu_selector(DecoratePopup::onReroll));
        addBtn("More", size.width / 2, menu_selector(DecoratePopup::onMore));
        addBtn("Undo", size.width / 2 + 90.f, menu_selector(DecoratePopup::onUndo));
        addBtn("Reply", size.width / 2 + 180.f, menu_selector(DecoratePopup::onReply));

        m_info = CCLabelBMFont::create("", "chatFont.fnt");
        m_info->setScale(0.55f);
        m_info->setPosition({size.width / 2, 22.f});
        m_mainLayer->addChild(m_info);
        refreshInfo();
        return true;
    }

    void setStatus(std::string const& s) { m_status->setString(util::wrap(s, 72).c_str()); }

    void refreshInfo() {
        auto mod = Mod::get();
        auto url = mod->getSettingValue<std::string>("api-base-url");
        auto models = util::splitModels(mod->getSettingValue<std::string>("model"));
        bool local = util::isLocalUrl(url);
        bool hasKey = !util::trim(mod->getSettingValue<std::string>("api-key")).empty();
        std::string line = util::hostOf(url) + " | " + (models.empty() ? std::string("NO MODEL") : models[0]) + " | " +
                           (local ? std::string("local") : (hasKey ? std::string("key set") : std::string("NO KEY"))) + " | " +
                           std::to_string(discoverThemes().size()) + " themes";
        if (!local) line += fmt::format(" | {}/{} requests today", usedToday(), mod->getSettingValue<int64_t>("daily-cap"));
        m_info->setString(line.c_str());
    }

    CCArray* ownBatch() { return (g_lastLayer == m_lel) ? static_cast<CCArray*>(g_lastBatch) : nullptr; }

    void onGo(CCObject*) {
        if (m_busy) return;
        auto prompt = util::trim(std::string(m_input->getString()));
        if (prompt.size() < 3) return setStatus("Type a short description first.");

        auto info = gatherLevel(m_lel, ownBatch());
        auto st = engineSettings();
        auto mod = Mod::get();
        auto modelSetting = mod->getSettingValue<std::string>("model");
        auto summary = deco::describeLevel(info, st);
        auto id = cacheId(modelSetting + "|" + prompt + "|" + summary);
        m_boost = 1.0;

        // 1) identical request seen before -> reuse the plan, zero cost
        auto cached = mod->getSettingValue<bool>("use-cache") ? cacheGet(id) : std::string();
        if (!cached.empty() && applyPlan(cached, true, "saved plan, no AI request (change the prompt for a new one)")) return;

        // 2) hosted providers: need a key, and enforce the daily cap before spending anything
        auto url = mod->getSettingValue<std::string>("api-base-url");
        auto key = util::trim(mod->getSettingValue<std::string>("api-key"));
        bool local = util::isLocalUrl(url);
        if (!local && key.empty()) {
            return setStatus("Add your API key first: Geode > AI Decorator > settings. See the README.");
        }
        auto models = util::splitModels(modelSetting);
        if (models.empty()) return setStatus("Set a Model in the mod settings.");
        if (!local) {
            auto cap = mod->getSettingValue<int64_t>("daily-cap");
            if (usedToday() >= cap) {
                return setStatus("Daily AI limit reached. Re-roll and More are still free, or raise the limit in settings.");
            }
            spendOne();
            refreshInfo();
        }

        // 3) ask the model (one request; the engine does the heavy lifting locally)
        while (!url.empty() && url.back() == '/') url.pop_back();
        m_pending = Pending{};
        m_pending.url = url;
        m_pending.key = key;
        m_pending.system = deco::systemPrompt(st);
        m_pending.user = "Level: " + summary + "\nDecorate as: " + prompt;
        m_pending.cacheId = id;
        m_pending.effort = mod->getSettingValue<std::string>("reasoning-effort");
        // a too-small saved value (e.g. from an older version) makes thinking models cut off mid-answer, so enforce a floor
        m_pending.maxTokens = (int)std::max<int64_t>(mod->getSettingValue<int64_t>("max-tokens"), 3000);
        m_pending.temperature = mod->getSettingValue<double>("temperature");
        m_pending.models = models;
        m_busy = true;
        sendNext();
    }

    void sendNext() {
        auto& p = m_pending;
        auto body = util::chatBody(p.models[p.idx], p.system, p.user, p.maxTokens, p.temperature, p.useEffort ? p.effort : std::string());
        web::WebRequest req;
        req.header("Content-Type", "application/json");
        if (!p.key.empty()) req.header("Authorization", "Bearer " + p.key);
        req.bodyString(body);
        setStatus(fmt::format("Asking {}... (strong models can take 10-30 seconds)", p.models[p.idx]));
        m_task.spawn(req.post(p.url + "/chat/completions"), [this](web::WebResponse res) { this->onResponse(std::move(res)); });
    }

    void sendNextCb(float) { sendNext(); }

    // switch to the next model in the list (rate-limited, retired, or unusable reply); false if none left
    bool advanceModel(std::string const& why) {
        auto& p = m_pending;
        if (p.idx + 1 >= p.models.size()) return false;
        auto from = p.models[p.idx];
        ++p.idx;
        p.useEffort = true;
        setStatus(fmt::format("{}: {}. Trying {}...", from, why.substr(0, 70), p.models[p.idx]));
        this->scheduleOnce(schedule_selector(DecoratePopup::sendNextCb), 0.05f);
        return true;
    }

    void onResponse(web::WebResponse res) {
        auto& p = m_pending;
        std::string text = res.string().unwrapOr(std::string());
        int code = res.code();
        if (!res.ok()) {
            if (code == 400 && p.useEffort && !p.effort.empty()) { // provider rejects reasoning_effort: retry without it
                p.useEffort = false;
                this->scheduleOnce(schedule_selector(DecoratePopup::sendNextCb), 0.05f);
                return;
            }
            auto why = util::httpError(code, util::jsonString(text, "message"));
            bool retryable = code == 400 || code == 404 || code == 429 || code >= 500;
            if (retryable && advanceModel(why)) return;
            m_busy = false;
            return setStatus(why);
        }
        auto plan = util::chatContent(text);
        auto finish = util::jsonString(text, "finish_reason");
        long long tokens = util::jsonInt(text, "completion_tokens");
        m_meta = fmt::format("{} answered ({} tokens, finish={})", p.models[p.idx], tokens >= 0 ? std::to_string(tokens) : std::string("?"),
                             finish.empty() ? std::string("?") : finish);
        m_lastReply = plan.empty() ? text.substr(0, 1500) : plan; // raw text for the Reply button
        bool cut = finish == "length" || finish == "max_tokens" || finish == "MAX_TOKENS";
        if (cut && p.truncRetries < 2 && p.maxTokens < 16000) { // answer was cut off: thinking used up the budget
            ++p.truncRetries;
            p.maxTokens = std::min(16000, p.maxTokens * 2);
            setStatus(fmt::format("{} ran out of tokens mid-answer. Retrying with {}...", p.models[p.idx], p.maxTokens));
            this->scheduleOnce(schedule_selector(DecoratePopup::sendNextCb), 0.05f);
            return;
        }
        if (plan.empty()) {
            if (advanceModel("empty reply")) return;
            m_busy = false;
            return setStatus("The model returned an empty reply. Raise Max reply tokens, or set Reasoning effort to low. Press Reply to see the raw response.");
        }
        if (!applyPlan(plan, true, m_meta)) {
            if (advanceModel("unusable reply")) return;
            m_busy = false;
            return; // applyPlan already explained
        }
        m_busy = false;
        if (!cut) cachePut(p.cacheId, plan); // only cache complete plans that actually worked
    }

    // Generates first, and only touches the editor if the plan really contains decoration.
    bool applyPlan(std::string const& plan, bool replacePrevious, std::string const& source) {
        auto info = gatherLevel(m_lel, ownBatch());
        auto st = engineSettings();
        st.boost = m_boost;
        auto rep = deco::generate(plan, info, st);
        if (rep.objectCommands == 0 || rep.placed == 0) {
            std::string why = fmt::format("{}: the reply had {} lines but no usable decoration commands.", source, rep.lines);
            if (!rep.notes.empty()) why += " First problem: " + rep.notes[0] + ".";
            setStatus(why + " Press Reply to see what it sent.");
            return false;
        }
        int replaced = replacePrevious ? removeLast() : 0;
        auto created = m_lel->createObjectsFromString(rep.objects, true, true);
        g_lastBatch = created;
        g_lastLayer = m_lel;
        m_lastPlan = plan;
        std::string extra;
        if (replaced > 0) extra += " Replaced the previous batch.";
        if (rep.boosted) extra += " Plan was timid, scaled up.";
        if (rep.hitCap) extra += " Hit your object cap (raise it in settings).";
        else if (rep.scaledDown) extra += " Thinned to fit your cap.";
        setStatus(fmt::format("Added {} objects + {} color triggers from {} commands ({}).{} Playtest to see colors. Try More for denser.",
                              rep.placed, rep.triggers, rep.objectCommands, source, extra));
        return true;
    }

    // returns how many objects were removed
    int removeLast() {
        if (!g_lastBatch || g_lastLayer != m_lel) return 0;
        int n = 0;
        for (auto obj : CCArrayExt<GameObject*>(g_lastBatch)) {
            if (obj->getParent()) { m_lel->removeObject(obj, true); ++n; }
        }
        g_lastBatch = nullptr;
        return n;
    }

    void onReroll(CCObject*) {
        if (m_busy) return;
        if (m_lastPlan.empty()) return setStatus("Nothing to re-roll yet. Press Decorate first.");
        applyPlan(m_lastPlan, true, "re-roll, no AI request"); // same AI plan, new random layout
    }

    void onMore(CCObject*) {
        if (m_busy) return;
        if (m_lastPlan.empty()) return setStatus("Nothing to densify yet. Press Decorate first.");
        m_boost = std::min(m_boost * 1.6, 8.0);
        applyPlan(m_lastPlan, true, "more density, no AI request"); // same plan, more objects
    }

    void onReply(CCObject*) {
        if (m_lastReply.empty()) return setStatus("No AI reply yet this session. Press Decorate first.");
        std::string shown = m_lastReply.substr(0, 1800);
        for (auto& ch : shown) if (ch == '<') ch = '(';
        FLAlertLayer::create("Last AI reply", m_meta + "\n\n" + shown, "OK")->show();
    }

    void onUndo(CCObject*) {
        if (m_busy) return;
        int n = removeLast();
        setStatus(n ? fmt::format("Removed {} objects.", n) : std::string("Nothing to undo."));
    }
};

} // namespace

// ---- editor pause menu button ------------------------------------------------------------
class $modify(AIDecoPauseLayer, EditorPauseLayer) {
    bool init(LevelEditorLayer* lel) {
        if (!EditorPauseLayer::init(lel)) return false;

        auto menu = CCMenu::create();
        menu->setID("ai-decorator-menu"_spr);
        auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create("AI Decorate"), this,
                                                 menu_selector(AIDecoPauseLayer::onAIDecorate));
        btn->setScale(0.8f);
        menu->addChild(btn);
        // Bottom-right corner. If it overlaps another button in your setup, change these numbers.
        auto win = CCDirector::get()->getWinSize();
        menu->setPosition({win.width - 75.f, 28.f});
        this->addChild(menu);
        return true;
    }

    void onAIDecorate(CCObject*) {
        if (auto popup = DecoratePopup::create(m_editorLayer)) popup->show();
    }
};
