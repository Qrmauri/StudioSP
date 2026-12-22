#include "TestSupport.h"
#include "PluginProcessor.h"
#include "ui/PadKeys.h"
#include "ui/StepButton.h"

using namespace studiosp;
using Delay = audio::dsp::TempoDelay;
using Sequencer = audio::PatternSequencer;

static model::PadData makeImpulse() {
    model::PadData pad; pad.audioData.setSize(1, 32); pad.audioData.writable().clear();
    pad.audioData.setSample(0, 0, 0.5f); pad.endSample = pad.loopEndSample = 32; pad.fadeInMs = pad.fadeOutMs = 0;
    return pad;
}

static void testPadKeys() {
    ui::PadKeys keys; ui::PadKeys::State none{}, z{}; z[0] = true;
    int presses = 0, releases = 0;
    const auto press = [&](int pad) { require(pad == 0, "Only the pressed key may trigger"); ++presses; };
    const auto release = [&](int) { ++releases; };
    keys.update(z, true, press, release);
    keys.update(z, false, press, release); // Ctrl is lifted before Z.
    keys.update(none, false, press, release);
    require(presses == 0 && releases == 0, "Ctrl+Z must never trigger pad 1, whichever key is released first");
    require(keys.update(z, false, press, release) && presses == 1, "A plain Z must still trigger pad 1");
    keys.update(z, true, press, release); keys.update(none, true, press, release);
    require(presses == 1 && releases == 1, "A sounding key must be released even while a modifier is held");
    keys.update(z, false, press, release); keys.releaseAll(release);
    require(presses == 2 && releases == 2, "Losing focus must release sounding keys");
}

static void testDelay() {
    require(Delay::samplesFor(0, 90, 48000) == 18000 && Delay::samplesFor(1, 120, 48000) == 24000
        && Delay::samplesFor(2, 120, 48000) == 12000 && Delay::samplesFor(3, 120, 48000) == 18000
        && Delay::samplesFor(4, 120, 48000) == 6000, "Delay divisions must follow the tempo; fixed stays at 375 ms");
    require(Delay::samplesFor(1, 1, 48000) == 90000 && Delay::samplesFor(1, 0, 48000) == 18000,
        "Extremely slow or invalid tempos must stay inside the delay buffer");
    {
        Delay line; line.prepare(48000); line.setTarget(12000);
        float last = 0, jump = 0;
        for (int i = 0; i < 60000; ++i) {
            if (i == 30000) line.setTarget(17777);
            const float value = line.read(0);
            if (i > 13000) jump = std::max(jump, std::abs(value - last));
            last = value; line.write(0, std::sin(i * 0.01f)); line.advance();
        }
        require(jump < 0.02f, "Changing the delay time must not click");
        line.clear(); require(line.read(0) == 0, "Clearing the delay must silence old audio immediately");
    }
    const auto echoAt = [](audio::AudioEngine& engine, Sequencer::HostPosition host) {
        juce::AudioBuffer<float> block(2, 500); juce::MidiBuffer midi; engine.enqueue(0, true);
        for (int start = 0; start < 60000; start += 500) {
            auditingAudio = true; engine.processBlock(block, midi, 0, host); auditingAudio = false;
            for (int i = 0; i < 500; ++i) if (start + i > 100 && std::abs(block.getSample(0, i)) > 0.4f) return start + i;
        }
        return -1;
    };
    audioAllocations = audioDeletes = 0;
    {
        audio::AudioEngine engine; engine.prepareToPlay(48000, 500); engine.gain = 1; engine.delayMix = 1;
        engine.replacePad(0, makeImpulse(), false); engine.delayDivision = Delay::eighth;
        require(echoAt(engine, {}) == 12000, "The internal BPM must set the echo time");
    }
    {
        audio::AudioEngine engine; engine.prepareToPlay(48000, 500); engine.gain = 1; engine.delayMix = 1;
        engine.replacePad(0, makeImpulse(), false); engine.delayDivision = Delay::eighth;
        engine.sequencer.setHostSync(true);
        juce::AudioBuffer<float> block(2, 500); juce::MidiBuffer midi; engine.processBlock(block, midi, 0, {true, false, 60, 0});
        for (int i = 0; i < 4; ++i) engine.processBlock(block, midi, 0, {true, false, 60, 0});
        require(echoAt(engine, {true, false, 60, 0}) == 24000, "The DAW tempo must set the echo time while synchronized");
    }
    require(audioAllocations == 0 && audioDeletes == 0, "The tempo delay must not allocate in the callback");
    {
        StudioSPProcessor source; require(source.engine.delayDivision.load() == Delay::dottedEighth, "New projects must use a dotted eighth");
        source.engine.delayDivision = Delay::sixteenth; source.engine.gain = 1.2f;
        juce::MemoryBlock saved; source.getStateInformation(saved);
        const auto restore = [](juce::ValueTree tree, StudioSPProcessor& into) {
            juce::MemoryOutputStream bytes; tree.writeToStream(bytes);
            return into.restoreState(bytes.getData(), static_cast<int>(bytes.getDataSize()));
        };
        auto tree = juce::ValueTree::readFromData(saved.getData(), saved.getSize()); StudioSPProcessor target;
        require(restore(tree, target) && target.engine.delayDivision.load() == Delay::sixteenth && target.engine.gain.load() == 1.2f,
            "Delay division and master level must persist");
        tree.setProperty("delayDivision", 99, nullptr);
        require(restore(tree, target) && target.engine.delayDivision.load() == Delay::sixteenth, "Out-of-range divisions must be limited");
        tree.removeProperty("delayDivision", nullptr);
        require(restore(tree, target) && target.engine.delayDivision.load() == Delay::fixed, "Older projects must keep their 375 ms delay");
        target.engine.newProject(); require(target.engine.delayDivision.load() == Delay::dottedEighth, "New Project must restore the default delay");
    }
}

