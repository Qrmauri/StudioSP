#include "TestSupport.h"
#include "PluginProcessor.h"
#include "audio/PatternMidi.h"
#include "audio/WavExport.h"
#include "model/Autosave.h"
#include <chrono>
#include <thread>

using namespace studiosp;
using Sequencer = audio::PatternSequencer;

static model::PadData makeTone(float value, int length) {
    model::PadData pad; pad.audioData.setSize(1, length);
    for (int i = 0; i < length; ++i) pad.audioData.setSample(0, i, value);
    pad.endSample = pad.loopEndSample = length; pad.fadeInMs = pad.fadeOutMs = 0; return pad;
}
static Sequencer::Song makeSong(std::initializer_list<Sequencer::Section> parts) {
    Sequencer::Song song; for (auto part : parts) song.sections[static_cast<size_t>(song.length++)] = part; return song;
}
static juce::MemoryBlock toBytes(const juce::ValueTree& tree) {
    juce::MemoryOutputStream stream; tree.writeToStream(stream); return stream.getMemoryBlock();
}

static void testInterpolator() {
    // The definition the fast kernel must reproduce, tap by tap.
    const auto reference = [](const std::vector<float>& data, double position, double ratio) {
        constexpr double pi = 3.14159265358979323846;
        const auto centre = static_cast<int>(std::floor(position)); const double cutoff = 1.0 / std::max(1.0, ratio); double sum = 0, weights = 0;
        for (int tap = -15; tap <= 16; ++tap) {
            const int index = centre + tap; if (index < 0 || index >= static_cast<int>(data.size())) continue;
            const double distance = index - position, w = (distance + 16) / 32, x = pi * distance * cutoff;
            const double weight = cutoff * (std::abs(x) < 1e-12 ? 1 : std::sin(x) / x) * (0.42 - 0.5 * std::cos(2 * pi * w) + 0.08 * std::cos(4 * pi * w));
            sum += data[static_cast<size_t>(index)] * weight; weights += weight;
        }
        return std::abs(weights) > 1e-9 ? static_cast<float>(sum / weights) : 0.0f;
    };
    juce::Random random(5); std::vector<float> noise(200); for (auto& value : noise) value = random.nextFloat() * 2 - 1;
    float worst = 0;
    for (double ratio : {0.25, 0.9, 1.0, 1.0001, 1.4983, 2.0, 7.3})
        for (double position = 0; position < 199.5; position += 0.3701) for (double fraction : {0.0, 1e-13, 1e-7, 2e-4, 0.5, 0.9999999}) {
            const double at = std::floor(position) + (fraction == 0.5 ? position - std::floor(position) : fraction);
            worst = std::max(worst, std::abs(reference(noise, at, ratio) - audio::dsp::SincInterpolator::interpolate(noise.data(), 200, at, ratio)));
        }
    require(worst < 1e-6f, "The fast interpolator must sound identical to its definition");
}
static void testBanks() {
    auto processor = std::make_unique<StudioSPProcessor>(); auto& engine = processor->engine;
    processor->prepareToPlay(48000, 256); engine.gain = 1;
    engine.replacePad(63, makeTone(0.25f, 48000), false);
    juce::AudioBuffer<float> block(2, 256); juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 99, 1.0f), 0); processor->processBlock(block, midi);
    require(std::abs(block.getSample(0, 100) - 0.25f) < 1e-5f && engine.activePads.load() == uint64_t{1} << 63,
        "MIDI note 99 must play the last pad of bank 4");
    engine.panic(); for (int i = 0; i < 4; ++i) processor->processBlock(block, midi);
    engine.sequencer.setStep(2, 40, 7, true); engine.editSong(makeSong({{2, 3}, {0, 16}})); engine.sequencer.setSongMode(true);
    engine.metronome = true; engine.metronomeLevel = 0.25f;
    juce::MemoryBlock saved; processor->getStateInformation(saved); auto restored = std::make_unique<StudioSPProcessor>();
    require(restored->restoreState(saved.getData(), static_cast<int>(saved.getSize())), "A 64-pad project must load");
    require(restored->engine.getPad(63).hasSample() && restored->engine.sequencer.row(2, 40) == 128
        && restored->engine.sequencer.song() == makeSong({{2, 3}, {0, 16}}) && restored->engine.sequencer.isSongMode()
        && restored->engine.metronome.load() && restored->engine.metronomeLevel.load() == 0.25f, "Banks, song and metronome must persist");
    const auto midiFile = audio::makePatternMidi(engine.sequencer.snapshot(), 2, 120); bool note76 = false;
    for (int i = 0; i < midiFile.getTrack(0)->getNumEvents(); ++i) {
        const auto& message = midiFile.getTrack(0)->getEventPointer(i)->message; if (message.isNoteOn()) note76 = message.getNoteNumber() == 76;
    }
    require(note76, "MIDI export must include the other banks");

    // Exact shape of a 0.4 file: version 1, 16 pads, 152 and 6148 byte blocks, none of the new properties.
    auto source = std::make_unique<StudioSPProcessor>();
    source->engine.replacePad(5, makeTone(0.5f, 100), false); source->engine.editSteps({{1, 5, 3, true, Sequencer::withVelocity({}, 77)}});
    juce::MemoryBlock current; source->getStateInformation(current);
    auto old = juce::ValueTree::readFromData(current.getData(), current.getSize());
    while (old.getNumChildren() > 16) old.removeChild(16, nullptr);
    old.setProperty("version", 1, nullptr);
    for (const auto* name : {"song", "songMode", "songLoop", "metronome", "countIn", "metronomeLevel"}) old.removeProperty(name, nullptr);
    const auto shrink = [&old](const char* name, size_t header, size_t bytesPerPad) {
        const auto property = old[name]; const auto* data = static_cast<const char*>(property.getBinaryData()->getData());
        juce::MemoryBlock small(data, header);
        for (size_t p = 0; p < 4; ++p) small.append(data + header + p * 64 * bytesPerPad, 16 * bytesPerPad);
        old.setProperty(name, small, nullptr); return small.getSize();
    };
    require(shrink("sequencer", 24, 2) == 152 && shrink("sequencerMidi", 4, 96) == 6148, "The compatibility fixture must match 0.4 files");
    const auto bytes = toBytes(old);
    require(restored->restoreState(bytes.getData(), static_cast<int>(bytes.getSize())), "0.4 projects must open");
    require(restored->engine.getPad(5).audioData.getSample(0, 50) == 0.5f && !restored->engine.getPad(63).hasSample()
        && restored->engine.sequencer.row(1, 5) == 8 && Sequencer::velocity(restored->engine.sequencer.cell(1, 5, 3).hit) == 77
        && restored->engine.sequencer.row(2, 40) == 0 && restored->engine.sequencer.song().length == 0 && !restored->engine.sequencer.isSongMode(),
        "0.4 projects must land in bank 1 and clear everything else");
    old.setProperty("version", 2, nullptr); const auto broken = toBytes(old);
    require(!restored->restoreState(broken.getData(), static_cast<int>(broken.getSize())), "Inconsistent pad counts must be rejected");

    source->engine.replacePad(16, makeTone(0.5f, 1600), false);
    require(source->engine.chopPad(16, 16, nullptr, 16) && source->engine.getPad(31).startSample == 1500 && source->engine.getPad(5).endSample == 100
        && source->engine.history(false) && !source->engine.getPad(31).hasSample(), "Chop must stay inside the visible bank");
    require(!source->engine.chopPad(16, 16, nullptr, 56), "Chop must never run past the last pad");
}

