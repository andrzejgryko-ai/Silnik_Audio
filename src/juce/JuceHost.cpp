// Warstwa JUCE silnika MyDAW: karta dźwiękowa (AudioDeviceManager), wtyczki VST3 (z pozycją transportu),
// okna wtyczek. Wszystko, co dotyczy okien i tworzenia wtyczek, dzieje się na osobnym wątku komunikatów JUCE —
// główny wątek Pythona (Tkinter) nigdy nie jest blokowany przez otwarte okno wtyczki.
#include "../HostLayer.h"

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>

#if JUCE_WINDOWS
// DLL: JUCE musi znać uchwyt modułu, żeby rejestrować klasy okien
extern "C" int __stdcall DllMain (void* hInstance, unsigned long reason, void*)
{
    if (reason == 1 /* DLL_PROCESS_ATTACH */)
        juce::Process::setCurrentModuleInstanceHandle (hInstance);
    return 1;
}
#endif

namespace mydaw {

namespace {

std::atomic<int> gTransportRequests { 0 };
std::atomic<int> gSaveRequests { 0 };

class EnginePlayHead : public juce::AudioPlayHead
{
public:
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p;
        const double sr = sampleRate.load() > 0 ? sampleRate.load() : 44100.0;
        const int64_t pos = position.load();
        const double bpmV = bpm.load() > 0 ? bpm.load() : 120.0;
        const int num = std::max (1, timeSigNum.load()), den = std::max (1, timeSigDen.load());
        p.setIsPlaying (playing.load());
        p.setTimeInSamples (pos);
        p.setTimeInSeconds ((double) pos / sr);
        p.setBpm (bpmV);
        p.setTimeSignature (juce::AudioPlayHead::TimeSignature { num, den });
        const double ppq = (double) pos / sr * bpmV / 60.0;
        p.setPpqPosition (ppq);
        const double ppqPerBar = num * 4.0 / den;
        p.setPpqPositionOfLastBarStart (std::floor (ppq / ppqPerBar) * ppqPerBar);
        return p;
    }

    std::atomic<bool> playing { false };
    std::atomic<int64_t> position { 0 };
    std::atomic<double> sampleRate { 44100.0 }, bpm { 120.0 };
    std::atomic<int> timeSigNum { 4 }, timeSigDen { 4 };
};

class PluginWindow : public juce::DocumentWindow
{
public:
    PluginWindow (const juce::String& title, juce::AudioProcessorEditor* editor, std::function<void()> onClose)
        : juce::DocumentWindow (title, juce::Colour (0xff1e2229),
                                juce::DocumentWindow::closeButton | juce::DocumentWindow::minimiseButton),
          closeFn (std::move (onClose))
    {
        setUsingNativeTitleBar (true);
        setContentOwned (editor, true);
        setResizable (editor->isResizable(), false);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
        toFront (true);
    }

    void closeButtonPressed() override
    {
        if (closeFn) closeFn();
    }

    // spacja w oknie wtyczki = odtwarzanie / pauza w programie (program odbiera prośbę przy najbliższym odświeżeniu)
    bool keyPressed (const juce::KeyPress& k) override
    {
        if (k == juce::KeyPress::spaceKey)
        {
            gTransportRequests.fetch_add (1);
            return true;
        }
        if (k.getModifiers().isCommandDown() && (k.getKeyCode() == 'S' || k.getKeyCode() == 's'))
        {
            gSaveRequests.fetch_add (1); // Ctrl+S w oknie wtyczki: zapis projektu w programie
            return true;
        }
        return juce::DocumentWindow::keyPressed (k);
    }

private:
    std::function<void()> closeFn;
};

class HostedPlugin : public IPlugin
{
public:
    std::unique_ptr<juce::AudioPluginInstance> inst;
    std::unique_ptr<PluginWindow> window;
    EnginePlayHead playHead;
    juce::AudioBuffer<float> scratch;
    juce::MidiBuffer midi;
    std::atomic<bool> bypass { false };
    std::atomic<bool> failed { false };
    juce::String name;
    bool instrument = false;
    double preparedRate = 0.0;
    int preparedBlock = 0;
    int numCh = 2;

