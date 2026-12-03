// Tor DSP kanału (Gate -> EQ -> Kompresor -> Saturator -> wtyczki -> głośność/panorama -> miernik).
// Przeniesiony 1:1 z dsp_engine.py (ChannelStripProcessor / LevelMeter), żeby oba silniki brzmiały tak samo.
#pragma once

#include "Plugin.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace mydaw {

struct StripParams
{
    bool mute = false;
    bool phaseInvert = false;
    double inputGainDb = 0.0;
    double gainDb = 0.0;
    double pan = 0.0;

    bool gateOn = false;
    double gateThreshDb = -50.0, gateRangeDb = -80.0, gateAttackMs = 1.0, gateReleaseMs = 100.0, gateHoldMs = 50.0;

    bool eqOn = false;
    double eqLowDb = 0.0, eqMidDb = 0.0, eqHighDb = 0.0;

    bool compOn = false;
    double compThreshDb = -20.0, compRatio = 4.0, compKneeDb = 6.0, compMakeupDb = 0.0, compAttackMs = 10.0, compReleaseMs = 100.0;

    bool satOn = false;
    int satMode = 0; // 0 Tape, 1 Tube, 2 Transistor
    double satDriveDb = 0.0, satTone = 0.0, satMix = 1.0, satOutputDb = 0.0;
};

// Odczyt miernika z innego wątku (GUI) — wartości atomowe zapisywane przez wątek audio.
struct MeterSnapshot
{
    std::atomic<float> instL { -60.f }, instR { -60.f }, rmsL { -60.f }, rmsR { -60.f };
    std::atomic<float> maxPeakDb { -60.f }, minDb { -60.f }, avgRmsDb { -60.f };
    std::atomic<int> hasMax { 0 }, hasMin { 0 }, hasAvg { 0 };
    std::atomic<int> clipCount { 0 };
    std::atomic<float> compGrDb { 0.f };
    std::atomic<int> gateOpen { 1 };
    std::atomic<float> peakLinear { 0.f };
};

class LevelMeter
{
public:
    static constexpr double FLOOR_DB = -60.0, SIGNAL_DB = -59.0, RELEASE_SEC = 0.12;
    double sampleRate = 44100.0;

    void resetStats();
    void processSilence (int n);
    void process (const float* L, const float* R, int n);
    void publish (MeterSnapshot& s) const;

    double instantDbCh[2] { FLOOR_DB, FLOOR_DB };
    double rmsDbCh[2] { FLOOR_DB, FLOOR_DB };
    double peakCh[2] { 0.0, 0.0 };
    double peakLinear = 0.0;
    bool hasMax = false, hasMin = false, hasAvg = false;
    double maxPeakDb = FLOOR_DB, minDb = FLOOR_DB, avgRmsDb = FLOOR_DB;
    int clipCount = 0;
    double energySum = 0.0;
    double energyCount = 0.0;
};

class ChannelStrip
{
public:
    static constexpr int EQ_LOW_TAPS = 31, EQ_HIGH_TAPS = 7, EQ_DELAY = 15;

    explicit ChannelStrip (double sr = 44100.0) { setSampleRate (sr); }
    void setSampleRate (double sr) { sampleRate = sr; meter.sampleRate = sr; }

    // Przetwarza blok (L, R) w miejscu. chain: lista wtyczek (może być pusta = brak łańcucha).
    // autoGain: krzywa głośności z automatyki (n próbek) albo nullptr. prepanL/R: kopia po faderze przed panoramą.
    void process (float* L, float* R, int n, IPlugin* const* chain, int chainLen, const TransportInfo& t,
                  const StripParams& p, const float* autoGain, bool updateMeter, bool keepPrepan,
                  float* prepanL, float* prepanR);

    LevelMeter meter;
    double compGrDb = 0.0;
    bool gateIsOpen = true;
    bool quiet = false;

private:
    double sampleRate = 44100.0;
    double gateEnv = 0.0;
    int64_t gateHold = 0;
    double compEnv = 0.0;
    bool eqHistValid = false;
    float eqHist[2][2 * EQ_DELAY] {};
    bool satPrevValid = false;
    float satPrev[2] { 0.f, 0.f };
    std::vector<float> scratch; // poziomy odcinków / krzywe

    void silentBlock (float* L, float* R, int n, const StripParams& p, bool updateMeter, bool keepPrepan,
                      float* prepanL, float* prepanR);
    void processEq (float* L, float* R, int n, const StripParams& p);
    void segmentLevels (const float* L, const float* R, int n, int step, std::vector<double>& out) const;
};

} // namespace mydaw