static void testLoad() {
    // Worst case: 64 pitched stereo voices with every effect and a full pattern.
    auto engine = std::make_unique<audio::AudioEngine>(); engine->prepareToPlay(48000, 256);
    model::PadData pad; pad.audioData.setSize(2, 48000);
    for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < 48000; ++i) pad.audioData.setSample(ch, i, 0.01f * std::sin(i * 0.05f));
    pad.endSample = pad.loopEndSample = 48000; pad.mode = model::PlaybackMode::Loop; pad.pitchSemitones = 7;
    for (int i = 0; i < 64; ++i) { engine->replacePad(i, pad, false); engine->enqueue(i, true); }
    engine->drive = 0.5f; engine->delayMix = 0.5f; engine->cutoff = 5000; engine->metronome = true;
    for (int i = 0; i < 16; ++i) engine->sequencer.setStep(1, i, i, true);
    engine->sequencer.start();
    juce::AudioBuffer<float> block(2, 256); juce::MidiBuffer midi; engine->processBlock(block, midi);
    require(engine->activePads.load() == ~uint64_t{0}, "All 64 pads must sound together");
    audioAllocations = audioDeletes = 0; auditingAudio = true;
    const auto begin = std::chrono::steady_clock::now();
    for (int i = 0; i < 375; ++i) engine->processBlock(block, midi); // Two seconds of audio.
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count(); auditingAudio = false;
    require(audioAllocations == 0 && audioDeletes == 0, "64 voices must not allocate in the callback");
    for (int i = 0; i < 64; ++i) { auto plain = pad; plain.pitchSemitones = 0; engine->replacePad(i, plain, false); }
    engine->panic(); for (int i = 0; i < 10; ++i) engine->processBlock(block, midi);
    const auto idleBegin = std::chrono::steady_clock::now(); for (int i = 0; i < 375; ++i) engine->processBlock(block, midi);
    const double idle = std::chrono::duration<double>(std::chrono::steady_clock::now() - idleBegin).count();
    for (int i = 0; i < 64; ++i) engine->enqueue(i, true);
    engine->processBlock(block, midi); const auto plainBegin = std::chrono::steady_clock::now(); for (int i = 0; i < 375; ++i) engine->processBlock(block, midi);
    const double plain = std::chrono::duration<double>(std::chrono::steady_clock::now() - plainBegin).count();
    std::cout << "CPU de un nucleo. Sin voces: " << idle * 50 << " %. 64 voces: " << plain * 50 << " %. 64 voces con pitch: " << seconds * 50 << " %\n";
}

