#pragma once
#include "audio/AudioEngine.h"
#include <juce_gui_basics/juce_gui_basics.h>
namespace studiosp::ui {
// Ordered list of patterns. Every edit goes through the shared Undo history.
class SongStrip : public juce::Component {
public:
    using Song = audio::PatternSequencer::Song;
    explicit SongStrip(audio::AudioEngine& source) : engine(source) {
        for (auto* button : std::initializer_list<juce::Button*>{&mode, &add, &less, &more, &left, &right, &remove, &loop}) {
            addAndMakeVisible(button); button->setWantsKeyboardFocus(false);
        }
        mode.setButtonText(es("MODO CANCIÓN")); loop.setButtonText(es("REPETIR CANCIÓN"));
        mode.setTooltip(es("Activado: PLAY recorre las secciones en orden. Desactivado: repite el patrón elegido."));
        add.setTooltip(es("Añade el patrón elegido después de la sección marcada."));
        mode.onClick = [this] {
            if (!engine.sequencer.followsHost()) engine.panic(); // The internal clock restarts at bar 1.
            engine.sequencer.setSongMode(mode.getToggleState()); refresh();
        };
        loop.onClick = [this] { engine.sequencer.setSongLoop(loop.getToggleState()); refresh(); };
        add.onClick = [this] {
            auto next = song; if (next.length >= audio::PatternSequencer::maxSections) return;
            const int at = selected < 0 ? next.length : selected + 1;
            for (int i = next.length; i > at; --i) next.sections[i] = next.sections[i - 1];
            next.sections[at] = {static_cast<uint8_t>(engine.sequencer.requestedPattern()), 1}; ++next.length; selected = at; commit(next);
        };
        remove.onClick = [this] {
            if (selected < 0) return; auto next = song;
            for (int i = selected; i + 1 < next.length; ++i) next.sections[i] = next.sections[i + 1];
            --next.length; selected = std::min(selected, next.length - 1); commit(next);
        };
        less.onClick = [this] { changeRepeats(-1); }; more.onClick = [this] { changeRepeats(1); };
        left.onClick = [this] { move(-1); }; right.onClick = [this] { move(1); };
        refresh();
    }
    void refresh() {
        const auto& seq = engine.sequencer; song = seq.song(); playing = seq.isSongMode() ? seq.currentSection() : -1;
        selected = std::min(selected, song.length - 1);
        mode.setToggleState(seq.isSongMode(), juce::dontSendNotification); loop.setToggleState(seq.isSongLoop(), juce::dontSendNotification);
        add.setButtonText(es("AÑADIR ") + letter(seq.requestedPattern())); add.setEnabled(song.length < audio::PatternSequencer::maxSections);
        const bool any = selected >= 0; const int repeats = any ? song.sections[selected].repeats : 0;
        less.setEnabled(any && repeats > 1); more.setEnabled(any && repeats < audio::PatternSequencer::maxRepeats); remove.setEnabled(any);
        left.setEnabled(any && selected > 0); right.setEnabled(any && selected < song.length - 1); repaint();
    }
    void resized() override {
        int x = 0;
        const auto place = [&](juce::Component& item, int width) { item.setBounds(x, 0, width, 28); x += width + 6; };
        place(mode, 140); place(add, 100); place(less, 42); place(more, 42); place(left, 34); place(right, 34); place(remove, 80); place(loop, 160);
    }
    void paint(juce::Graphics& g) override {
        const juce::Colour mint(0xffbcf468), muted(0xffa6b2b5);
        g.setFont(12); g.setColour(muted);
        const int seconds = juce::roundToInt(song.bars() * 240.0 / engine.sequencer.effectiveBpm());
        g.drawText(song.length == 0 ? es("Sin secciones: elige un patrón y pulsa AÑADIR")
            : juce::String(song.length) + (song.length == 1 ? es(" sección / ") : juce::String(" secciones / ")) + juce::String(song.bars()) + (song.bars() == 1 ? es(" compás / ") : es(" compases / "))
                + juce::String(seconds / 60) + ":" + juce::String(seconds % 60).paddedLeft('0', 2),
            loop.getRight() + 6, 0, getWidth() - loop.getRight() - 6, 28, juce::Justification::centredRight);
        for (int i = 0; i < song.length; ++i) {
            const auto area = chip(i).toFloat().reduced(1);
            g.setColour(i == playing ? mint : juce::Colour(i == selected ? 0xff455c2b : 0xff283034)); g.fillRoundedRectangle(area, 4);
            g.setColour(i == selected ? mint : juce::Colour(0xff4a5559)); g.drawRoundedRectangle(area, 4, i == selected ? 1.5f : 1.0f);
            g.setColour(i == playing ? juce::Colours::black : juce::Colours::white); g.setFont(song.length > 16 ? 10.0f : 13.0f);
            g.drawText(letter(song.sections[i].pattern) + " x" + juce::String(song.sections[i].repeats), chip(i), juce::Justification::centred, false);
        }
    }
    void mouseDown(const juce::MouseEvent& event) override {
        for (int i = 0; i < song.length; ++i) if (chip(i).contains(event.getPosition())) { selected = i; refresh(); return; }
    }
private:
    audio::AudioEngine& engine;
    juce::ToggleButton mode, loop;
    juce::TextButton add, less{"x -"}, more{"x +"}, left{"<"}, right{">"}, remove{"QUITAR"};
    Song song;
    int selected = -1, playing = -1;
    static juce::String letter(int pattern) { return juce::String::charToString(static_cast<juce::juce_wchar>('A' + pattern)); }
    juce::Rectangle<int> chip(int index) const { // Up to 64 sections in two rows.
        const int rows = song.length > 16 ? 2 : 1, columns = rows == 1 ? 16 : std::max(16, (song.length + 1) / 2);
        const int width = getWidth() / columns, height = rows == 1 ? 34 : 21;
        return {index % columns * width, 36 + index / columns * height, width - 2, height - 1};
    }
    void commit(const Song& next) { engine.editSong(next); refresh(); }
    void changeRepeats(int amount) {
        if (selected < 0) return; auto next = song;
        next.sections[selected].repeats = static_cast<uint8_t>(juce::jlimit(1, audio::PatternSequencer::maxRepeats, next.sections[selected].repeats + amount)); commit(next);
    }
    void move(int amount) {
        const int to = selected + amount; if (selected < 0 || to < 0 || to >= song.length) return;
        auto next = song; std::swap(next.sections[selected], next.sections[to]); selected = to; commit(next);
    }
};
}
