// Dexed as module.wasm: the original's processor, compiled with DEXED_NO_EDITOR, wrapped by circuit-forge's plugin.cpp.
// DexedPage is the module's end of sync.h.

#include <wclap_juce/plugin.h>

#include <clap/plugin-features.h>

#include "sync.h"

namespace
{
struct DexedPage final : wclap_juce::PageExtension
{
    void opened() override
    {
        justOpened = true;
        files.forget();
        sendingFiles = true;
    }

    void receive (juce::AudioProcessor& processor, uint8_t type, const void* payload, size_t size) override
    {
        auto& synth = static_cast<DexedAudioProcessor&> (processor);
        const auto* bytes = static_cast<const uint8_t*> (payload);

        switch (type)
        {
            case dexed_sync::kProgram:
                pageEditedState = dexed_sync::readProgram (synth, bytes, size);
                seenPrograms = synth.appliedPrograms.get();
                break;

            case dexed_sync::kSettings:
            {
                const auto settings = dexed_sync::parseJson (payload, size);
                pageEditedState = dexed_sync::applySettings (synth, settings);
                for (const auto& setting : dexed_sync::getSettings (synth))
                    known.set (setting.name, setting.value);
                if (settings.hasProperty ("learn"))
                    learn (synth, settings["learn"].toString());
                break;
            }

            case dexed_sync::kFile: files.receive (bytes, size); break;
            default: break;
        }
    }

    /** A program that MIDI has selected: the host may save it, the page shows it. */
    void runMainThread (juce::AudioProcessor& processor) override
    {
        const auto programs = static_cast<DexedAudioProcessor&> (processor).appliedPrograms.get();
        const auto before = seenPrograms.exchange (programs);
        if (before >= 0 && before != programs)
            processor.updateHostDisplay (juce::AudioProcessorListener::ChangeDetails().withProgramChanged (true));
    }

    bool needsMainThread (juce::AudioProcessor& processor) const noexcept override
    {
        return static_cast<DexedAudioProcessor&> (processor).appliedPrograms.get() != seenPrograms;
    }

    void update (juce::AudioProcessor& processor, const Sender& send) override
    {
        auto& synth = static_cast<DexedAudioProcessor&> (processor);
        if (std::exchange (justOpened, false))
        {
            known.clear();
            hasSentStatus = false;
        }

        if (sendingFiles && files.sendChanges ([&] (const std::vector<uint8_t>& payload) { send (dexed_sync::kFile, payload.data(), payload.size()); }, 1 << 20))
        {
            sendingFiles = false;
            send (dexed_sync::kFilesDone, nullptr, 0);
        }

        auto settings = dexed_sync::getSettings (synth);
        settings.set ("path", synth.activeFileCartridge.getFullPathName()); // the state has it only if the host gives us a folder
        const auto changes = dexed_sync::getChanges (known, settings);
        if (learned >= 0)
            changes->setProperty ("learned", std::exchange (learned, -1));
        if (! changes->getProperties().isEmpty())
        {
            const auto text = dexed_sync::toJson (changes);
            send (dexed_sync::kSettings, text.data(), text.size());
        }

        sendStatus (synth, send);
    }

private:
    void learn (DexedAudioProcessor& synth, const juce::String& parameter)
    {
        synth.midiCCMapper->cancelMapping();
        if (auto* wanted = synth.parameters.getParameter (parameter))
            synth.midiCCMapper->startMapping (wanted, [this, &synth, parameter]
            {
                learned = synth.midiCCMapper->getMapping (parameter);
                synth.updateHostDisplay (juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged (true));
            });
    }

    void sendStatus (DexedAudioProcessor& synth, const Sender& send)
    {
        dexed_sync::Status status;
        synth.peekVoiceStatus();
        status.voice = synth.voiceStatus;
        status.vu = synth.vuSignal;
        for (int note = 0; note < 128; ++note)
            if (synth.keyboardState.isNoteOnForChannels (0xffff, note))
                status.notes[note / 32] |= 1u << (note % 32);

        if (hasSentStatus && std::memcmp (&status, &sentStatus, sizeof (status)) == 0)
            return;
        hasSentStatus = true;
        sentStatus = status;
        send (dexed_sync::kStatus, &status, sizeof (status));
    }

    bool justOpened = false, sendingFiles = false, hasSentStatus = false;
    std::atomic<int> seenPrograms { -1 }; // read by the audio thread
    int learned = -1;
    juce::NamedValueSet known; // of the settings, what the page has
    dexed_sync::Status sentStatus;
    wclap_juce::FileSync files { DexedAudioProcessor::dexedAppDir };
};
} // namespace

std::unique_ptr<wclap_juce::PageExtension> wclap_juce::createPageExtension() { return std::make_unique<DexedPage>(); }

const wclap_juce::PluginInfo& wclap_juce::getPluginInfo()
{
    static const char* const features[] = { CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SYNTHESIZER, CLAP_PLUGIN_FEATURE_STEREO, "FM", "DX7", nullptr };

    static const PluginInfo info {
        "com.digital-suburban.dexed",
        "Dexed",
        "Digital Suburban",
        "https://asb2m10.github.io/dexed/",
        JucePlugin_VersionString,
        "Dexed FM Synth",
        features,
        "/ui/index.html",
        866,
        674
    };

    return info;
}
