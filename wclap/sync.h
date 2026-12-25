/*
    What the editor (ui.wasm) and the engine (module.wasm) exchange beside parameters and whole states. Both sides hold a
    complete DexedAudioProcessor. The editor's never plays: it is what the editor edits and reads.

        program   UI -> module   a selected program, the cartridge and its file, see Program
        status    module -> UI   Status
        settings  both           JSON: what changed of getSettings(). To the module also "learn": the parameter that waits for
                                 a controller ("" for none), back "learned": the controller that came,
                                 and "path": the cartridge's file
        file      both           a file of the user's folder (settings, cartridges and profiles), see wclap_juce/file_sync.h
        filesDone module -> UI   all of the user's files were sent
*/

#pragma once

#include "PluginProcessor.h"
#include "midi/MidiCCHandler.h"
#include "parameter/Model.h"

#include <wclap_juce/file_sync.h>
#include <wclap_juce/protocol.h>

namespace dexed_sync
{
namespace protocol = juce::webclap::protocol;

enum Frame : uint8_t
{
    kProgram = protocol::firstPluginType,
    kStatus,
    kSettings,
    kFile,
    kFilesDone
};

struct Status
{
    VoiceStatus voice {};
    float vu = 0.0f;
    uint32_t notes[4] {}; // held, one bit each
};

//==============================================================================
constexpr size_t cartridgeSize = 32 * 128;

/** What is sent as a program frame: u32 number, u32 whether it was applied, the voice, u32 path length, path, cartridge. */
struct SharedProgram
{
    int applied = 0; // counts
    int number = 0;
    juce::String path;
    std::array<char, cartridgeSize> cartridge {};

    static SharedProgram of (DexedAudioProcessor& synth)
    {
        SharedProgram p { synth.appliedPrograms.get(), synth.getCurrentProgram(), synth.activeFileCartridge.getFullPathName(), {} };
        std::memcpy (p.cartridge.data(), synth.currentCart.getRawVoice(), p.cartridge.size());
        return p;
    }

