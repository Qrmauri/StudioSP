#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <array>
#include <cmath>
namespace studiosp::audio {
// Audio thread only. Clicks are mixed after every capture and never allocate.
class Metronome {
public:
    void beginBlock() { pending = 0; }
    void schedule(int sample, bool strong) {
        if (pending < static_cast<int>(clicks.size())) clicks[static_cast<size_t>(pending++)] = {sample, strong};
    }
    void stop() { left = 0; pending = 0; }
    void render(juce::AudioBuffer<float>& output, float level, double rate) {
        if (left == 0 && pending == 0) return;
        int next = 0;
        for (int i = 0; i < output.getNumSamples(); ++i) {
            while (next < pending && clicks[static_cast<size_t>(next)].sample == i) {
                accent = clicks[static_cast<size_t>(next++)].accent; age = 0;
                left = length = std::max(1, static_cast<int>(rate * 0.03));
            }
            if (left == 0) continue;
            const double seconds = age++ / rate, envelope = static_cast<double>(left) / length;
            const auto value = static_cast<float>(std::sin(juce::MathConstants<double>::twoPi * (accent ? 1760 : 1175) * seconds)
                * envelope * envelope * (accent ? 0.7 : 0.45)) * level;
            for (int ch = 0; ch < output.getNumChannels(); ++ch) output.addSample(ch, i, value);
            --left;
        }
    }
private:
    struct Click { int sample = 0; bool accent = false; };
    std::array<Click, 16> clicks{};
    int pending = 0, left = 0, length = 1, age = 0;
    bool accent = false;
};
}