    bool active() const override { return inst != nullptr && ! bypass.load() && ! failed.load(); }

    void prepare (double sr, int block)
    {
        if (inst == nullptr) return;
        if (preparedRate == sr && preparedBlock >= block) return;
        if (preparedRate > 0) inst->releaseResources();
        inst->setRateAndBufferSizeDetails (sr, block);
        inst->prepareToPlay (sr, block);
        preparedRate = sr;
        preparedBlock = block;
        numCh = std::max (2, std::max (inst->getTotalNumInputChannels(), inst->getTotalNumOutputChannels()));
        scratch.setSize (numCh, block, false, true, true);
        midi.ensureSize (256);
    }

    void process (float* const* ch, int nc, int n, const TransportInfo& t) override
    {
        if (inst == nullptr) return;
        playHead.playing.store (t.playing);
        playHead.position.store (t.positionSamples);
        playHead.sampleRate.store (t.sampleRate);
        playHead.bpm.store (t.bpm);
        playHead.timeSigNum.store (t.timeSigNum);
        playHead.timeSigDen.store (t.timeSigDen);
        if (n > preparedBlock) { failed.store (true); return; } // nie powinno się zdarzyć (bufor ograniczony przez program)
        midi.clear();
        if (numCh == 2 && nc == 2)
        {
            juce::AudioBuffer<float> buf (ch, 2, n);
            inst->processBlock (buf, midi);
            return;
        }
        // wtyczka z inną liczbą kanałów (np. mono albo z wejściem sidechain): przez bufor roboczy
        scratch.clear();
        for (int c = 0; c < std::min (nc, numCh); ++c) scratch.copyFrom (c, 0, ch[c], n);
        juce::AudioBuffer<float> view (scratch.getArrayOfWritePointers(), numCh, n);
        inst->processBlock (view, midi);
        for (int c = 0; c < nc; ++c) juce::FloatVectorOperations::copy (ch[c], scratch.getReadPointer (std::min (c, numCh - 1)), n);
    }
};

} // namespace

class JuceHost : public HostLayer, private juce::AudioIODeviceCallback
{
public:
    explicit JuceHost (Engine& e) : engine (e)
    {
        std::unique_lock<std::mutex> lk (startMutex);
        messageThread = std::thread ([this] { messageThreadMain(); });
        startCv.wait (lk, [this] { return started; });
    }

    ~JuceHost() override
    {
        closeDevice();
        onMessageThread ([this]
        {
            for (auto& kv : plugins) kv.second->window.reset();
            plugins.clear();
            deviceManager.reset();
            formatManager.reset();
        });
        if (auto* mm = juce::MessageManager::getInstanceWithoutCreating())
            mm->stopDispatchLoop();
        if (messageThread.joinable()) messageThread.join();
    }

    bool available() const override { return started && initOk; }

    // ------------------------------------------------------------------ karta
    std::string deviceTypes() override
    {
        std::string out;
        onMessageThread ([&]
        {
            for (auto* t : deviceManager->getAvailableDeviceTypes())
                out += t->getTypeName().toStdString() + "\n";
        });
        return out;
    }

    std::string deviceNames (const std::string& type, bool output) override
    {
        std::string out;
        onMessageThread ([&]
        {
            for (auto* t : deviceManager->getAvailableDeviceTypes())
            {
                if (t->getTypeName().toStdString() != type) continue;
                t->scanForDevices();
                for (auto& n : t->getDeviceNames (! output)) out += n.toStdString() + "\n";
            }
        });
        return out;
    }

