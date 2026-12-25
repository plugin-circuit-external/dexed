/*
    Dexed's editor as ui.wasm.

    The stand-in processor is the original's own DexedAudioProcessor, never playing: the editor reads and edits it directly.
    What was edited beside parameters goes to the module, what the module's voices show comes back into the stand-in (sync.h).
*/

#include <cstdlib>
#include <emscripten.h>

#include "sync.h"
#include "ui/PluginEditor.h"

#include <wclap_juce/editor.h>
#include <wclap_juce/editor_bridge.h>

EM_JS (void, wclap_js_send, (const void* data, int size), {
    const host = Module["webclapHost"];
    if (host && host.send) host.send (HEAPU8.slice (data, data + size));
});

EM_JS (void, wclap_js_download, (const char* name, const void* data, int size), {
    const host = Module["webclapHost"];
    if (host && host.download) host.download (UTF8ToString (name), HEAPU8.slice (data, data + size));
});

namespace
{
using ProcessorBridge = juce::webclap::ProcessorBridge;

void sendToHost (const void* data, size_t size) { wclap_js_send (data, (int) size); }

struct App final : private juce::MidiKeyboardState::Listener
{
    explicit App (double ratio)
        : pixelRatio (ratio)
    {
        // The same folder as in the module: the state holds the path of the cartridge
        setenv ("XDG_DATA_HOME", "/presets/.local/share", 1);

        processor = std::make_unique<DexedAudioProcessor>();
        files = std::make_unique<wclap_juce::FileSync> (DexedAudioProcessor::dexedAppDir);
        files->setShipped();
        processor->setPlayConfigDetails (0, 2, 48000.0, 512);
        processor->prepareToPlay (48000.0, 512); // the meters show nothing before that

        bridge = std::make_unique<ProcessorBridge> (*processor, sendToHost);
        bridge->onPluginFrame = [this] (uint8_t type, const uint8_t* payload, size_t size) { receiveFrame (type, payload, size); };
        processor->keyboardState.addListener (this);

        editor.reset (dynamic_cast<DexedAudioProcessorEditor*> (processor->createEditorIfNeeded()));
        remember();
    }

    void showEditor()
    {
        editor->addToDesktop (0);
        editor->setVisible (true);
        editor->grabKeyboardFocus();
    }

    void receive (const uint8_t* data, size_t size)
    {
        // What comes may replace everything: first what was edited here
        const auto replaces = size > 0 && (data[0] == juce::webclap::protocol::state || data[0] == juce::webclap::protocol::snapshot);
        if (replaces && bridge->getSnapshotsReceived() > 0)
            sendEdits();

        receiving = true;
        bridge->receive (data, size);
        receiving = false;

        if (replaces)
            remember();
    }

    void tick (double timeMs)
    {
        importPickedFiles();
        sendEdits();
        bridge->flush(); // after the program: a value edited since then is newer

        if (hasUserFiles && timeMs - lastFiles > 100.0)
        {
            lastFiles = timeMs;
            files->sendChanges ([this] (const std::vector<uint8_t>& payload) { bridge->sendPluginFrame (dexed_sync::kFile, payload.data(), payload.size()); }, 4 << 20);
        }
    }

    double pixelRatio;
    std::unique_ptr<DexedAudioProcessor> processor;
    std::unique_ptr<ProcessorBridge> bridge;
    std::unique_ptr<DexedAudioProcessorEditor> editor;
    int lastWidth = 0, lastHeight = 0;

private:
    /** The module has what is here now. */
    void remember()
    {
        knownProgram = dexed_sync::SharedProgram::of (*processor);
        knownSettings = dexed_sync::getSettings (*processor);
    }

