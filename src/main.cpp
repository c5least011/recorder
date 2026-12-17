#include "Rec.hpp"
#include <Geode/Geode.hpp>
#include <Geode/modify/CCEGLView.hpp>
#include <Geode/modify/CCScheduler.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>

using namespace geode::prelude;

// last moment before the frame is shown: grab the back buffer
class $modify(RecEGL, CCEGLView) {
    void swapBuffers() {
        rec::R().onSwap();
        CCEGLView::swapBuffers();
    }
};

// hotkeys + fixed timestep while rendering offline (every video frame = exactly 1/fps of game time)
class $modify(RecScheduler, CCScheduler) {
    void update(float dt) {
        auto& r = rec::R();
        r.poll();
        if (r.offline()) dt = r.fixedDt();
        CCScheduler::update(dt);
    }
};

// every click / release, stamped with the physics-frame time
class $modify(RecGame, GJBaseGameLayer) {
    void handleButton(bool down, int button, bool isPlayer1) {
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
        // `this` is the modify-class type (RecGame*), compare as the common base GJBaseGameLayer*
        if (static_cast<GJBaseGameLayer*>(PlayLayer::get()) == static_cast<GJBaseGameLayer*>(this)) rec::R().onClick(down);
    }
};

class $modify(RecPlay, PlayLayer) {
    void onQuit() {
        rec::R().stop();
        PlayLayer::onQuit();
    }
};