static void testSong() {
    auto seq = std::make_unique<Sequencer>(); std::vector<std::pair<int64_t, uint64_t>> hits; int64_t clock = 0; int finishes = 0;
    const auto run = [&](int64_t samples) {
        while (samples > 0) {
            const int count = static_cast<int>(std::min<int64_t>(samples, 700));
            seq->process(count, 48000, [](int, int) {}, [&](int at, uint64_t down, uint64_t) {
                if (down) hits.push_back({clock + at, down}); if (seq->takeSongFinished()) ++finishes;
            });
            clock += count; samples -= count;
        }
    };
    constexpr int64_t bar = 96000; // 120 BPM at 48 kHz.
    seq->setStep(0, 0, 0, true); seq->setStep(1, 63, 0, true); seq->requestPattern(3);
    seq->setSong(makeSong({{0, 2}, {1, 1}})); seq->setSongMode(true); seq->start(); run(bar * 2 + 10);
    require(seq->currentSection() == 1 && seq->currentPattern() == 1, "The position must report the sounding section");
    run(bar * 3);
    require(hits == std::vector<std::pair<int64_t, uint64_t>>{{0, 1}, {bar, 1}, {bar * 2, uint64_t{1} << 63}}, "The song must play its sections in order, sample accurate");
    require(finishes == 1 && !seq->isPlaying(), "The song must stop once at its end");
    hits.clear(); clock = 0; seq->setSongLoop(true); seq->start(); run(bar * 4 + 10);
    require(hits.size() == 5 && hits[3] == std::pair<int64_t, uint64_t>{bar * 3, 1} && seq->isPlaying(), "A looping song must return to its first section");
    seq->stop(); run(10); seq->setSong({}); hits.clear(); seq->start(); run(bar);
    require(hits.empty() && !seq->isPlaying(), "An empty song must stop without playing");

    // The host position decides the section, including jumps.
    seq->setSongLoop(false); seq->setSong(makeSong({{0, 2}, {1, 1}})); seq->setHostSync(true);
    const auto hostHit = [&](double ppq) {
        uint64_t heard = 0; seq->beginBlock({true, true, 120, ppq}, 64, 48000);
        seq->process(64, 48000, [](int, int) {}, [&](int, uint64_t down, uint64_t) { heard |= down; }); return heard;
    };
    require(hostHit(8) == uint64_t{1} << 63 && hostHit(4) == 1 && hostHit(12) == 0 && hostHit(-4) == 0 && hostHit(0) == 1,
        "DAW seeks must land on the right section and stay silent outside the song");

    auto engine = std::make_unique<audio::AudioEngine>();
    engine->editSong(makeSong({{0, 4}})); engine->editSong(makeSong({{0, 4}})); engine->editSong(makeSong({{0, 4}, {2, 1}}));
    require(engine->history(false) && engine->sequencer.song() == makeSong({{0, 4}}) && engine->history(false) && engine->sequencer.song().length == 0
        && !engine->history(false) && engine->history(true) && engine->sequencer.song() == makeSong({{0, 4}}), "Song edits must support Undo and Redo");

    // Loop pads would never end on their own.
    engine->prepareToPlay(48000, 512); auto loop = makeTone(0.2f, 4800); loop.mode = model::PlaybackMode::Loop; engine->replacePad(0, loop, false);
    engine->sequencer.setStep(0, 0, 0, true); engine->editSong(makeSong({{0, 1}})); engine->sequencer.setSongMode(true); engine->sequencer.start();
    juce::AudioBuffer<float> block(2, 512); juce::MidiBuffer midi;
    for (int i = 0; i < 100; ++i) engine->processBlock(block, midi);
    require(engine->activePads.load() == 1, "A loop pad must sound during the song");
    for (int i = 0; i < 95; ++i) engine->processBlock(block, midi);
    require(engine->activePads.load() == 0, "Loop pads must stop at the end of the song");
}

