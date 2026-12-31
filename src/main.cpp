#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <vector>

using namespace geode::prelude;

static std::vector<CCRect> s_run;   // current attempt
static std::vector<CCRect> s_path;  // saved path

static auto pathFile(GJGameLevel* level) {
    auto key = std::hash<std::string>{}(std::string(level->m_levelName));
    return (Mod::get()->getSaveDir() / (std::to_string(key) + ".path")).native();
}

static void savePath(GJGameLevel* level) {
    s_path = s_run;
    std::ofstream f(pathFile(level), std::ios::binary);
    for (auto& r : s_path) {
        float v[4] = { r.origin.x, r.origin.y, r.size.width, r.size.height };
        f.write(reinterpret_cast<char*>(v), sizeof(v));
    }
}

static void loadPath(GJGameLevel* level) {
    s_path.clear();
    std::ifstream f(pathFile(level), std::ios::binary);
    float v[4];
    while (f.read(reinterpret_cast<char*>(v), sizeof(v)))
        s_path.push_back(CCRect(v[0], v[1], v[2], v[3]));
}

static float maxX(std::vector<CCRect> const& list) {
    float x = 0;
    for (auto& r : list) x = std::max(x, r.getMaxX());
    return x;
}

// dir: 0 up, 1 down, 2 left, 3 right
static CCPoint dirVec(int d) {
    return d == 0 ? ccp(0, 1) : d == 1 ? ccp(0, -1) : d == 2 ? ccp(-1, 0) : ccp(1, 0);
}

// overlap on the axis perpendicular to the movement
static bool inLane(CCRect const& a, CCRect const& r, int d, float gap) {
    if (d < 2) return a.getMinX() < r.getMaxX() + gap && a.getMaxX() > r.getMinX() - gap;
    return a.getMinY() < r.getMaxY() + gap && a.getMaxY() > r.getMinY() - gap;
}

// how far a must travel in direction d until it is `gap` away from r (negative = already past)
static float contact(CCRect const& a, CCRect const& r, int d, float gap) {
    if (d == 0) return r.getMinY() - gap - a.getMaxY();
    if (d == 1) return a.getMinY() - gap - r.getMaxY();
    if (d == 2) return a.getMinX() - gap - r.getMaxX();
    return r.getMinX() - gap - a.getMaxX();
}

static float exitDistance(CCRect const& a, int d, float gap) {
    float moved = 0;
    for (bool again = true; again;) {
        again = false;
        CCRect s = a;
        s.origin = s.origin + dirVec(d) * moved;
        for (auto& r : s_path) {
            if (!inLane(s, r, 0, gap) || !inLane(s, r, 2, gap)) continue;
            // distance needed to get fully beyond r
            float need = d == 0 ? r.getMaxY() + gap - s.getMinY()
                       : d == 1 ? s.getMaxY() - r.getMinY() + gap
                       : d == 2 ? s.getMaxX() - r.getMinX() + gap
                       : r.getMaxX() + gap - s.getMinX();
            if (need > 0.001f) {
                moved += need;
                again = true;
                break;
            }
        }
    }
    return moved;
}

static bool isHazard(GameObject* o) {
    return o && (o->m_objectType == GameObjectType::Hazard ||
                 o->m_objectType == GameObjectType::AnimatedHazard);
}

class $modify(GJBaseGameLayer) {
    int checkCollisions(PlayerObject* player, float dt, bool ignoreDamage) {
        if (player && (player == m_player1 || player == m_player2) && !player->m_isDead)
            s_run.push_back(player->getObjectRect());
        return GJBaseGameLayer::checkCollisions(player, dt, ignoreDamage);
    }
};

class $modify(PlayLayer) {
    void resetLevel() {
        s_run.clear();
        PlayLayer::resetLevel();
    }
    void levelComplete() {
        if (m_level && !s_run.empty()) savePath(m_level);
        PlayLayer::levelComplete();
    }
};

static void drawPath(LevelEditorLayer* editor) {
    auto layer = editor->m_objectLayer;
    if (!layer) return;
    layer->removeChildByID("spike-snap-path"_spr);
    if (!Mod::get()->getSettingValue<bool>("show-trail")) return;
    auto node = CCDrawNode::create();
    node->setID("spike-snap-path"_spr);
    for (size_t i = 0; i < s_path.size(); i += 4) {
        auto& r = s_path[i];
        CCPoint p[4] = {
            ccp(r.getMinX(), r.getMinY()), ccp(r.getMaxX(), r.getMinY()),
            ccp(r.getMaxX(), r.getMaxY()), ccp(r.getMinX(), r.getMaxY())
        };
        node->drawPolygon(p, 4, ccc4f(0, 0, 0, 0), 0.25f, ccc4f(0, 1, 1, 0.6f));
    }
    layer->addChild(node, 10000);
}

class $modify(LevelEditorLayer) {
    void onPlaytest() {
        s_run.clear();
        LevelEditorLayer::onPlaytest();
    }
    void onStopPlaytest() {
        LevelEditorLayer::onStopPlaytest();
        // a shorter (failed) run does not overwrite a longer path
        if (m_level && !s_run.empty() && maxX(s_run) >= maxX(s_path)) savePath(m_level);
        s_run.clear();
        drawPath(this);
    }
};

class $modify(SnapUI, EditorUI) {
    bool init(LevelEditorLayer* editor) {
        if (!EditorUI::init(editor)) return false;
        loadPath(editor->m_level);
        drawPath(editor);

        auto menu = CCMenu::create();
        menu->setPosition({ 0, 0 });
        auto win = CCDirector::get()->getWinSize();
        char const* names[5] = { "Up", "Down", "Left", "Right", "Clear" };
        for (int i = 0; i < 5; i++) {
            auto spr = ButtonSprite::create(names[i]);
            spr->setScale(0.45f);
            auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(SnapUI::onSnap));
            btn->setTag(i);
            btn->setPosition({ 30.f, win.height / 2 + 50.f - i * 22.f });
            menu->addChild(btn);
        }
        this->addChild(menu, 100);
        return true;
    }

    void onSnap(CCObject* sender) {
        int d = static_cast<CCNode*>(sender)->getTag();
        if (d == 4) {
            s_run.clear();
            savePath(m_editorLayer->m_level);
            drawPath(m_editorLayer);
            return;
        }
        auto obj = m_selectedObject;
        if (!obj) return;
        float gap = Mod::get()->getSettingValue<double>("gap");
        CCRect a = obj->getObjectRect();
        float best = -1;
        for (auto& r : s_path) {
            if (!inLane(a, r, d, gap)) continue;
            float c = contact(a, r, d, gap);
            if (c >= -0.001f && (best < 0 || c < best)) best = c;
        }
        if (best > 0) EditorUI::moveObject(obj, dirVec(d) * best);
    }

    void moveObject(GameObject* object, CCPoint offset) {
        EditorUI::moveObject(object, offset);
        // only single selection, so that copied patterns keep their shape
        if (!Mod::get()->getSettingValue<bool>("push-out")) return;
        if (object != m_selectedObject || !isHazard(object)) return;
        float gap = Mod::get()->getSettingValue<double>("gap");
        CCRect a = object->getObjectRect();
        int bestDir = 0;
        float best = exitDistance(a, 0, gap);
        for (int d = 1; d < 4; d++) {
            float v = exitDistance(a, d, gap);
            if (v < best) { best = v; bestDir = d; }
        }
        if (best > 0) EditorUI::moveObject(object, dirVec(bestDir) * best);
    }
};
