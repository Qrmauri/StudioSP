#pragma once
#include "audio/AudioEngine.h"
#include "StepButton.h"
#include "SongStrip.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace studiosp::ui {
// Row header: shows the sample and plays the pad while pressed.
class PadRowLabel : public juce::Component {
public:
    std::function<void(bool)> onPress;
    void show(int index, const juce::String& sample) {
        if (pad == index && name == sample) return;
        pad = index; name = sample; repaint();
    }
    const juce::String& sampleName() const { return name; }
    void mouseDown(const juce::MouseEvent& event) override {
        if (event.mods.isRightButtonDown()) return;
        pressed = true; repaint(); if (onPress) onPress(true);
    }
    void mouseUp(const juce::MouseEvent&) override {
        if (!pressed) return;
        pressed = false; repaint(); if (onPress) onPress(false);
    }
    void mouseEnter(const juce::MouseEvent&) override { repaint(); }
    void mouseExit(const juce::MouseEvent&) override { repaint(); }
    void paint(juce::Graphics& g) override {
        const juce::Colour mint(0xffbcf468), muted(0xffa6b2b5);
        if (pressed || isMouseOver()) {
            g.setColour(mint.withAlpha(pressed ? 0.3f : 0.12f)); g.fillRoundedRectangle(getLocalBounds().toFloat(), 4);
        }
        g.setFont(13); g.setColour(name.isEmpty() ? muted : mint);
        g.drawText(juce::String(pad + 1).paddedLeft('0', 2), 4, 0, 22, getHeight(), juce::Justification::centredLeft);
        g.setColour(name.isEmpty() ? muted : juce::Colours::white);
        g.drawText(name.isEmpty() ? es("Vacío") : name, 28, 0, getWidth() - 30, getHeight(), juce::Justification::centredLeft);
    }
private:
    int pad = -1;
    bool pressed = false;
    juce::String name;
};
class SequencerPanel : public juce::Component, private juce::Timer {
public:
    std::function<void(audio::PatternSequencer::State, int, double)> onExport;
    std::function<void(int, bool)> onPad;
    std::function<void(int, int, bool)> onExportWav; // pattern (-1: song), repeats, separate pads
    std::function<void()> onCancelExport;
    void setBank(int next) { if (bank == next) return; bank = next; refresh(); }
    void setExportProgress(int percent) { exportPercent = percent; exportWav.setButtonText(percent < 0 ? juce::String("EXPORT WAV") : "CANCELAR " + juce::String(percent) + "%"); }
    explicit SequencerPanel(audio::AudioEngine& source) : engine(source) {
        addAndMakeVisible(close); close.onClick = [this] { setVisible(false); };
        addAndMakeVisible(play); play.onClick = [this] {
            if (engine.sequencer.followsHost() ? engine.sequencer.isArmed() : engine.sequencer.isPlaying()) engine.panic();
            else engine.sequencer.start(engine.sequencer.isRecording() && engine.countIn.load());
            refresh();
        };
        addAndMakeVisible(clock); clock.setName("Sequencer clock");
        clock.addItem("INTERNO", 1); clock.addItem("DAW SYNC", 2);
        clock.setTooltip(es("DAW sigue Play/Stop, posición y BPM del host. Sin datos del host espera en silencio."));
        clock.onChange = [this] {
            engine.panic(); engine.sequencer.setHostSync(clock.getSelectedId() == 2); refresh();
        };
        addAndMakeVisible(record); record.onClick = [this] {
            auto& seq = engine.sequencer; const bool enable = !seq.isRecording();
            engine.setPatternRecording(enable);
            if (enable && engine.countIn.load() && !seq.followsHost() && !seq.isPlaying()) seq.start(true);
            refresh();
        };
        record.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff9d3535));
        record.setTooltip(es("Graba MIDI 36-51 o los pads con ratón/teclado en el patrón que suena. Espera a PLAY; no borra pasos. DESHACER quita la toma completa."));
        addAndMakeVisible(quantize); quantize.onClick = [this] {
            engine.sequencer.setQuantize(quantize.getToggleState()); refresh();
        };
        quantize.setTooltip(es("Activado: semicorchea más cercana con swing. Desactivado: conserva el timing grabado."));
        addAndMakeVisible(exportMidi); exportMidi.onClick = [this] {
            if (onExport) onExport(engine.sequencer.snapshot(), engine.sequencer.requestedPattern(), engine.sequencer.effectiveBpm());
        };
        exportMidi.setTooltip(es("Guardar el patrón elegido como .mid: notas y tempo; no incluye audio ni efectos."));
        addAndMakeVisible(exportWav); exportWav.setTooltip(es("Exportar la canción o el patrón elegido como audio, con efectos o un archivo por pad."));
        exportWav.onClick = [this] { showExportMenu(); };
        addAndMakeVisible(metronome); metronome.setButtonText(es("METRÓNOMO"));
        metronome.setTooltip(es("Solo con reloj INTERNO. No entra en RESAMPLE, RESCATAR ni en la exportación."));
        metronome.onClick = [this] { engine.metronome = metronome.getToggleState(); };
        addAndMakeVisible(clickLevel); clickLevel.setSliderStyle(juce::Slider::LinearHorizontal); clickLevel.setTextBoxStyle(juce::Slider::NoTextBox, true, 0, 0);
        clickLevel.setName("Metronome level"); clickLevel.setRange(0, 1, 0.01); clickLevel.setTooltip(es("Volumen del metrónomo"));
        clickLevel.onValueChange = [this] { engine.metronomeLevel = static_cast<float>(clickLevel.getValue()); };
        addAndMakeVisible(countIn); countIn.setTooltip(es("Un compás de clics antes de grabar con REC MIDI. Solo con reloj INTERNO."));
        countIn.onClick = [this] { engine.countIn = countIn.getToggleState(); };
        addAndMakeVisible(song);
        for (int p = 0; p < 4; ++p) {
            auto& button = patterns[p]; addAndMakeVisible(button);
            button.setButtonText(juce::String::charToString(static_cast<juce::juce_wchar>('A' + p)));
            button.setName("Pattern " + button.getButtonText());
            button.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff455c2b));
            button.onClick = [this, p] { engine.sequencer.requestPattern(p); refresh(); };
        }
        addAndMakeVisible(copy); copy.setButtonText(es("COPIAR PATRÓN EN..."));
        copy.setTooltip(es("Reemplaza otro patrón con una copia de este, incluida la velocidad. Se puede deshacer."));
        copy.onClick = [this] {
            juce::PopupMenu menu; const int from = engine.sequencer.requestedPattern();
            for (int p = 0; p < 4; ++p) if (p != from) menu.addItem(p + 1, es("Patrón ") + patterns[p].getButtonText());
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(copy),
                [safe = juce::Component::SafePointer<SequencerPanel>(this), from](int chosen) {
                    if (safe && chosen > 0) { safe->engine.copyPattern(from, chosen - 1); safe->refresh(); }
                });
        };
        addAndMakeVisible(clear); clear.setButtonText(es("VACIAR PATRÓN"));
        clear.setTooltip(es("Quita todos los pasos del patrón elegido. Se puede deshacer."));
        clear.onClick = [this] { engine.clearPattern(engine.sequencer.requestedPattern()); refresh(); };
        for (auto* slider : {&bpm, &swing}) {
            addAndMakeVisible(slider); slider->setSliderStyle(juce::Slider::LinearHorizontal);
            slider->setTextBoxStyle(juce::Slider::TextBoxRight, false, 95, 28);
        }
        bpm.setName("BPM"); bpm.setRange(40, 240, 1); bpm.setTextValueSuffix(" BPM");
        swing.setName("Swing"); swing.setRange(0, 75, 1); swing.setTextValueSuffix(" % swing");
        bpm.onValueChange = [this] { engine.sequencer.setBpm(bpm.getValue()); };
        swing.onValueChange = [this] { engine.sequencer.setSwing(swing.getValue()); };
        for (int pad = 0; pad < 16; ++pad) {
            auto& label = rows[pad]; addAndMakeVisible(label); label.setName("Fila pad " + juce::String(pad + 1));
            label.onPress = [this, pad](bool down) {
                if (down) pressedPad = bank * 16 + pad; // The bank may change before the release.
                if (onPad) onPad(pressedPad, down);
            };
            for (int step = 0; step < 16; ++step) addStep(pad, step);
        }
        startTimerHz(20); refresh();
    }
    void resized() override {
        close.setBounds(getWidth() - 118, 16, 100, 30); play.setBounds(18, 55, 120, 32);
        clock.setBounds(getWidth() - 280, 16, 150, 30);
        copy.setBounds(getWidth() - 645, 16, 190, 30); clear.setBounds(getWidth() - 447, 16, 155, 30);
        for (int p = 0; p < 4; ++p) patterns[p].setBounds(155 + p * 51, 55, 44, 32);
        bpm.setBounds(370, 55, 215, 32); swing.setBounds(595, 55, 215, 32);
        metronome.setBounds(822, 55, 118, 32); clickLevel.setBounds(940, 55, getWidth() - 955, 32);
        countIn.setBounds(440, 94, 140, 28); record.setBounds(584, 94, 120, 28);
        quantize.setBounds(710, 94, 120, 28);
        exportMidi.setBounds(832, 94, 94, 28); exportWav.setBounds(932, 94, getWidth() - 950, 28);
        song.setBounds(18, 610, getWidth() - 36, 82);
        for (int pad = 0; pad < 16; ++pad) {
            rows[pad].setBounds(14, 150 + pad * 28, gridLeft - 22, 25);
            for (int step = 0; step < 16; ++step)
                steps[pad * 16 + step].setBounds(gridLeft + step * cellWidth(), 150 + pad * 28, cellWidth() - 5, 25);
        }
    }
    void paint(juce::Graphics& g) override {
        const juce::Colour mint(0xffbcf468), muted(0xffa6b2b5);
        g.setColour(juce::Colour(0xff1c2225)); g.fillRoundedRectangle(getLocalBounds().toFloat(), 10);
        g.setColour(mint); g.setFont(18); g.drawText("SECUENCIADOR / BANCO " + juce::String(bank + 1), 18, 16, 370, 30, juce::Justification::centredLeft);
        const auto& seq = engine.sequencer;
        const auto letter = [](int p) { return juce::String::charToString(static_cast<juce::juce_wchar>('A' + p)); };
        g.setFont(13);
        juce::String message = "EDITANDO " + letter(seq.requestedPattern()) + " / ";
        if (seq.isCountingIn()) message = "CUENTA DE ENTRADA / PREPARADO...";
        else if (seq.isPlaying() && seq.isSongMode() && seq.isSilent()) message += es("FUERA DE LA CANCIÓN");
        else if (seq.isPlaying()) {
            message += "SONANDO " + letter(seq.currentPattern());
            if (!seq.isSongMode() && seq.currentPattern() != seq.requestedPattern()) message += es(" / CAMBIO AL PRÓXIMO COMPÁS");
        } else if (seq.followsHost()) message += !seq.isArmed() ? "PAUSA LOCAL / PULSA SEGUIR DAW"
            : seq.hostAvailable() ? "ESPERANDO PLAY DEL DAW" : "ESPERANDO TEMPO DEL DAW";
        else message += "DETENIDO / MARCA PASOS Y PULSA PLAY";
        g.setColour(dragMessage.isNotEmpty() ? mint : muted);
        g.drawText(dragMessage.isNotEmpty() ? dragMessage : message, 18, 95, 416, 24, juce::Justification::centredLeft);
        for (int step = 0; step < 16; ++step) {
            const bool active = playheadAt(step);
            g.setColour(active ? mint : muted);
            g.drawText(active ? ">" + juce::String(step + 1) : juce::String(step + 1),
                gridLeft + step * cellWidth(), 124, cellWidth() - 5, 22, juce::Justification::centred);
        }
    }
