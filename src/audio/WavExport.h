#pragma once
#include "AudioEngine.h"
#include <memory>
namespace studiosp::audio {
// A frozen copy of everything that sounds. Rendering never touches the live engine.
struct ExportSource {
    std::array<model::PadData, AudioEngine::NUM_PADS> pads;
    PatternSequencer::State sequence;
    float gain = 0.8f, cutoff = 20000, drive = 0, delayMix = 0;
    int delayDivision = 0;
    double rate = 48000;
};
struct ExportControl {
    std::function<void(double)> progress; // 0 to 1
    std::function<bool()> cancelled;
    bool stop() const { return cancelled && cancelled(); }
};
// pattern -1 exports the song; otherwise that pattern, repeated.
inline ExportSource captureForExport(const AudioEngine& engine, int pattern, int repeats = 1) {
    ExportSource source; const juce::ScopedLock guard(engine.mutex);
    source.pads = engine.pads; source.sequence = engine.sequencer.snapshot();
    source.sequence.bpm = engine.sequencer.effectiveBpm(); // Follows the DAW tempo while synchronized.
    source.gain = engine.gain; source.cutoff = engine.cutoff; source.drive = engine.drive;
    source.delayMix = engine.delayMix; source.delayDivision = engine.delayDivision; source.rate = engine.getSampleRate();
    if (pattern >= 0) {
        source.sequence.song = {}; source.sequence.song.length = 1;
        source.sequence.song.sections[0] = {static_cast<uint8_t>(juce::jlimit(0, 3, pattern)),
            static_cast<uint8_t>(juce::jlimit(1, PatternSequencer::maxRepeats, repeats))};
    }
    source.sequence.songMode = true; source.sequence.songLoop = false;
    return source;
}
// Pads with a sample and at least one step in the exported material.
inline std::vector<int> exportedPads(const ExportSource& source) {
    std::vector<int> result;
    for (int pad = 0; pad < AudioEngine::NUM_PADS; ++pad) {
        bool used = false;
        for (int i = 0; i < source.sequence.song.length; ++i) used = used || source.sequence.rows[source.sequence.song.sections[i].pattern][pad] != 0;
        if (used && source.pads[pad].hasSample()) result.push_back(pad);
    }
    return result;
}
using StemBuffers = std::array<juce::AudioBuffer<float>, AudioEngine::NUM_PADS>;
// Returns an error message, or an empty string.
inline juce::String renderExport(const ExportSource& source, StemBuffers* stems, const ExportControl& control,
                                 const std::function<bool(const juce::AudioBuffer<float>&)>& write) {
    if (exportedPads(source).empty()) return "No hay pasos con samples para exportar.";
    if (source.sequence.bpm < 40 || source.sequence.bpm > 240) return "Para exportar, el tempo debe estar entre 40 y 240 BPM.";
    constexpr int blockSize = 512;
    auto engine = std::make_unique<AudioEngine>();
    for (int i = 0; i < AudioEngine::NUM_PADS; ++i) if (source.pads[i].hasSample()) engine->replacePad(i, source.pads[i], false);
    engine->gain = source.gain; engine->cutoff = source.cutoff; engine->drive = source.drive;
    engine->delayMix = source.delayMix; engine->delayDivision = source.delayDivision;
    engine->sequencer.apply(source.sequence); engine->prepareToPlay(source.rate, blockSize);
    if (stems) for (auto& stem : *stems) stem.setSize(2, blockSize);
    engine->stems = stems; engine->sequencer.start();
    juce::AudioBuffer<float> block(2, blockSize); juce::MidiBuffer midi;
    const double rate = engine->getSampleRate();
    const double expected = source.sequence.song.bars() * 4 * 60.0 / source.sequence.bpm * rate;
    const auto quietNeeded = static_cast<int64_t>(source.delayMix > 0.001f && !stems
        ? dsp::TempoDelay::secondsFor(source.delayDivision, source.sequence.bpm) * rate : 0);
    const auto maxTail = static_cast<int64_t>(60 * rate), fade = static_cast<int64_t>(0.05 * rate);
    int64_t position = 0, tail = 0, quiet = 0;
    for (;;) {
        if (control.stop()) return es("Exportación cancelada.");
        if (stems) for (auto& stem : *stems) stem.clear();
        engine->processBlock(block, midi);
        const bool finished = !engine->sequencer.isPlaying();
        if (finished) { // Let one-shots and echoes ring out, with a hard limit.
            const auto shape = [&](juce::AudioBuffer<float>& audio) {
                if (tail + blockSize <= maxTail - fade) return;
                for (int i = 0; i < blockSize; ++i) {
                    const float level = juce::jlimit(0.0f, 1.0f, static_cast<float>(maxTail - tail - i) / static_cast<float>(fade));
                    for (int ch = 0; ch < 2; ++ch) audio.setSample(ch, i, audio.getSample(ch, i) * level);
                }
            };
            shape(block); if (stems) for (auto& stem : *stems) shape(stem);
        }
        if (!write(block)) return "No se pudo escribir el archivo. Revisa el espacio en disco.";
        position += blockSize;
        if (control.progress) control.progress(std::min(0.99, position / std::max(1.0, expected)));
        if (!finished) continue;
        tail += blockSize;
        quiet = engine->activePads.load() == 0 && block.getMagnitude(0, blockSize) < 1.0e-4f ? quiet + blockSize : 0;
        if ((engine->activePads.load() == 0 && quiet >= quietNeeded) || tail >= maxTail) return {};
    }
}
inline std::unique_ptr<juce::AudioFormatWriter> makeWavWriter(const juce::File& file, double rate, int bits) {
    auto stream = file.createOutputStream(); if (!stream) return nullptr;
    juce::WavAudioFormat format;
    std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(), rate, 2, bits, {}, 0));
    if (writer) stream.release(); // The writer owns it now.
    return writer;
}
// The target is replaced only once the whole render has been written.
inline juce::String exportMix(const ExportSource& source, const juce::File& target, const ExportControl& control = {}) {
    juce::TemporaryFile temporary(target);
    {
        auto writer = makeWavWriter(temporary.getFile(), source.rate, 24);
        if (!writer) return "No se pudo crear el archivo WAV en esa carpeta.";
        const auto error = renderExport(source, nullptr, control, [&](const juce::AudioBuffer<float>& block) {
            return writer->writeFromAudioSampleBuffer(block, 0, block.getNumSamples());
        });
        if (error.isNotEmpty()) return error;
        if (!writer->flush()) return "No se pudo terminar de escribir el archivo.";
    }
    return temporary.overwriteTargetFileWithTemporary() ? juce::String{} : juce::String("No se pudo reemplazar el archivo de destino.");
}
// 32-bit float files, before the global effects, all starting at bar 1. The folder must not exist yet.
inline juce::String exportStems(const ExportSource& source, const juce::File& folder, const ExportControl& control = {}) {
    if (folder.exists()) return "La carpeta de destino ya existe.";
    const auto pads = exportedPads(source);
    if (pads.empty()) return "No hay pasos con samples para exportar.";
    if (!folder.createDirectory().wasOk()) return "No se pudo crear la carpeta de destino.";
    juce::String error;
    {
        std::vector<std::unique_ptr<juce::AudioFormatWriter>> writers;
        for (int pad : pads) {
            const auto name = juce::File::createLegalFileName("Banco " + juce::String(pad / 16 + 1) + " - Pad " + juce::String(pad % 16 + 1).paddedLeft('0', 2)
                + " - " + juce::String::fromUTF8(source.pads[pad].sampleName.c_str()).substring(0, 60).trim() + ".wav");
            writers.push_back(makeWavWriter(folder.getChildFile(name), source.rate, 32));
            if (!writers.back()) { error = "No se pudo crear un archivo WAV en esa carpeta."; break; }
        }
        if (error.isEmpty()) {
            auto stems = std::make_unique<StemBuffers>();
            error = renderExport(source, stems.get(), control, [&](const juce::AudioBuffer<float>&) {
                for (size_t i = 0; i < pads.size(); ++i) {
                    const auto& stem = (*stems)[static_cast<size_t>(pads[i])];
                    if (!writers[i]->writeFromAudioSampleBuffer(stem, 0, stem.getNumSamples())) return false;
                }
                return true;
            });
        }
    }
    if (error.isNotEmpty()) folder.deleteRecursively(); // Created above, so it only holds this partial export.
    return error;
}
}