    void sendEdits()
    {
        if (auto program = dexed_sync::SharedProgram::of (*processor); ! (program == knownProgram))
        {
            const auto payload = dexed_sync::writeProgram (*processor, program.applied != knownProgram.applied);
            bridge->sendPluginFrame (dexed_sync::kProgram, payload.data(), payload.size());
            knownProgram = program;
        }

        const auto changes = dexed_sync::getChanges (knownSettings, dexed_sync::getSettings (*processor));
        const auto* learning = processor->midiCCMapper->getMappingInProgress();
        if (const auto id = learning != nullptr ? learning->getParameterID() : juce::String(); id != knownLearning)
        {
            knownLearning = id;
            changes->setProperty ("learn", id);
        }
        if (! changes->getProperties().isEmpty())
        {
            const auto text = dexed_sync::toJson (changes);
            bridge->sendPluginFrame (dexed_sync::kSettings, text.data(), text.size());
        }
    }

    /** Files that the user picks are copies that the next file dialog deletes. A cartridge moves into the user's folder, where
        the browser finds it. A copy that the plugin has written to (STORE to an external file) goes back as a download. */
    void importPickedFiles()
    {
        const juce::File folder ("/picked");

        if (const auto picked = processor->activeFileCartridge; picked.isAChildOf (folder) && picked.existsAsFile())
        {
            // It never replaces another one: it gets a free name, or if the same one is already there, that is used
            const auto others = DexedAudioProcessor::dexedCartDir.findChildFiles (juce::File::findFiles, false);
            const auto name = picked.getFileNameWithoutExtension();
            juce::File target;
            auto isThere = false;
            for (int number = 1; ! isThere; ++number)
            {
                // getChildFile() takes a name that starts with "~" for an absolute path
                target = DexedAudioProcessor::dexedCartDir.getFullPathName() + "/" + name + (number > 1 ? " " + juce::String (number) : juce::String()) + ".syx";

                // The host's file system may not tell upper from lower case
                const auto* other = std::find_if (others.begin(), others.end(), [&] (const auto& file) { return file.getFileName().equalsIgnoreCase (target.getFileName()); });
                if (other == others.end())
                    break;
                if (isThere = other->hasIdenticalContentTo (picked); isThere)
                    target = *other;
            }

            if (isThere || picked.copyFileTo (target))
            {
                processor->activeFileCartridge = target;
                editor->refreshCartridges();
            }
        }

        std::map<juce::String, juce::Time> now;
        for (const auto& entry : juce::RangedDirectoryIterator (folder, false, "*", juce::File::findFiles))
        {
            const auto file = entry.getFile();
            const auto time = file.getLastModificationTime();
            now[file.getFileName()] = time;

            const auto before = pickedFiles.find (file.getFileName());
            juce::MemoryBlock contents;
            if (before != pickedFiles.end() && before->second != time && file.loadFileAsData (contents))
                wclap_js_download (file.getFileName().toRawUTF8(), contents.getData(), (int) contents.getSize());
        }
        pickedFiles.swap (now);
    }

    void receiveFrame (uint8_t type, const uint8_t* payload, size_t size)
    {
        switch (type)
        {
            case dexed_sync::kStatus: receiveStatus (payload, size); break;
            case dexed_sync::kSettings:
            {
                const auto settings = dexed_sync::parseJson (payload, size);
                if (settings.hasProperty ("learned"))
                {
                    knownLearning.clear(); // the module has finished too
                    processor->midiCCMapper->finishMapping (settings["learned"]);
                }
                dexed_sync::applySettings (*processor, settings);
                if (const juce::String path = settings.getProperty ("path", {}); juce::File::isAbsolutePath (path) && juce::File (path).existsAsFile())
                    knownProgram.path = (processor->activeFileCartridge = juce::File (path)).getFullPathName();
                processor->controllers.refresh();
                knownSettings = dexed_sync::getSettings (*processor);
                break;
            }
            case dexed_sync::kFile: files->receive (payload, size); break;
            case dexed_sync::kFilesDone: userFilesArrived(); break;
            default: break;
        }
    }