    bool operator== (const SharedProgram&) const = default;
};

inline std::vector<uint8_t> writeProgram (DexedAudioProcessor& synth, bool applied)
{
    std::vector<uint8_t> payload;
    const auto put = [&payload] (const void* data, size_t size)
    {
        const auto* bytes = static_cast<const uint8_t*> (data);
        payload.insert (payload.end(), bytes, bytes + size);
    };
    const auto put32 = [&put] (uint32_t value) { put (&value, sizeof (value)); };

    const auto path = synth.activeFileCartridge.getFullPathName().toStdString();
    put32 ((uint32_t) synth.getCurrentProgram());
    put32 (applied ? 1 : 0);
    put (synth.activeProgram.getRawData(), Program::PROGRAM_SIZE);
    put32 ((uint32_t) path.size());
    put (path.data(), path.size());
    put (synth.currentCart.getRawVoice(), cartridgeSize);
    return payload;
}

/** On the engine's side, main thread. */
inline bool readProgram (DexedAudioProcessor& synth, const uint8_t* data, size_t size)
{
    protocol::Reader reader (data, size);
    const auto number = (int) reader.get<uint32_t>();
    const auto applied = reader.get<uint32_t>() != 0;
    if (! reader.ok || number < 0 || number > 31 || ! reader.has (Program::PROGRAM_SIZE))
        return false;
    const Program program (reader.p);
    reader.p += Program::PROGRAM_SIZE;
    const auto length = reader.get<uint32_t>();
    if (! reader.ok || length > 4096 || ! reader.has (length + cartridgeSize))
        return false;
    const auto path = juce::String::fromUTF8 (reinterpret_cast<const char*> (reader.p), (int) length);

    Cartridge cartridge;
    std::memcpy (cartridge.getRawVoice(), reader.p + length, cartridgeSize);

    const juce::ScopedLock lock (synth.getCallbackLock()); // applying a program stops the voices
    synth.loadCartridge (cartridge);
    if (applied)
    {
        if (number != synth.getCurrentProgram())
            synth.setCurrentProgram (number);
        synth.applyProgram (program); // may come from another cartridge
    }
    synth.activeFileCartridge = juce::File::isAbsolutePath (path) ? juce::File (path) : juce::File();
    return true;
}

//==============================================================================
inline juce::ValueTree getMappings (DexedAudioProcessor& synth)
{
    return synth.parameters.rootVt.getChildWithName (IDs::profile).getChildWithName (IDs::midiCCMappings);
}

/** What isn't a parameter. MPE and the channel aren't in the original's state either. */
inline juce::NamedValueSet getSettings (DexedAudioProcessor& synth)
{
    juce::Array<juce::var> mappings;
    for (const auto& mapping : getMappings (synth))
        mappings.add (juce::Array<juce::var> { mapping[IDs::midiCC], mapping[IDs::midiParameterName] });

    juce::NamedValueSet settings;
    settings.set ("mpe", (bool) synth.controllers.mpeEnabled);
    settings.set ("mpeRange", (int) synth.controllers.mpePitchBendRange);
    settings.set ("channel", synth.sysexComm.getChl());
    settings.set ("scl", juce::String (synth.currentSCLData));
    settings.set ("kbm", juce::String (synth.currentKBMData));
    settings.set ("mappings", mappings);
    return settings;
}

/** Returns whether something of the state has changed. */
inline bool applySettings (DexedAudioProcessor& synth, const juce::var& settings)
{
    const auto now = getSettings (synth);
    const auto isNew = [&] (const char* key) { return settings.hasProperty (key) && settings[key] != now[key]; };
    auto changed = false;

    if (isNew ("mpe"))
        synth.controllers.mpeEnabled = settings["mpe"];
    if (isNew ("mpeRange"))
        synth.controllers.mpePitchBendRange = juce::jlimit (0, 96, (int) settings["mpeRange"]);
    if (isNew ("channel"))
        synth.sysexComm.setChl (juce::jlimit (0, 15, (int) settings["channel"]));

    if (isNew ("scl") || isNew ("kbm"))
    {
        const auto scl = settings.getProperty ("scl", now["scl"]).toString().toStdString();
        const auto kbm = settings.getProperty ("kbm", now["kbm"]).toString().toStdString();
        synth.retuneToStandard();
        if (! scl.empty())
            synth.applySCLTuning (scl);
        if (! kbm.empty())
            synth.applyKBMMapping (kbm);
        changed = true;
    }

    if (const auto* mappings = settings["mappings"].getArray(); mappings != nullptr && isNew ("mappings"))
    {
        auto tree = getMappings (synth);
        tree.removeAllChildren (nullptr);
        for (const auto& mapping : *mappings)
            if (mapping.isArray() && mapping.size() == 2 && juce::isPositiveAndBelow ((int) mapping[0], 128) && synth.parameters.getParameter (mapping[1].toString()) != nullptr)
                tree.appendChild (juce::ValueTree (IDs::midiCCMapping, { { IDs::midiCC, (int) mapping[0] }, { IDs::midiParameterName, mapping[1].toString() } }), nullptr);
        changed = true;
    }
    return changed;
}

/** What the other side doesn't have yet. */
inline juce::DynamicObject::Ptr getChanges (juce::NamedValueSet& known, const juce::NamedValueSet& now)
{
    juce::DynamicObject::Ptr changes (new juce::DynamicObject());
    for (const auto& setting : now)
        if (known[setting.name] != setting.value)
            changes->setProperty (setting.name, setting.value);
    known = now;
    return changes;
}

inline std::string toJson (const juce::DynamicObject::Ptr& object) { return juce::JSON::toString (juce::var (object.get()), true).toStdString(); }

inline juce::var parseJson (const void* payload, size_t size)
{
    juce::var result;
    juce::JSON::parse (juce::String::fromUTF8 (static_cast<const char*> (payload), (int) size), result);
    return result;
}
} // namespace dexed_sync