static void testMetronome() {
    auto engine = std::make_unique<audio::AudioEngine>(); engine->prepareToPlay(48000, 500);
    juce::AudioBuffer<float> block(2, 500); juce::MidiBuffer midi; engine->metronomeLevel = 1;
    const auto clicks = [&](int samples) {
        std::vector<int> starts; bool sounding = false; int silence = 1000;
        for (int start = 0; start < samples; start += 500) {
            engine->processBlock(block, midi);
            for (int i = 0; i < 500; ++i) {
                if (std::abs(block.getSample(0, i)) > 1e-4f) { if (!sounding && silence > 500) starts.push_back(start + i); sounding = true; silence = 0; }
                else { ++silence; if (silence > 500) sounding = false; }
            }
        }
        return starts;
    };
    engine->sequencer.start(); require(clicks(24000).empty(), "The metronome must be silent when disabled");
    engine->panic(); clicks(1000); engine->metronome = true; engine->sequencer.start(); engine->startResampling(3);
    const auto beats = clicks(96000);
    require(beats.size() == 4 && beats[1] - beats[0] == 24000 && beats[3] - beats[2] == 24000, "The metronome must click on every beat");
    engine->requestStopResampling(); engine->processBlock(block, midi); require(engine->finishResampling(), "Capture must finish");
    require(engine->getPad(3).audioData.range(0, 90000).high == 0, "Clicks must not enter RESAMPLE");
    require(engine->rescueRecentAudio().audioData.range(0, 90000).high == 0, "Clicks must not enter RESCATAR");
    engine->sequencer.stop(); engine->processBlock(block, midi); engine->metronome = false;

    // Count-in: one bar of clicks, nothing played or recorded, then bar 1.
    auto& seq = engine->sequencer; engine->replacePad(0, makeTone(0.9f, 10), false); seq.setStep(0, 0, 0, true);
    engine->setPatternRecording(true); seq.start(true); engine->processBlock(block, midi);
    require(seq.isCountingIn(), "Recording must count in first");
    midi.addEvent(juce::MidiMessage::noteOn(1, 40, 1.0f), 0); engine->processBlock(block, midi); midi.clear();
    require(seq.row(0, 4) == 0, "Notes played during the count-in must not be recorded");
    for (int i = 0; i < 188; ++i) engine->processBlock(block, midi); // 95000 samples: 1000 before bar 1.
    require(seq.isCountingIn() && engine->activePads.load() == 0, "Steps must wait for bar 1");
    midi.addEvent(juce::MidiMessage::noteOn(1, 41, 1.0f), 0); engine->processBlock(block, midi); midi.clear();
    require(seq.row(0, 5) == 1, "A slightly early downbeat must be kept on step 1");
    int extra = 0;
    for (int i = 0; i < 20; ++i) seq.process(500, 48000, [](int, int) {}, [&](int, uint64_t down, uint64_t) { if (down & 32) ++extra; });
    require(extra == 0 && !seq.isCountingIn(), "The early downbeat must not sound twice");
}