    void receiveStatus (const uint8_t* payload, size_t size)
    {
        dexed_sync::Status status;
        if (size != sizeof (status))
            return;

        std::memcpy (&status, payload, sizeof (status));
        processor->voiceStatus = status.voice;
        processor->vuSignal = status.vu;

        // Notes that sound in the module: the keyboard shows them. They must not be sent back.
        for (int note = 0; note < 128; ++note)
        {
            const auto bit = 1u << (note % 32);
            const auto now = (status.notes[note / 32] & bit) != 0;
            if (now == ((shownNotes[note / 32] & bit) != 0))
                continue;
            if (now)
                processor->keyboardState.noteOn (1, note, 0.7f);
            else
                processor->keyboardState.noteOff (1, note, 0.0f);
        }
        std::memcpy (shownNotes, status.notes, sizeof (shownNotes));
    }

    /** The user's settings and cartridges are here: what the editor read when it was created wasn't theirs. */
    void userFilesArrived()
    {
        if (std::exchange (hasUserFiles, true))
            return;

        const juce::PropertiesFile preferences (DexedAudioProcessor::dexedAppDir.getChildFile ("Dexed.xml"), {});
        const auto showKeyboard = preferences.getBoolValue ("showKeyboard", processor->showKeyboard);
        const auto zoom = juce::jlimit (1.0f, 4.0f, (float) preferences.getDoubleValue ("zoomFactor", processor->getZoomFactor()));
        if (showKeyboard == processor->showKeyboard && juce::approximatelyEqual (zoom, processor->getZoomFactor()))
        {
            editor->refreshCartridges();
            return;
        }

        processor->showKeyboard = showKeyboard;
        processor->setZoomFactor (zoom);
        processor->editorBeingDeleted (editor.get()); // as every plugin wrapper does
        editor.reset();
        editor.reset (dynamic_cast<DexedAudioProcessorEditor*> (processor->createEditorIfNeeded()));
        showEditor();
    }

    void handleNoteOn (juce::MidiKeyboardState*, int channel, int note, float velocity) override
    {
        if (! receiving)
            bridge->sendMidi (juce::MidiMessage::noteOn (channel, note, velocity));
    }

    void handleNoteOff (juce::MidiKeyboardState*, int channel, int note, float velocity) override
    {
        if (! receiving)
            bridge->sendMidi (juce::MidiMessage::noteOff (channel, note, velocity));
    }

    std::unique_ptr<wclap_juce::FileSync> files;
    dexed_sync::SharedProgram knownProgram;
    juce::NamedValueSet knownSettings;
    juce::String knownLearning;
    std::map<juce::String, juce::Time> pickedFiles;
    uint32_t shownNotes[4] {};
    double lastFiles = 0.0;
    bool receiving = false, hasUserFiles = false;
};

std::unique_ptr<juce::ScopedJuceInitialiser_GUI> juceInitialiser;
App* app = nullptr;
} // namespace

