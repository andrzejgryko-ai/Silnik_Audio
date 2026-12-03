// Interfejs wtyczki widziany przez rdzeń silnika. Implementacje: wtyczki VST3 (warstwa JUCE) oraz proste
// wbudowane „wtyczki testowe” (do testów rdzenia bez JUCE).
#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace mydaw {

struct TransportInfo
{
    bool playing = false;
    int64_t positionSamples = 0;
    double sampleRate = 44100.0;
    double bpm = 120.0;
    int timeSigNum = 4;
    int timeSigDen = 4;
};

class IPlugin
{
public:
    virtual ~IPlugin() = default;
    // Wywoływane w wątku audio. ch[0..numChannels-1] — bufory do przetworzenia w miejscu (numSamples próbek).
    virtual void process (float* const* ch, int numChannels, int numSamples, const TransportInfo& t) = 0;
    // Czy wtyczka jest włączona (wyłączona / z błędem = pomijana w łańcuchu).
    virtual bool active() const { return true; }
};

// --- wtyczki testowe (rdzeń bez JUCE) ---
// „builtin:gain:<dB>” — zmiana głośności; „builtin:invert” — odwrócenie fazy; „builtin:pos” — zapisuje ostatnią pozycję.
class BuiltinGain : public IPlugin
{
public:
    explicit BuiltinGain (float g) : gain (g) {}
    void process (float* const* ch, int nc, int n, const TransportInfo&) override
    {
        for (int c = 0; c < nc; ++c)
            for (int i = 0; i < n; ++i) ch[c][i] *= gain;
    }
    float gain;
};

class BuiltinPosProbe : public IPlugin
{
public:
    void process (float* const*, int, int, const TransportInfo& t) override
    {
        lastPos = t.positionSamples;
        lastPlaying = t.playing;
        ++calls;
    }
    int64_t lastPos = -1;
    bool lastPlaying = false;
    int64_t calls = 0;
};

} // namespace mydaw
