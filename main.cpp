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

#include "DecoEngine.hpp"
#include "Util.hpp"

using namespace geode::prelude;

namespace {

// ---- last batch (for Undo / Re-roll) --------------------------------------
Ref<CCArray> g_lastBatch;
LevelEditorLayer* g_lastLayer = nullptr; // compared only, never dereferenced

// ---- settings ---------------------------------------------------------------
deco::Settings engineSettings() {
    auto mod = Mod::get();
    deco::Settings s;
    s.maxObjects = (int)mod->getSettingValue<int64_t>("max-objects");
    s.extraObjects = util::parseExtras(mod->getSettingValue<std::string>("extra-objects"));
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
    return Mod::get()->getSavedValue<std::string>("plan-" + id, std::string());
}
void cachePut(std::string const& id, std::string const& plan) {
    auto mod = Mod::get();
    std::vector<std::string> keys;
    std::string idx = mod->getSavedValue<std::string>("plan-index", std::string()), cur;
    for (char c : idx + ",") {
        if (c == ',') { if (!cur.empty() && cur != id) keys.push_back(cur); cur.clear(); }
        else cur += c;
    }
    keys.push_back(id);
    while (keys.size() > 40) { // keep only the 40 newest plans
        mod->setSavedValue<std::string>("plan-" + keys.front(), std::string());
        keys.erase(keys.begin());
    }
    std::string out;
    for (auto& k : keys) out += k + ",";
    mod->setSavedValue<std::string>("plan-" + id, plan);
    mod->setSavedValue<std::string>("plan-index", out);
}

// ---- read the open level into a compact summary --------------------------------------
deco::LevelInfo gatherLevel(LevelEditorLayer* lel) {
    struct P { float x, y; bool solid; };
    std::vector<P> pts;
    if (lel && lel->m_objects) {
        for (auto obj : CCArrayExt<GameObject*>(lel->m_objects)) {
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

    constexpr int kSections = 8;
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
    LevelEditorLayer* m_lel = nullptr;
    TextInput* m_input = nullptr;
    CCLabelBMFont* m_status = nullptr;
    CCLabelBMFont* m_info = nullptr;
    async::TaskHolder<web::WebResponse> m_task; // destroyed with the popup => cancels a pending request
    std::string m_lastPlan;
    bool m_busy = false;

    bool init(LevelEditorLayer* lel) {
        if (!Popup::init(360.f, 240.f)) return false;
        m_lel = lel;
        this->setTitle("AI Decorator");
        auto size = m_mainLayer->getContentSize();

        m_input = TextInput::create(320.f, "e.g. neon cyberpunk city at night, rain", "chatFont.fnt");
        m_input->setMaxCharCount(240);
        m_input->setPosition({size.width / 2, size.height - 70.f});
        m_mainLayer->addChild(m_input);

        m_status = CCLabelBMFont::create("Describe the look you want, then press Decorate.", "chatFont.fnt");
        m_status->setScale(0.7f);
        m_status->setPosition({size.width / 2, size.height - 120.f});
        m_mainLayer->addChild(m_status);

        auto menu = CCMenu::create();
        menu->setPosition({0.f, 0.f});
        m_mainLayer->addChild(menu);

        auto addBtn = [&](char const* label, float x, SEL_MenuHandler cb) {
            auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create(label), this, cb);
            btn->setScale(0.75f);
            btn->setPosition({x, 62.f});
            menu->addChild(btn);
        };
        addBtn("Decorate", size.width / 2, menu_selector(DecoratePopup::onGo));
        addBtn("Re-roll (free)", size.width / 2 - 115.f, menu_selector(DecoratePopup::onReroll));
        addBtn("Undo", size.width / 2 + 115.f, menu_selector(DecoratePopup::onUndo));

        m_info = CCLabelBMFont::create("", "chatFont.fnt");
        m_info->setScale(0.55f);
        m_info->setPosition({size.width / 2, 22.f});
        m_mainLayer->addChild(m_info);
        refreshInfo();
        return true;
    }

    void setStatus(std::string const& s) { m_status->setString(s.c_str()); }

    void refreshInfo() {
        auto mod = Mod::get();
        auto url = mod->getSettingValue<std::string>("api-base-url");
        if (util::isLocalUrl(url)) {
            m_info->setString("Local model: unlimited use, no credits.");
        } else {
            m_info->setString(fmt::format("Hosted model: {}/{} AI requests used today. Re-roll is free.",
                                          usedToday(), mod->getSettingValue<int64_t>("daily-cap")).c_str());
        }
    }

    void onGo(CCObject*) {
        if (m_busy) return;
        auto prompt = util::trim(std::string(m_input->getString()));
        if (prompt.size() < 3) return setStatus("Type a short description first.");

        auto info = gatherLevel(m_lel);
        auto mod = Mod::get();
        auto model = mod->getSettingValue<std::string>("model");
        auto summary = deco::describeLevel(info);
        auto id = cacheId(model + "|" + prompt + "|" + summary);

        // 1) identical request seen before -> reuse the plan, zero cost
        auto cached = cacheGet(id);
        if (!cached.empty()) {
            applyPlan(cached, false);
            return;
        }

        // 2) hosted providers: enforce the daily cap before spending anything
        auto url = mod->getSettingValue<std::string>("api-base-url");
        bool local = util::isLocalUrl(url);
        if (!local) {
            auto cap = mod->getSettingValue<int64_t>("daily-cap");
            if (usedToday() >= cap) {
                return setStatus("Daily AI limit reached. Re-roll is free, or raise the limit in settings.");
            }
            spendOne();
            refreshInfo();
        }

        // 3) ask the model (one small request; the engine does the heavy lifting locally)
        while (!url.empty() && url.back() == '/') url.pop_back();
        auto st = engineSettings();
        auto body = util::chatBody(
            model, deco::systemPrompt(st), "Level: " + summary + "\nDecorate as: " + prompt,
            (int)mod->getSettingValue<int64_t>("max-tokens"), mod->getSettingValue<double>("temperature"));

        web::WebRequest req;
        req.header("Content-Type", "application/json");
        auto key = mod->getSettingValue<std::string>("api-key");
        if (!key.empty()) req.header("Authorization", "Bearer " + key);
        req.bodyString(body);
        req.timeout(std::chrono::seconds(120));

        m_busy = true;
        setStatus("Asking the model... (local models can take a while)");
        m_task.spawn(req.post(url + "/chat/completions"), [this, id](web::WebResponse res) {
            this->onResponse(std::move(res), id);
        });
    }

    void onResponse(web::WebResponse res, std::string const& id) {
        m_busy = false;
        std::string text = res.string().unwrapOr(std::string());
        if (!res.ok()) {
            auto msg = util::jsonString(text, "message");
            if (msg.empty()) msg = text.substr(0, 100);
            if (res.code() <= 0) msg = "could not reach the server. Is it running? Check the API URL.";
            return setStatus(fmt::format("Request failed ({}): {}", res.code(), msg.substr(0, 110)));
        }
        auto plan = util::chatContent(text);
        if (plan.empty()) return setStatus("The model returned an empty reply. Try again or raise max tokens.");
        if (applyPlan(plan, false)) cachePut(id, plan); // only cache plans that actually worked
    }

    bool applyPlan(std::string const& plan, bool replacePrevious) {
        if (replacePrevious) removeLast();
        auto info = gatherLevel(m_lel);
        auto rep = deco::generate(plan, info, engineSettings());
        if (rep.placed == 0 && rep.triggers == 0) {
            setStatus("The reply had no usable commands. Try rewording, or a larger model.");
            return false;
        }
        auto created = m_lel->createObjectsFromString(rep.objects, true, true);
        g_lastBatch = created;
        g_lastLayer = m_lel;
        m_lastPlan = plan;
        setStatus(fmt::format("Added {} objects + {} color triggers{}. Playtest to see colors.", rep.placed,
                              rep.triggers, rep.scaledDown ? " (thinned to your cap)" : ""));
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
        applyPlan(m_lastPlan, true); // same AI plan, new random layout: costs nothing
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