extern "C"
{
EMSCRIPTEN_KEEPALIVE void wclap_ui_set_screen (int width, int height)
{
    juce::webclap::setScreenSize (width, height);
}

EMSCRIPTEN_KEEPALIVE int wclap_ui_init (double pixelRatio)
{
    if (app != nullptr)
        return 1;

    juce::webclap::registerFont (BinaryData::NotoSansRegular_ttf, (size_t) BinaryData::NotoSansRegular_ttfSize, true);
    juce::webclap::setDesktop (16, 16, pixelRatio);
    juceInitialiser = std::make_unique<juce::ScopedJuceInitialiser_GUI>();

    app = new App (pixelRatio);
    if (app->editor == nullptr)
        return 0;

    app->lastWidth = app->editor->getWidth();
    app->lastHeight = app->editor->getHeight();
    juce::webclap::setDesktop (app->lastWidth, app->lastHeight, pixelRatio);
    app->showEditor();

    app->bridge->sendResize (app->lastWidth, app->lastHeight);
    app->bridge->sendHello();
    return 1;
}

/** Returns the number of dirty rectangles to copy to the canvas. */
EMSCRIPTEN_KEEPALIVE int wclap_ui_frame (double timeMs)
{
    if (app == nullptr)
        return 0;

    const auto changed = juce::webclap::tick (timeMs);
    app->tick (timeMs);

    if (app->editor->getWidth() != app->lastWidth || app->editor->getHeight() != app->lastHeight)
    {
        app->lastWidth = app->editor->getWidth();
        app->lastHeight = app->editor->getHeight();
        app->bridge->sendResize (app->lastWidth, app->lastHeight);
    }

    return changed ? (int) juce::webclap::getDirtyRects().size() : 0;
}

EMSCRIPTEN_KEEPALIVE void wclap_ui_set_desktop (int width, int height, double pixelRatio)
{
    if (app != nullptr)
        app->pixelRatio = pixelRatio;

    juce::webclap::setDesktop (width, height, pixelRatio);
}

EMSCRIPTEN_KEEPALIVE const uint8_t* wclap_ui_framebuffer() { return juce::webclap::getFramebuffer(); }
EMSCRIPTEN_KEEPALIVE int wclap_ui_framebuffer_width()      { return juce::webclap::getFramebufferWidth(); }
EMSCRIPTEN_KEEPALIVE int wclap_ui_framebuffer_height()     { return juce::webclap::getFramebufferHeight(); }

/** x, y, width, height per rectangle, physical pixels. */
EMSCRIPTEN_KEEPALIVE const int* wclap_ui_dirty_rects()
{
    return reinterpret_cast<const int*> (juce::webclap::getDirtyRects().data());
}

EMSCRIPTEN_KEEPALIVE void wclap_ui_mouse (int type, float x, float y, int buttons, int modifiers)
{
    juce::webclap::mouse ((juce::webclap::MouseEventType) type, x, y, buttons, modifiers);
}

EMSCRIPTEN_KEEPALIVE int wclap_ui_wheel (float x, float y, float deltaX, float deltaY, int isSmooth, int modifiers)
{
    return juce::webclap::wheel (x, y, deltaX, deltaY, isSmooth != 0, modifiers) ? 1 : 0;
}

EMSCRIPTEN_KEEPALIVE int wclap_ui_key (int isDown, int keyCode, int textCharacter, int modifiers)
{
    return juce::webclap::key (isDown != 0, keyCode, (juce::juce_wchar) textCharacter, modifiers) ? 1 : 0;
}

EMSCRIPTEN_KEEPALIVE void wclap_ui_focus (int hasFocus) { juce::webclap::focus (hasFocus != 0); }

EMSCRIPTEN_KEEPALIVE void wclap_ui_clipboard (const char* utf8)
{
    juce::webclap::setClipboardText (juce::String::fromUTF8 (utf8));
}

/** A protocol frame from the DSP side (relayed by the host). */
EMSCRIPTEN_KEEPALIVE void wclap_ui_receive (const uint8_t* data, int size)
{
    if (app != nullptr)
        app->receive (data, (size_t) size);
}

/** Parameter list as JSON, for test hosts that have no DSP module to ask. Not part of the protocol. */
EMSCRIPTEN_KEEPALIVE const char* wclap_ui_describe()
{
    static std::string json;

    if (app == nullptr)
        return "[]";

    juce::Array<juce::var> list;

    for (auto* parameter : app->processor->getParameters())
    {
        auto* object = new juce::DynamicObject();
        object->setProperty ("id", (juce::int64) juce::webclap::ProcessorBridge::clapIdFor (*parameter));
        object->setProperty ("name", parameter->getName (64));
        object->setProperty ("value", parameter->getValue());
        object->setProperty ("text", parameter->getCurrentValueAsText());
        list.add (juce::var (object));
    }

    json = juce::JSON::toString (juce::var (list), true).toStdString();
    return json.c_str();
}

/** Display text for a normalised value, for the same test hosts. */
EMSCRIPTEN_KEEPALIVE const char* wclap_ui_value_text (uint32_t clapId, double value)
{
    static std::string text;

    if (app == nullptr)
        return "";

    if (auto* parameter = app->bridge->findParameter (clapId))
        text = parameter->getText ((float) value, 32).toStdString();
    else
        text.clear();

    return text.c_str();
}
}
