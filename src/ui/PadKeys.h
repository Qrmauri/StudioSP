#pragma once
#include <array>
namespace studiosp::ui {
// Turns the computer keyboard state into pad presses. A key first pressed as part
// of a shortcut stays silent until it is released, whichever key is lifted first.
class PadKeys {
public:
    using State = std::array<bool, 16>;
    template<class Press, class Release>
    bool update(const State& now, bool shortcut, Press press, Release release) {
        bool handled = false;
        for (int i = 0; i < 16; ++i) {
            if (now[i] == down[i]) continue;
            down[i] = now[i];
            if (now[i]) {
                if (shortcut) continue;
                sounding[i] = true; press(i);
            } else {
                if (!sounding[i]) continue;
                sounding[i] = false; release(i);
            }
            handled = true;
        }
        return handled;
    }
    template<class Release> void releaseAll(Release release) {
        for (int i = 0; i < 16; ++i) if (sounding[i]) release(i);
        reset();
    }
    void reset() { down.fill(false); sounding.fill(false); }
private:
    State down{}, sounding{};
};
}