    bool openDevice (const std::string& type, const std::string& outName, const std::string& inName, double sampleRate,
                     int blockSize, std::string& err) override
    {
        bool ok = false;
        onMessageThread ([&]
        {
            deviceManager->removeAudioCallback (this);
            deviceManager->closeAudioDevice();
            if (! type.empty() && deviceManager->getCurrentAudioDeviceType().toStdString() != type)
                deviceManager->setCurrentAudioDeviceType (juce::String::fromUTF8 (type.c_str()), true);
            juce::AudioDeviceManager::AudioDeviceSetup setup;
            deviceManager->getAudioDeviceSetup (setup);
            // nazwa karty: dokładnie taka jak w systemie; nieznana / pusta = domyślna karta tego sterownika
            juce::String outDev = juce::String::fromUTF8 (outName.c_str());
            if (auto* t = deviceManager->getCurrentDeviceTypeObject())
            {
                t->scanForDevices();
                const auto names = t->getDeviceNames (false);
                if (! names.contains (outDev))
                {
                    juce::String found;
                    for (auto& nm : names)
                        if (outDev.isNotEmpty() && (nm.startsWith (outDev) || outDev.startsWith (nm))) { found = nm; break; }
                    if (found.isEmpty() && names.size() > 0)
                        found = names[juce::jmax (0, t->getDefaultDeviceIndex (false))];
                    outDev = found;
                }
            }
            setup.outputDeviceName = outDev;
            setup.inputDeviceName = juce::String::fromUTF8 (inName.c_str());
            setup.useDefaultInputChannels = false;
            setup.inputChannels.clear();
            setup.useDefaultOutputChannels = true;
            if (sampleRate > 0) setup.sampleRate = sampleRate;
            if (blockSize > 0) setup.bufferSize = blockSize;
            juce::String e = deviceManager->setAudioDeviceSetup (setup, true);
            if (e.isEmpty() && deviceManager->getCurrentAudioDevice() == nullptr) e = "karta nie została otwarta";
            if (e.isNotEmpty())
            {
                err = e.toStdString();
                return;
            }
            // wszystkie wyjścia karty (para wyjść Mastera może być inna niż 1-2)
            if (auto* dev = deviceManager->getCurrentAudioDevice())
            {
                const int nOut = dev->getOutputChannelNames().size();
                if (nOut > 2)
                {
                    deviceManager->getAudioDeviceSetup (setup);
                    setup.useDefaultOutputChannels = false;
                    setup.outputChannels.clear();
                    setup.outputChannels.setRange (0, nOut, true);
                    deviceManager->setAudioDeviceSetup (setup, true);
                }
            }
            deviceManager->addAudioCallback (this);
            ok = true;
        });
        return ok;
    }

    void closeDevice() override
    {
        onMessageThread ([this]
        {
            if (deviceManager == nullptr) return;
            deviceManager->removeAudioCallback (this);
            deviceManager->closeAudioDevice();
        });
    }

    void deviceInfo (double* o) override
    {
        for (int i = 0; i < 5; ++i) o[i] = 0.0;
        std::lock_guard<std::mutex> lk (infoMutex);
        o[0] = devRate;
        o[1] = devBlock;
        o[2] = devOutputs;
        o[3] = devLatencyMs;
        o[4] = devXruns.load();
    }

    std::string deviceName() override
    {
        std::lock_guard<std::mutex> lk (infoMutex);
        return devName;
    }

