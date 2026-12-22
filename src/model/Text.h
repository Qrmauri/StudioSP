#pragma once
#include <juce_core/juce_core.h>
namespace studiosp {
// Source files are UTF-8; juce::String(const char*) only accepts ASCII.
inline juce::String es(const char* utf8) { return juce::String::fromUTF8(utf8); }
}
namespace studiosp {
// Pads are numbered 0-63 internally and shown as bank 1-4, pad 1-16.
inline juce::String padName(int pad) { return "pad " + juce::String(pad % 16 + 1) + " (banco " + juce::String(pad / 16 + 1) + ")"; }
}
