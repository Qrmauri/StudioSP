#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
namespace studiosp::ui {
// Click toggles the step; dragging vertically on an active step edits its velocity.
class StepButton : public juce::TextButton {
public:
    std::function<void()> onVelocityStart, onVelocityEnd;
    std::function<void(int)> onVelocity;
    void show(bool enabled, int newVelocity, bool downbeat, bool underPlayhead) {
        setToggleState(enabled, juce::dontSendNotification);
        if (velocity == newVelocity && beat == downbeat && playing == underPlayhead) return;
        velocity = newVelocity; beat = downbeat; playing = underPlayhead; repaint();
    }
    bool isEditingVelocity() const { return dragging; }
    void mouseDown(const juce::MouseEvent& event) override {
        startVelocity = velocity; dragging = false; juce::TextButton::mouseDown(event);
    }
    void mouseDrag(const juce::MouseEvent& event) override {
        const int distance = event.getDistanceFromDragStartY();
        if (!dragging) {
            if (!getToggleState() || std::abs(distance) < 5) { juce::TextButton::mouseDrag(event); return; }
            dragging = true; setState(buttonNormal); // The release must not count as a click.
            if (onVelocityStart) onVelocityStart();
        }
        if (onVelocity) onVelocity(juce::jlimit(1, 127, startVelocity - distance));
    }
    void mouseUp(const juce::MouseEvent& event) override {
        juce::TextButton::mouseUp(event);
        if (!dragging) return;
        dragging = false; if (onVelocityEnd) onVelocityEnd();
    }
    void paintButton(juce::Graphics& g, bool over, bool) override {
        const auto bounds = getLocalBounds().toFloat().reduced(1);
        const juce::Colour mint(0xffbcf468), dim(0xff3f5426);
        auto fill = juce::Colour(beat ? 0xff374247 : 0xff283034);
        if (getToggleState()) fill = dim.interpolatedWith(mint, static_cast<float>(velocity - 1) / 126.0f);
        g.setColour(over ? fill.brighter(0.15f) : fill); g.fillRoundedRectangle(bounds, 4);
        g.setColour(playing ? juce::Colours::white : getToggleState() ? mint : juce::Colour(0xff4a5559));
        g.drawRoundedRectangle(bounds, 4, playing ? 2.0f : 1.0f);
    }
private:
    int velocity = 127, startVelocity = 127;
    bool beat = false, playing = false, dragging = false;
};
}