    // ------------------------------------------------------------------ wtyczki
    bool loadPlugin (const std::string& key, const std::string& spec, const std::string& stateB64, std::string& err) override
    {
        // spec: „ścieżka” albo „ścieżka::NazwaWtyczki” (plik z kilkoma wtyczkami)
        std::string path = spec, wanted;
        const auto sep = spec.rfind ("::");
        if (sep != std::string::npos && sep > 2) { path = spec.substr (0, sep); wanted = spec.substr (sep + 2); }
        std::unique_ptr<HostedPlugin> hp (new HostedPlugin());
        bool ok = false;
        onMessageThread ([&]
        {
            juce::OwnedArray<juce::PluginDescription> types;
            const juce::String p = juce::String::fromUTF8 (path.c_str());
            for (int i = 0; i < formatManager->getNumFormats(); ++i)
            {
                auto* f = formatManager->getFormat (i);
                if (f->fileMightContainThisPluginType (p)) f->findAllTypesForFile (types, p);
            }
            if (types.isEmpty()) { err = "nie znaleziono wtyczki VST3 w pliku: " + path; return; }
            const juce::PluginDescription* desc = types[0];
            if (! wanted.empty())
                for (auto* d : types)
                    if (d->name.toStdString() == wanted) { desc = d; break; }
            juce::String e;
            const double sr = currentRate();
            const int block = pluginBlock();
            hp->inst = formatManager->createPluginInstance (*desc, sr, block, e);
            if (hp->inst == nullptr) { err = "nie udało się uruchomić wtyczki: " + e.toStdString(); return; }
            hp->name = desc->name;
            hp->instrument = desc->isInstrument;
            auto layout = hp->inst->getBusesLayout();
            if (layout.outputBuses.size() > 0) layout.outputBuses.getReference (0) = juce::AudioChannelSet::stereo();
            if (layout.inputBuses.size() > 0) layout.inputBuses.getReference (0) = juce::AudioChannelSet::stereo();
            if (hp->inst->checkBusesLayoutSupported (layout)) hp->inst->setBusesLayout (layout);
            hp->inst->setPlayHead (&hp->playHead);
            if (! stateB64.empty()) applyState (*hp, stateB64);
            hp->prepare (sr, block);
            ok = true;
        });
        if (! ok) return false;
        IPlugin* raw = hp.get();
        {
            std::lock_guard<std::mutex> lk (pluginMutex);
            plugins[key] = std::move (hp);
        }
        engine.registerPlugin (key, raw);
        return true;
    }

    void unloadPlugin (const std::string& key) override
    {
        std::unique_ptr<HostedPlugin> hp;
        {
            std::lock_guard<std::mutex> lk (pluginMutex);
            auto it = plugins.find (key);
            if (it == plugins.end()) return;
            hp = std::move (it->second);
            plugins.erase (it);
        }
        HostedPlugin* p = hp.release();
        onMessageThread ([p]
        {
            p->window.reset(); // edytor przed instancją
            delete p;
        });
    }

    std::string pluginState (const std::string& key) override
    {
        std::string out;
        withPlugin (key, [&] (HostedPlugin& p)
        {
            juce::MemoryBlock mb;
            p.inst->getStateInformation (mb);
            out = juce::Base64::toBase64 (mb.getData(), mb.getSize()).toStdString();
        });
        return out;
    }

    bool setPluginState (const std::string& key, const std::string& b64) override
    {
        bool ok = false;
        withPlugin (key, [&] (HostedPlugin& p) { ok = applyState (p, b64); });
        return ok;
    }

    std::string pluginInfo (const std::string& key) override
    {
        std::string out = "{}";
        withPlugin (key, [&] (HostedPlugin& p)
        {
            juce::DynamicObject::Ptr o = new juce::DynamicObject();
            o->setProperty ("name", p.name);
            o->setProperty ("is_instrument", p.instrument);
            o->setProperty ("latency", p.inst->getLatencySamples());
            o->setProperty ("params", p.inst->getParameters().size());
            o->setProperty ("has_editor", p.inst->hasEditor());
            o->setProperty ("inputs", p.inst->getTotalNumInputChannels());
            o->setProperty ("outputs", p.inst->getTotalNumOutputChannels());
            out = juce::JSON::toString (juce::var (o.get()), true).toStdString();
        });
        return out;
    }

    int paramCount (const std::string& key) override
    {
        int n = 0;
        withPlugin (key, [&] (HostedPlugin& p) { n = p.inst->getParameters().size(); });
        return n;
    }

