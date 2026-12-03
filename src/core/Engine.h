// Rdzeń silnika MyDAW: graf miksera (ścieżki, klipy, szyny, Master), odtwarzanie, metronom, odsłuch, mierniki.
// Bez zależności od JUCE — kartę dźwiękową i wtyczki VST3 dostarcza warstwa JUCE (src/juce).
//
// Wątki:
//  * wątek sterujący (Python): commit() buduje nowy graf i podmienia go atomowo; czeka, aż wątek audio
//    przestanie używać starego, zanim go usunie,
//  * wątek audio: render() — bez alokacji i bez blokad.
#pragma once

#include "Dsp.h"
#include "Json.h"
#include "Plugin.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace mydaw {

struct BufferRef
{
    const float* data = nullptr; // układ (kanały, ramki), C-contiguous — pamięć należy do Pythona (numpy)
    int channels = 0;
    int64_t frames = 0;
};

struct GainOp
{
    int type = 0; // 0 gain, 1 fade_in, 2 fade_out, 3 peaks
    double start = 0.0, end = 0.0, value = 1.0; // w próbkach pliku
    std::vector<double> regStart, regEnd, regVal; // dla „peaks” (próbki)
};

struct ClipDesc
{
    BufferRef buf;
    int64_t start = 0, single = 0, loops = 1, offset = 0; // próbki
    std::vector<GainOp> ops;
    std::vector<IPlugin*> fx;
    bool hasFx = false;
};

struct SendDesc
{
    int target = -1;
    float gL = 0.f, gR = 0.f;
};

struct ChannelState
{
    ChannelStrip strip;
    MeterSnapshot snap;
};

struct ChannelDesc
{
    std::string id, name;
    int kind = 0; // 0 ścieżka, 1 szyna, 2 Master
    StripParams p;
    bool audible = true;
    std::vector<IPlugin*> chain;
    std::vector<ClipDesc> clips;
    int out = -1;
    int selfBuf = -1; // szyna: indeks bufora wejściowego (jej nazwa)
    std::vector<SendDesc> sends;
    std::vector<double> autoT, autoDb; // sekundy, dB
    ChannelState* state = nullptr;
};

struct Graph
{
    double sr = 44100.0;
    int maxBlock = 4096;
    std::vector<ChannelDesc> tracks, buses;
    ChannelDesc master;
    bool hasMaster = false;
    int numBusBuffers = 1;
    int masterBuf = 0;
    int64_t clipFxTail = 0;
    // metronom
    bool metroOn = false;
    double bpm = 120.0;
    int num = 4, den = 4;
    float metroGain = 0.f;
    bool metroAccent = true;
    BufferRef clickAccent, clickNormal;
    // bufory robocze (alokowane przy budowie grafu)
    std::vector<std::vector<float>> busBuf; // [indeks][2*maxBlock]
    std::vector<float> trkL, trkR, tmpL, tmpR, preL, preR, autoCurve, zeros, outL, outR;
};

struct EngineStats
{
    std::atomic<double> loadAvg { 0.0 }, loadPeak { 0.0 };
    std::atomic<int64_t> overloads { 0 };
};

class Engine
{
public:
    Engine();
    ~Engine();

    // --- bufory dźwięku (pamięć Pythona) ---
    void setBuffer (const std::string& id, const float* data, int channels, int64_t frames);
    void removeBuffer (const std::string& id);

    // --- wtyczki: rejestr kluczy -> instancje (dostarczane przez warstwę JUCE albo testowe) ---
    void registerPlugin (const std::string& key, IPlugin* p);   // nie przejmuje własności
    void unregisterPlugin (const std::string& key);             // przed usunięciem instancji (graf już bez niej)
    IPlugin* findPlugin (const std::string& key) const;

    // --- graf ---
    bool commit (const std::string& json, std::string& error);

    // --- transport ---
    void setPosition (int64_t s) { pendingPos.store (s); posChanged.store (true); }
    int64_t position() const { return posChanged.load() ? pendingPos.load() : pos.load(); }
    void setPlaying (bool p) { playing.store (p); }
    bool isPlaying() const { return playing.load(); }
    double sampleRate() const { return currentSr.load(); }

    // --- odsłuch (edytor audio) ---
    bool startPreview (const std::string& bufferId);
    void stopPreview() { previewActive.store (false); }
    double previewSeconds() const; // -1 gdy nie gra

    // --- wątek audio: wyjście (kanały wyjścia karty) ---
    void renderToDevice (float* const* out, int numOut, int frames);
    // --- render offline (eksport / testy): 2 kanały planarnie, przesuwa pozycję ---
    void renderOffline (float* L, float* R, int frames);

    // --- mierniki ---
    bool readMeter (const std::string& id, float* out14) const;
    // ostatnie próbki wyjścia Master (analizator widma); zwraca liczbę skopiowanych ramek
    int readScope (float* outL, float* outR, int n) const;
    static constexpr int kScopeSize = 16384; // potęga 2
    void resetMeterStats() { resetStatsRequest.store (true); }

    EngineStats stats;
    void measureLoad (double seconds, int frames);

private:
    std::map<std::string, BufferRef> buffers;
    std::map<std::string, IPlugin*> plugins;
    std::map<std::string, std::unique_ptr<ChannelState>> states;
    std::vector<std::unique_ptr<ChannelState>> retiredStates;
    mutable std::mutex ctrlMutex; // tylko wątek sterujący

    std::atomic<Graph*> current { nullptr };
    std::atomic<Graph*> inUse { nullptr };
    std::atomic<int64_t> pos { 0 }, pendingPos { 0 };
    std::atomic<bool> posChanged { false };
    std::atomic<bool> playing { false };
    std::atomic<double> currentSr { 44100.0 };
    std::atomic<bool> resetStatsRequest { false };

    std::atomic<bool> previewActive { false };
    BufferRef previewBuf;
    std::atomic<int64_t> previewPos { 0 };
    std::atomic<double> previewSr { 44100.0 };

    // wyjście na kanały karty
    std::atomic<int> outFirst { 0 }, outFirst2 { -1 };
    float scopeL[kScopeSize] {}, scopeR[kScopeSize] {};
    std::atomic<int64_t> scopeW { 0 };
    void scopeWrite (const float* L, const float* R, int n);

    void retire (Graph* g);
    void renderBlock (Graph& g, float* L, float* R, int frames, int64_t start);
    void mixClip (const ClipDesc& c, float* L, float* R, int64_t start, int frames) const;
    void processChannel (Graph& g, ChannelDesc& ch, float* L, float* R, int frames, const TransportInfo& t,
                         int64_t start, bool keepPrepan);
    void addSends (Graph& g, const ChannelDesc& ch, int frames);
    void addMetronome (Graph& g, float* L, float* R, int frames, int64_t start) const;
    bool parseChannel (const JVal& j, ChannelDesc& ch, const std::map<std::string, int>& busIdx, double sr,
                       std::string& err);
    BufferRef findBuffer (const std::string& id) const;
};

} // namespace mydaw
