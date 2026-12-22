#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <algorithm>
#include <cmath>
namespace studiosp::audio::dsp {
// Stereo delay line. Everything except prepare() is allocation-free; clear() is O(1).
class TempoDelay {
public:
    static constexpr int fixed = 0, quarter = 1, eighth = 2, dottedEighth = 3, sixteenth = 4;
    static constexpr double fixedSeconds = 0.375, maxSeconds = 2.0;
    static double secondsFor(int division, double bpm) {
        if (division < quarter || division > sixteenth || !std::isfinite(bpm) || bpm <= 0) return fixedSeconds;
        constexpr double beats[]{1.0, 0.5, 0.75, 0.25};
        double seconds = 60.0 / bpm * beats[division - 1];
        while (seconds > maxSeconds) seconds *= 0.5; // Very slow hosts: stay on the grid and inside the buffer.
        return seconds;
    }
    static int samplesFor(int division, double bpm, double rate) {
        return std::max(1, static_cast<int>(rate * secondsFor(division, bpm)));
    }
    void prepare(double rate) {
        buffer.setSize(2, static_cast<int>(rate * maxSeconds) + 1); buffer.clear();
        fadeLength = std::max(1, static_cast<int>(rate * 0.02));
        position = valid = current = previous = fadeLeft = 0;
    }
    void clear() { valid = 0; }
    // Moving the read position crossfades both taps; further changes wait for the fade.
    void setTarget(int samples) {
        samples = std::clamp(samples, 1, buffer.getNumSamples());
        if (current == 0) { current = samples; return; }
        if (fadeLeft > 0 || samples == current) return;
        previous = current; current = samples; fadeLeft = fadeLength;
    }
    float read(int channel) const {
        const float next = tap(channel, current);
        if (fadeLeft == 0) return next;
        const float old = static_cast<float>(fadeLeft) / static_cast<float>(fadeLength);
        return next + (tap(channel, previous) - next) * old;
    }
    void write(int channel, float value) { buffer.setSample(channel, position, value); }
    void advance() {
        position = (position + 1) % buffer.getNumSamples();
        valid = std::min(valid + 1, buffer.getNumSamples());
        if (fadeLeft > 0) --fadeLeft;
    }
private:
    juce::AudioBuffer<float> buffer;
    int position = 0, valid = 0, current = 0, previous = 0, fadeLeft = 0, fadeLength = 1;
    float tap(int channel, int delay) const {
        if (delay > valid) return 0; // Cleared or not yet written.
        int index = position - delay; if (index < 0) index += buffer.getNumSamples();
        return buffer.getSample(channel, index);
    }
};
}