    bool paramGet (const std::string& key, int idx, float& value, std::string& name, std::string& text) override
    {
        bool ok = false;
        withPlugin (key, [&] (HostedPlugin& p)
        {
            auto& ps = p.inst->getParameters();
            if (idx < 0 || idx >= ps.size()) return;
            auto* prm = ps[idx];
            value = prm->getValue();
            name = prm->getName (128).toStdString();
            text = prm->getText (value, 128).toStdString();
            const auto label = prm->getLabel();
            if (label.isNotEmpty()) text += " " + label.toStdString();
            ok = true;
        });
        return ok;
    }

    bool paramSet (const std::string& key, int idx, float value) override
    {
        bool ok = false;
        withPlugin (key, [&] (HostedPlugin& p)
        {
            auto& ps = p.inst->getParameters();
            if (idx < 0 || idx >= ps.size()) return;
            ps[idx]->setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, value));
            ok = true;
        });
        return ok;
    }

    void setBypass (const std::string& key, bool b) override
    {
        std::lock_guard<std::mutex> lk (pluginMutex);
        auto it = plugins.find (key);
        if (it != plugins.end()) it->second->bypass.store (b);
    }

    bool showEditor (const std::string& key, const std::string& title) override
    {
        bool ok = false;
        withPlugin (key, [&] (HostedPlugin& p)
        {
            if (p.window != nullptr)
            {
                p.window->setVisible (true);
                p.window->setMinimised (false);
                p.window->toFront (true);
                ok = true;
                return;
            }
            if (! p.inst->hasEditor()) return;
            auto* ed = p.inst->createEditorIfNeeded();
            if (ed == nullptr) return;
            HostedPlugin* hp = &p;
            p.window.reset (new PluginWindow (juce::String::fromUTF8 (title.c_str()), ed, [hp]
            {
                // zamknięcie okna: usuń je asynchronicznie (jesteśmy w jego obsłudze zdarzenia)
                juce::MessageManager::callAsync ([hp] { hp->window.reset(); });
            }));
            ok = true;
        });
        return ok;
    }

    void closeEditor (const std::string& key) override
    {
        withPlugin (key, [&] (HostedPlugin& p) { p.window.reset(); });
    }

    bool editorOpen (const std::string& key) override
    {
        bool open = false;
        withPlugin (key, [&] (HostedPlugin& p) { open = p.window != nullptr && p.window->isVisible(); });
        return open;
    }

    int takeTransportRequests() { return gTransportRequests.exchange (0); }

