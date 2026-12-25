// The original's fields for MIDI devices stay empty: the host has the devices. circuit-forge leaves JUCE's device code out,
// so the little that destroys them is here.

#include <juce_audio_devices/juce_audio_devices.h>

namespace juce
{
class MidiInput::Impl
{
};
MidiInput::~MidiInput() = default;
void MidiInput::stop() {}

namespace universal_midi_packets
{
class Output::Impl
{
};
Output::~Output() = default;

class LegacyVirtualOutput::Impl
{
};
LegacyVirtualOutput::~LegacyVirtualOutput() = default;
} // namespace universal_midi_packets
} // namespace juce
