// Warstwa „systemowa” silnika: karta dźwiękowa i wtyczki VST3. Implementacja JUCE (src/juce/JuceHost.cpp);
// bez JUCE (testy rdzenia) — wersja pusta, która zgłasza „niedostępne”.
#pragma once

#include "core/Engine.h"

#include <memory>
#include <string>

namespace mydaw {

class HostLayer
{
public:
    virtual ~HostLayer() = default;
    virtual bool available() const { return false; }

    // karty: listy rozdzielone znakiem nowej linii
    virtual std::string deviceTypes() { return {}; }
    virtual std::string deviceNames (const std::string& type, bool output) { (void) type; (void) output; return {}; }
    virtual bool openDevice (const std::string& type, const std::string& outName, const std::string& inName,
                             double sampleRate, int blockSize, std::string& err)
    {
        (void) type; (void) outName; (void) inName; (void) sampleRate; (void) blockSize;
        err = "silnik zbudowany bez obsługi kart dźwiękowych (bez JUCE)";
        return false;
    }
    virtual void closeDevice() {}
    // [częstotliwość, bufor, liczba wyjść, opóźnienie ms, xruny]
    virtual void deviceInfo (double* out5) { for (int i = 0; i < 5; ++i) out5[i] = 0.0; }
    virtual std::string deviceName() { return {}; }

    // wtyczki
    virtual bool loadPlugin (const std::string& key, const std::string& path, const std::string& stateB64, std::string& err)
    {
        (void) key; (void) path; (void) stateB64;
        err = "silnik zbudowany bez obsługi wtyczek VST3 (bez JUCE)";
        return false;
    }
    virtual void unloadPlugin (const std::string& key) { (void) key; }
    virtual std::string pluginState (const std::string& key) { (void) key; return {}; }
    virtual bool setPluginState (const std::string& key, const std::string& b64) { (void) key; (void) b64; return false; }
    virtual std::string pluginInfo (const std::string& key) { (void) key; return "{}"; }
    virtual int paramCount (const std::string& key) { (void) key; return 0; }
    virtual bool paramGet (const std::string& key, int idx, float& value, std::string& name, std::string& text)
    {
        (void) key; (void) idx; (void) value; (void) name; (void) text;
        return false;
    }
    virtual bool paramSet (const std::string& key, int idx, float value) { (void) key; (void) idx; (void) value; return false; }
    virtual void setBypass (const std::string& key, bool b) { (void) key; (void) b; }
    virtual bool showEditor (const std::string& key, const std::string& title) { (void) key; (void) title; return false; }
    virtual void closeEditor (const std::string& key) { (void) key; }
    virtual bool editorOpen (const std::string& key) { (void) key; return false; }
};

// Tworzona przez capi.cpp; w wersji z JUCE zwraca JuceHost.
std::unique_ptr<HostLayer> createHostLayer (Engine& engine);

} // namespace mydaw