private:
    static constexpr int gridLeft = 170;
    audio::AudioEngine& engine;
    juce::TextButton close{"CERRAR"}, play{"PLAY"};
    juce::TextButton record{"REC MIDI"}, exportMidi{"EXPORT MIDI"}, exportWav{"EXPORT WAV"}, copy, clear;
    juce::ToggleButton metronome, countIn{"Cuenta de entrada"};
    juce::Slider clickLevel;
    SongStrip song{engine};
    int bank = 0, pressedPad = 0, exportPercent = -1;
    juce::ToggleButton quantize{"Quantize 1/16"};
    std::array<juce::TextButton, 4> patterns;
    std::array<StepButton, 256> steps;
    std::array<PadRowLabel, 16> rows;
    juce::Slider bpm, swing;
    juce::ComboBox clock;
    audio::PatternSequencer::Cell dragged;
    juce::String dragMessage;
    int cellWidth() const { return (getWidth() - gridLeft - 13) / 16; }
    bool playheadAt(int step) const {
        const auto& seq = engine.sequencer;
        return seq.isPlaying() && !seq.isSilent() && seq.currentPattern() == seq.requestedPattern() && seq.currentStep() == step;
    }
    void showExportMenu() {
        if (exportPercent >= 0) { if (onCancelExport) onCancelExport(); return; }
        const int pattern = engine.sequencer.requestedPattern(); const bool hasSong = engine.sequencer.song().length > 0;
        juce::PopupMenu menu, mix, pads;
        for (int i = 1; i <= audio::PatternSequencer::maxRepeats; ++i) {
            const auto label = juce::String(i) + (i == 1 ? " vuelta" : " vueltas"); mix.addItem(100 + i, label); pads.addItem(200 + i, label);
        }
        menu.addItem(1, es("Canción: mezcla con efectos"), hasSong); menu.addItem(2, es("Canción: un archivo por pad, sin efectos"), hasSong);
        menu.addSeparator();
        const auto name = es("Patrón ") + patterns[pattern].getButtonText();
        menu.addSubMenu(name + ": mezcla con efectos", mix); menu.addSubMenu(name + ": un archivo por pad, sin efectos", pads);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(exportWav), [safe = juce::Component::SafePointer<SequencerPanel>(this), pattern](int chosen) {
            if (!safe || chosen == 0 || !safe->onExportWav) return;
            if (chosen < 100) safe->onExportWav(-1, 1, chosen == 2); else safe->onExportWav(pattern, chosen % 100, chosen >= 200);
        });
    }
    void addStep(int pad, int step) {
        auto& button = steps[pad * 16 + step]; addAndMakeVisible(button);
        button.setClickingTogglesState(true);
        button.setName("Pad " + juce::String(pad + 1) + ", paso " + juce::String(step + 1));
        button.onClick = [this, pad, step] {
            engine.editSteps({{engine.sequencer.requestedPattern(), bank * 16 + pad, step, steps[pad * 16 + step].getToggleState(), {}}});
            refresh();
        };
        button.onVelocityStart = [this, pad, step] {
            dragged = engine.sequencer.cell(engine.sequencer.requestedPattern(), bank * 16 + pad, step);
        };
        button.onVelocity = [this](int velocity) {
            auto next = dragged; next.hit = audio::PatternSequencer::withVelocity(next.hit, velocity);
            engine.sequencer.setCell(next);
            dragMessage = "VELOCIDAD / PAD " + juce::String(next.pad % 16 + 1) + " / PASO " + juce::String(next.step + 1) + ": " + juce::String(velocity);
            refresh();
        };
        // The whole gesture is one Undo operation.
        button.onVelocityEnd = [this] { dragMessage.clear(); engine.rememberStepEdit({dragged}); refresh(); };
    }
    void timerCallback() override { if (isShowing()) refresh(); }
    void refresh() {
        auto& seq = engine.sequencer;
        record.setToggleState(seq.isRecording(), juce::dontSendNotification);
        record.setButtonText(seq.isRecording() ? "STOP MIDI REC" : "REC MIDI");
        quantize.setToggleState(seq.isQuantized(), juce::dontSendNotification);
        const bool host = seq.followsHost();
        clock.setSelectedId(host ? 2 : 1, juce::dontSendNotification);
        play.setButtonText(host ? (seq.isArmed() ? "PAUSA LOCAL" : "SEGUIR DAW") : (seq.isPlaying() ? "STOP PATTERN" : "PLAY"));
        bpm.setEnabled(!host); bpm.setRange(host ? 1 : 40, host ? 1000 : 240, host ? 0.01 : 1);
        if (!bpm.isMouseButtonDown(true)) bpm.setValue(seq.effectiveBpm(), juce::dontSendNotification);
        if (!swing.isMouseButtonDown(true)) swing.setValue(seq.getSwing(), juce::dontSendNotification);
        for (int p = 0; p < 4; ++p) patterns[p].setToggleState(p == seq.requestedPattern(), juce::dontSendNotification);
        metronome.setToggleState(engine.metronome.load(), juce::dontSendNotification); countIn.setToggleState(engine.countIn.load(), juce::dontSendNotification);
        metronome.setEnabled(!host); countIn.setEnabled(!host); clickLevel.setEnabled(!host);
        if (!clickLevel.isMouseButtonDown(true)) clickLevel.setValue(engine.metronomeLevel.load(), juce::dontSendNotification);
        song.refresh();
        const auto names = engine.getPadNames();
        for (int pad = 0; pad < 16; ++pad) {
            rows[pad].show(pad, names[bank * 16 + pad]);
            for (int step = 0; step < 16; ++step) {
                const auto cell = seq.cell(seq.requestedPattern(), bank * 16 + pad, step);
                steps[pad * 16 + step].show(cell.enabled, audio::PatternSequencer::velocity(cell.hit), step % 4 == 0, playheadAt(step));
            }
        }
        repaint();
    }
};
}