static void testSteps() {
    audio::AudioEngine engine; engine.prepareToPlay(48000, 64); auto& seq = engine.sequencer;
    const auto velocityAt = [&](int pattern, int pad, int step) { return Sequencer::velocity(seq.cell(pattern, pad, step).hit); };
    engine.editSteps({{0, 2, 5, true, Sequencer::withVelocity({}, 64)}});
    require(seq.row(0, 2) == 32 && velocityAt(0, 2, 5) == 64, "Editing a step must store its velocity");
    int heard = 0; seq.start();
    seq.process(96000, 48000, [](int, int) {}, [&](int, uint64_t down, uint64_t) { if (down & 4) heard = juce::roundToInt(seq.eventVelocity(2) * 127); });
    seq.stop(); require(heard == 64, "The edited velocity must reach playback");
    require(engine.history(false) && seq.row(0, 2) == 0 && engine.history(true) && velocityAt(0, 2, 5) == 64, "Steps must support Undo and Redo");

    // One drag is one operation, however many intermediate values it has.
    const auto before = seq.cell(0, 2, 5);
    for (int v : {70, 80, 90}) { auto cell = before; cell.hit = Sequencer::withVelocity(cell.hit, v); seq.setCell(cell); }
    engine.rememberStepEdit({before});
    require(engine.history(false) && velocityAt(0, 2, 5) == 64 && engine.history(true) && velocityAt(0, 2, 5) == 90,
        "A velocity drag must be a single undo operation");

    // Pads and steps share one ordered history.
    engine.replacePad(0, makeImpulse()); engine.editSteps({{0, 0, 0, true, {}}});
    require(engine.history(false) && seq.row(0, 0) == 0 && engine.getPad(0).hasSample(), "The latest operation must be undone first");
    require(engine.history(false) && !engine.getPad(0).hasSample() && seq.row(0, 2) == 32, "Undoing a pad must leave steps alone");
    engine.resetHistory();

    // A recorded take is one operation, and undoing another edit keeps it.
    engine.setPatternRecording(true); seq.start();
    seq.process(64, 48000, [](int, int) {}, [](int, uint64_t, uint64_t) {});
    seq.recordMidi(4, true, 0.5f); seq.recordMidi(5, true, 0.5f);
    engine.editSteps({{0, 9, 3, true, {}}}); // Drawn while recording.
    seq.stop(); engine.finishTake(); // Any STOP path disarms the sequencer; the editor then closes the take.
    require(engine.history(false) && seq.row(0, 4) == 0 && seq.row(0, 5) == 0 && seq.row(0, 9) == 8,
        "Undo must remove the whole take but keep the step drawn during it");
    require(engine.history(true) && seq.row(0, 4) == 1 && seq.row(0, 5) == 1, "Redo must bring the take back");
    require(engine.history(false) && engine.history(false) && seq.row(0, 9) == 0 && !engine.history(false), "Take and drawn step must be separate operations");

    engine.resetHistory(); engine.copyPattern(0, 0); engine.clearPattern(3); engine.copyPattern(2, 3); engine.editSteps({});
    require(!engine.history(false), "Edits without a visible change must not enter the history");
    engine.editSteps({{1, 7, 7, true, {}}}); engine.copyPattern(0, 1);
    require(seq.row(1, 2) == 32 && velocityAt(1, 2, 5) == 90 && seq.row(1, 7) == 0, "Copy must replace the destination, including velocity");
    require(engine.history(false) && seq.row(1, 2) == 0 && seq.row(1, 7) == 128 && seq.row(0, 2) == 32, "Undo must restore the overwritten pattern only");
    engine.clearPattern(0);
    require(seq.row(0, 2) == 0 && engine.history(false) && velocityAt(0, 2, 5) == 90, "Clearing a pattern must be undoable");

    engine.setPatternRecording(true); seq.start();
    seq.process(64, 48000, [](int, int) {}, [](int, uint64_t, uint64_t) {}); seq.recordMidi(4, true, 0.5f);
    engine.newProject(); engine.finishTake();
    require(!engine.history(false) && seq.row(0, 4) == 0, "An unfinished take must not leak into a new project");
}

static void testStepButton() {
    ui::StepButton button; button.setSize(50, 25); button.setClickingTogglesState(true); button.show(true, 100, false, false);
    int clicks = 0, ends = 0, velocity = 0;
    button.onClick = [&] { ++clicks; }; button.onVelocity = [&](int v) { velocity = v; }; button.onVelocityEnd = [&] { ++ends; };
    const auto event = [&](float y, bool moved) {
        const auto now = juce::Time::getCurrentTime();
        return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), {10, y}, juce::ModifierKeys::leftButtonModifier,
            0, 0, 0, 0, 0, &button, &button, now, {10, 10}, now, 1, moved);
    };
    button.mouseDown(event(10, false)); button.mouseDrag(event(40, true));
    require(velocity == 70, "Dragging down must lower the velocity");
    button.mouseDrag(event(-300, true)); require(velocity == 127, "Velocity must stop at the MIDI maximum");
    button.mouseUp(event(-300, true));
    require(clicks == 0 && ends == 1 && button.getToggleState(), "A velocity drag must not also toggle the step");
}

void runV04Tests() { testPadKeys(); testDelay(); testSteps(); testStepButton(); }