static void testExport() {
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("StudioSP-export-" + juce::Uuid().toString());
    folder.createDirectory();
    auto engine = std::make_unique<audio::AudioEngine>(); engine->prepareToPlay(48000, 512); engine->gain = 1;
    engine->replacePad(0, makeTone(0.25f, 200), false); auto loud = makeTone(0.8f, 200); loud.volume = 2; loud.sampleName = "Caja/1"; engine->replacePad(20, loud, false);
    engine->replacePad(30, makeTone(0.5f, 200), false); // Loaded but unused.
    engine->sequencer.setBpm(240); engine->sequencer.setStep(0, 0, 0, true); engine->sequencer.setStep(1, 20, 4, true);
    engine->sequencer.setSong(makeSong({{0, 2}, {1, 1}})); engine->metronome = true; engine->delayMix = 0.5f; engine->delayDivision = 1;
    const auto read = [](const juce::File& file, int& bits) {
        juce::AudioFormatManager formats; formats.registerBasicFormats(); juce::AudioBuffer<float> audio;
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file)); require(reader != nullptr, "Exported WAV must be readable");
        bits = static_cast<int>(reader->bitsPerSample); audio.setSize(2, static_cast<int>(reader->lengthInSamples));
        reader->read(&audio, 0, audio.getNumSamples(), 0, true, true); return audio;
    };
    constexpr int bar = 48000; int bits = 0; const auto target = folder.getChildFile("mezcla.wav");
    require(audio::exportMix(audio::captureForExport(*engine, -1), target).isEmpty(), "The song must export");
    const auto mix = read(target, bits);
    require(bits == 24 && std::abs(mix.getSample(0, 100) - 0.25f) < 1e-4f && std::abs(mix.getSample(0, 12100) - 0.125f) < 1e-4f
        && std::abs(mix.getSample(0, bar + 100) - 0.25536f) < 1e-4f && mix.getMagnitude(0, bar * 2 + 12000, 200) > 0.98f && mix.getMagnitude(0, mix.getNumSamples()) < 0.989f,
        "The mix must contain sections, echoes and peak protection at their exact position");
    require(mix.getMagnitude(0, 24000 + 300, 100) < 0.05f && mix.getNumSamples() > bar * 3, "The metronome must not be exported and the tail must be kept");

    // Exactly what the live engine plays.
    engine->metronome = false; engine->sequencer.setSongMode(true); engine->sequencer.start();
    juce::AudioBuffer<float> block(2, 512); juce::MidiBuffer midi; float difference = 0;
    for (int start = 0; start + 512 < bar * 3; start += 512) {
        engine->processBlock(block, midi);
        for (int i = 0; i < 512; ++i) difference = std::max(difference, std::abs(block.getSample(0, i) - mix.getSample(0, start + i)));
    }
    require(difference < 1e-5f, "The exported mix must match live playback"); engine->panic(); engine->processBlock(block, midi);

    const auto stemFolder = folder.getChildFile("pads");
    require(audio::exportStems(audio::captureForExport(*engine, -1), stemFolder).isEmpty(), "Stems must export");
    const auto files = stemFolder.findChildFiles(juce::File::findFiles, false, "*.wav");
    require(files.size() == 2, "Only sounding pads must produce a file");
    const auto snare = read(stemFolder.getChildFile("Banco 2 - Pad 05 - Caja1.wav"), bits);
    require(bits == 32 && snare.getMagnitude(0, bar * 2 + 12000) == 0 && std::abs(snare.getSample(0, bar * 2 + 12100) - 1.6f) < 1e-4f
        && snare.getMagnitude(bar * 2 + 13000, 2000) == 0, "Stems must stay aligned, unclipped and free of global effects");
    require(audio::exportStems(audio::captureForExport(*engine, -1), stemFolder).isNotEmpty() && files[0].existsAsFile(), "Existing folders must never be overwritten");

    require(audio::exportMix(audio::captureForExport(*engine, 0, 4), folder.getChildFile("patron.wav")).isEmpty(), "A single pattern must export");
    const auto pattern = read(folder.getChildFile("patron.wav"), bits);
    require(std::abs(pattern.getSample(0, bar * 3 + 100) - 0.25f) < 0.01f, "Pattern export must repeat the requested number of times");
    const auto before = target.getSize(); audio::ExportControl control; int calls = 0; control.cancelled = [&] { return ++calls > 20; };
    require(audio::exportMix(audio::captureForExport(*engine, 0, 16), target, control).isNotEmpty() && target.getSize() == before
        && folder.getNumberOfChildFiles(juce::File::findFiles) == 2, "Cancelling must keep the previous file and leave nothing behind");
    calls = 0; require(audio::exportStems(audio::captureForExport(*engine, 0, 16), folder.getChildFile("otra"), control).isNotEmpty()
        && !folder.getChildFile("otra").exists(), "Cancelled stems must remove their partial folder");
    require(audio::exportMix(audio::captureForExport(*engine, 3), folder.getChildFile("vacio.wav")).isNotEmpty(), "An empty pattern must explain itself");
    folder.deleteRecursively();
}