private:
    Engine& engine;
    std::thread messageThread;
    std::mutex startMutex;
    std::condition_variable startCv;
    bool started = false;
    bool initOk = false;

    std::unique_ptr<juce::AudioDeviceManager> deviceManager;
    std::unique_ptr<juce::AudioPluginFormatManager> formatManager;
    std::mutex pluginMutex;
    std::map<std::string, std::unique_ptr<HostedPlugin>> plugins;

    std::mutex infoMutex;
    double devRate = 0.0, devBlock = 0.0, devOutputs = 0.0, devLatencyMs = 0.0;
    std::string devName;
    std::atomic<int> devXruns { 0 };
    juce::AudioIODevice* currentDevice = nullptr;

    void messageThreadMain()
    {
        juce::ScopedJuceInitialiser_GUI init;
        juce::MessageManager::getInstance()->setCurrentThreadAsMessageThread();
        deviceManager.reset (new juce::AudioDeviceManager());
        formatManager.reset (new juce::AudioPluginFormatManager());
       #if defined(_MSC_VER)
        #pragma warning(push)
        #pragma warning(disable: 4996)
       #elif defined(__GNUC__)
        #pragma GCC diagnostic push
        #pragma GCC diagnostic ignored "-Wdeprecated-declarations"
       #endif
        formatManager->addDefaultFormats();
       #if defined(_MSC_VER)
        #pragma warning(pop)
       #elif defined(__GNUC__)
        #pragma GCC diagnostic pop
       #endif
        const juce::String e = deviceManager->initialise (0, 2, nullptr, true);
        (void) e; // brak karty przy starcie nie jest błędem — program otworzy wybraną przy odtwarzaniu
        deviceManager->closeAudioDevice();
        {
            std::lock_guard<std::mutex> lk (startMutex);
            started = true;
            initOk = true;
        }
        startCv.notify_all();
        juce::MessageManager::getInstance()->runDispatchLoop();
    }

    template <typename F>
    void onMessageThread (F&& f)
    {
        auto* mm = juce::MessageManager::getInstanceWithoutCreating();
        if (mm == nullptr) return;
        if (mm->isThisTheMessageThread()) { f(); return; }
        using Fn = std::remove_reference_t<F>;
        struct Ctx { Fn* fn; };
        Ctx ctx { &f };
        mm->callFunctionOnMessageThread ([] (void* p) -> void*
        {
            (*static_cast<Ctx*> (p)->fn)();
            return nullptr;
        }, &ctx);
    }

    template <typename F>
    void withPlugin (const std::string& key, F&& f)
    {
        HostedPlugin* p = nullptr;
        {
            std::lock_guard<std::mutex> lk (pluginMutex);
            auto it = plugins.find (key);
            if (it != plugins.end()) p = it->second.get();
        }
        if (p == nullptr || p->inst == nullptr) return;
        onMessageThread ([&] { f (*p); });
    }

    static bool applyState (HostedPlugin& p, const std::string& b64)
    {
        juce::MemoryOutputStream mo;
        if (! juce::Base64::convertFromBase64 (mo, juce::String (b64))) return false;
        if (mo.getDataSize() == 0) return false;
        p.inst->setStateInformation (mo.getData(), (int) mo.getDataSize());
        return true;
    }

    double currentRate() const
    {
        if (auto* d = deviceManager ? deviceManager->getCurrentAudioDevice() : nullptr) return d->getCurrentSampleRate();
        const double r = engine.sampleRate();
        return r > 0 ? r : 44100.0;
    }

    static int pluginBlock() { return 8192; } // największy blok, jaki silnik poda wtyczce

    // --- AudioIODeviceCallback ---
    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int numOut, int numSamples,
                                           const juce::AudioIODeviceCallbackContext&) override
    {
        const auto t0 = std::chrono::steady_clock::now();
        engine.renderToDevice (out, numOut, numSamples);
        const double dt = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        engine.measureLoad (dt, numSamples);
        if (currentDevice != nullptr) devXruns.store (currentDevice->getXRunCount());
    }

    void audioDeviceAboutToStart (juce::AudioIODevice* d) override
    {
        currentDevice = d;
        const double sr = d->getCurrentSampleRate();
        {
            std::lock_guard<std::mutex> lk (infoMutex);
            devRate = sr;
            devBlock = d->getCurrentBufferSizeSamples();
            devOutputs = d->getActiveOutputChannels().countNumberOfSetBits();
            devLatencyMs = sr > 0 ? 1000.0 * d->getOutputLatencyInSamples() / sr : 0.0;
            devName = d->getName().toStdString();
        }
        std::lock_guard<std::mutex> lk (pluginMutex);
        for (auto& kv : plugins) kv.second->prepare (sr, pluginBlock());
    }

    void audioDeviceStopped() override
    {
        currentDevice = nullptr;
    }
};

std::unique_ptr<HostLayer> createHostLayer (Engine& engine)
{
    return std::unique_ptr<HostLayer> (new JuceHost (engine));
}

int hostTakeTransportRequests() { return gTransportRequests.exchange (0); }
int hostTakeSaveRequests() { return gSaveRequests.exchange (0); }

} // namespace mydaw