static void testProtection() {
    auto processor = std::make_unique<StudioSPProcessor>(); auto& engine = processor->engine;
    require(!processor->hasUnsavedChanges(), "A fresh project has nothing to save");
    engine.sequencer.requestPattern(2); engine.metronome = true; require(!processor->hasUnsavedChanges(), "Looking at another pattern is not a change");
    engine.editSteps({{0, 50, 1, true, {}}}); require(processor->hasUnsavedChanges(), "Steps in any bank count as changes");
    engine.history(false); require(!processor->hasUnsavedChanges(), "Undoing the only step leaves nothing to save");
    const juce::File file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("beat.studiosp");
    engine.gain = 0.5f; require(processor->hasUnsavedChanges(), "The master level counts as a change");
    processor->markSaved(file, engine.projectFingerprint()); require(!processor->hasUnsavedChanges() && processor->getProjectFile() == file, "Saving must clear the change mark");
    juce::MemoryBlock session, shared; engine.editSong(makeSong({{1, 2}})); processor->writeState(session, true); processor->writeState(shared, false);
    require(!juce::ValueTree::readFromData(shared.getData(), shared.getSize()).hasProperty("sessionFile"), "Shared project files must not contain local paths");
    auto next = std::make_unique<StudioSPProcessor>(); next->setStateInformation(session.getData(), static_cast<int>(session.getSize()));
    require(next->getProjectFile() == file && next->hasUnsavedChanges(), "A reopened session must remember its file and pending changes");
    next->setStateInformation(shared.getData(), static_cast<int>(shared.getSize())); require(!next->hasUnsavedChanges(), "State owned by a DAW starts clean");
    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Standalone); auto inherited = std::make_unique<StudioSPProcessor>();
    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Undefined);
    inherited->setStateInformation(shared.getData(), static_cast<int>(shared.getSize())); require(inherited->hasUnsavedChanges(), "Sessions left by older versions must ask before being discarded");

    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("StudioSP-autosave-" + juce::Uuid().toString());
    {
        juce::WaitableEvent ready, finish; juce::File other;
        std::thread window([&] { model::Autosave live(folder); live.write(shared); other = live.getFile(); ready.signal(); finish.wait(); });
        ready.wait(); model::Autosave mine(folder); mine.write(session);
        require(mine.findAbandoned().empty(), "Autosaves of open windows must not be offered for recovery");
        finish.signal(); window.join();
        const auto abandoned = mine.findAbandoned(); require(abandoned.size() == 1 && abandoned[0] == other, "An autosave left behind must be offered");
        mine.discard(); require(!mine.getFile().exists(), "A clean exit must remove its autosave");
    }
    const auto recents = folder.getChildFile("recent.json");
    for (int i = 0; i < 12; ++i) model::addRecentProject(recents, folder.getChildFile(juce::String(i) + ".studiosp"));
    model::addRecentProject(recents, folder.getChildFile("5.studiosp")); const auto list = model::readRecentProjects(recents);
    require(list.size() == 10 && list[0].getFileName() == "5.studiosp" && list[1].getFileName() == "11.studiosp", "Recents must keep ten unique projects, newest first");
    folder.deleteRecursively();
}

void runV05Tests() { testInterpolator(); testBanks(); testLoad(); testSong(); testMetronome(); testExport(); testProtection(); std::cout << "StudioSP 0.5 engine tests passed\n"; }
