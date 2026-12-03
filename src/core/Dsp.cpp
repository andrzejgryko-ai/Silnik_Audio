#include "Dsp.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mydaw {

static inline double dbToLin (double db) { return std::pow (10.0, db / 20.0); }

// ------------------------------------------------------------------------------------------- miernik
void LevelMeter::resetStats()
{
    hasMax = hasMin = hasAvg = false;
    maxPeakDb = minDb = avgRmsDb = FLOOR_DB;
    clipCount = 0;
    energySum = 0.0;
    energyCount = 0.0;
}

void LevelMeter::processSilence (int n)
{
    if (n <= 0) return;
    const double rel = std::exp (-(double) n / std::max (1.0, sampleRate * RELEASE_SEC));
    for (int c = 0; c < 2; ++c)
    {
        peakCh[c] *= rel;
        instantDbCh[c] = std::max (FLOOR_DB, 20.0 * std::log10 (std::max (peakCh[c], 1e-6)));
        rmsDbCh[c] = FLOOR_DB;
    }
    peakLinear = std::max (peakCh[0], peakCh[1]);
}

void LevelMeter::process (const float* L, const float* R, int n)
{
    if (n <= 0) return;
    double pk[2] = { 0.0, 0.0 }, ms[2] = { 0.0, 0.0 };
    const float* chs[2] = { L, R };
    for (int c = 0; c < 2; ++c)
    {
        float p = 0.f;
        double e = 0.0;
        const float* x = chs[c];
        for (int i = 0; i < n; ++i)
        {
            const float a = std::fabs (x[i]);
            if (a > p) p = a;
            e += (double) x[i] * (double) x[i];
        }
        pk[c] = p;
        ms[c] = e / (double) n;
    }
    const double absPeak = std::max (pk[0], pk[1]);
    const double meanSq = 0.5 * (ms[0] + ms[1]);
    for (int c = 0; c < 2; ++c)
        rmsDbCh[c] = std::max (FLOOR_DB, 10.0 * std::log10 (std::max (ms[c], 1e-12)));

    const double rel = std::exp (-(double) n / std::max (1.0, sampleRate * RELEASE_SEC));
    for (int c = 0; c < 2; ++c)
    {
        peakCh[c] = (pk[c] >= peakCh[c]) ? pk[c] : peakCh[c] * rel + pk[c] * (1.0 - rel);
        instantDbCh[c] = std::max (FLOOR_DB, 20.0 * std::log10 (std::max (peakCh[c], 1e-6)));
    }
    peakLinear = std::max (peakCh[0], peakCh[1]);
    const double instantDb = std::max (instantDbCh[0], instantDbCh[1]);

    const double peakDb = 20.0 * std::log10 (std::max (absPeak, 1e-9));
    if (peakDb > SIGNAL_DB)
    {
        maxPeakDb = hasMax ? std::max (maxPeakDb, peakDb) : peakDb;
        hasMax = true;
        minDb = hasMin ? std::min (minDb, instantDb) : instantDb;
        hasMin = true;
        energySum += meanSq * n;
        energyCount += n;
        if (energyCount > 0 && energySum > 0.0)
        {
            avgRmsDb = 10.0 * std::log10 (energySum / energyCount);
            hasAvg = true;
        }
    }
    if (absPeak >= 1.0) ++clipCount;
}

void LevelMeter::publish (MeterSnapshot& s) const
{
    s.instL.store ((float) instantDbCh[0], std::memory_order_relaxed);
    s.instR.store ((float) instantDbCh[1], std::memory_order_relaxed);
    s.rmsL.store ((float) rmsDbCh[0], std::memory_order_relaxed);
    s.rmsR.store ((float) rmsDbCh[1], std::memory_order_relaxed);
    s.maxPeakDb.store ((float) maxPeakDb, std::memory_order_relaxed);
    s.minDb.store ((float) minDb, std::memory_order_relaxed);
    s.avgRmsDb.store ((float) avgRmsDb, std::memory_order_relaxed);
    s.hasMax.store (hasMax ? 1 : 0, std::memory_order_relaxed);
    s.hasMin.store (hasMin ? 1 : 0, std::memory_order_relaxed);
    s.hasAvg.store (hasAvg ? 1 : 0, std::memory_order_relaxed);
    s.clipCount.store (clipCount, std::memory_order_relaxed);
    s.peakLinear.store ((float) peakLinear, std::memory_order_relaxed);
}

// ------------------------------------------------------------------------------------------- tor kanału
void ChannelStrip::segmentLevels (const float* L, const float* R, int n, int step, std::vector<double>& out) const
{
    const int m = (n + step - 1) / step;
    out.assign ((size_t) m, 0.0);
    for (int k = 0; k < m; ++k)
    {
        float mx = 0.f;
        const int a = k * step, b = std::min (n, a + step);
        for (int i = a; i < b; ++i)
            mx = std::max (mx, std::max (std::fabs (L[i]), std::fabs (R[i])));
        out[(size_t) k] = (double) mx;
    }
}

void ChannelStrip::processEq (float* L, float* R, int n, const StripParams& p)
{
    constexpr int D = EQ_DELAY, H = 2 * EQ_DELAY;
    if (! eqHistValid)
    {
        std::memset (eqHist, 0, sizeof (eqHist));
        eqHistValid = true;
    }
    float* chs[2] = { L, R };
    const double lowG = dbToLin (p.eqLowDb), midG = dbToLin (p.eqMidDb), highG = dbToLin (p.eqHighDb);
    const int h = EQ_HIGH_TAPS / 2;
    std::vector<float>& ext = scratch;
    ext.resize ((size_t) (H + n));
    for (int c = 0; c < 2; ++c)
    {
        float* x = chs[c];
        std::memcpy (ext.data(), eqHist[c], sizeof (float) * H);
        std::memcpy (ext.data() + H, x, sizeof (float) * (size_t) n);
        // historia na następny blok: ostatnie 2D próbek
        std::memcpy (eqHist[c], ext.data() + n, sizeof (float) * H);
        if (! p.eqOn) continue;
        // pasma: low = średnia 31 próbek (ext[i..i+30]), short = średnia 7 próbek wokół środka, center = ext[i+D]
        double sLow = 0.0;
        for (int k = 0; k < EQ_LOW_TAPS; ++k) sLow += ext[(size_t) k];
        double sShort = 0.0;
        for (int k = 0; k < EQ_HIGH_TAPS; ++k) sShort += ext[(size_t) (D - h + k)];
        for (int i = 0; i < n; ++i)
        {
            if (i > 0)
            {
                sLow += (double) ext[(size_t) (i + EQ_LOW_TAPS - 1)] - (double) ext[(size_t) (i - 1)];
                sShort += (double) ext[(size_t) (D - h + i + EQ_HIGH_TAPS - 1)] - (double) ext[(size_t) (D - h + i - 1)];
            }
            const double low = sLow / EQ_LOW_TAPS;
            const double shrt = sShort / EQ_HIGH_TAPS;
            const double center = ext[(size_t) (D + i)];
            const double high = center - shrt;
            const double mid = shrt - low;
            x[i] = (float) (low * lowG + mid * midG + high * highG);
        }
    }
}

void ChannelStrip::silentBlock (float* L, float* R, int n, const StripParams& p, bool updateMeter, bool keepPrepan,
                                float* prepanL, float* prepanR)
{
    std::fill (L, L + n, 0.f);
    std::fill (R, R + n, 0.f);
    const double sr = std::max (1.0, sampleRate);
    if (p.compOn)
    {
        const double relC = std::exp (-1.0 / std::max (1.0, (p.compReleaseMs / 1000.0) * sr));
        compEnv *= std::pow (relC, (double) n);
    }
    compGrDb = 0.0;
    if (p.gateOn)
    {
        if (gateHold > 0)
            gateHold = std::max<int64_t> (0, gateHold - n);
        else
        {
            const double rng = dbToLin (p.gateRangeDb);
            const double rel = std::exp (-1.0 / std::max (1.0, (p.gateReleaseMs / 1000.0) * sr));
            gateEnv = rng + (gateEnv - rng) * std::pow (rel, (double) n);
        }
        gateIsOpen = gateEnv > 0.5;
    }
    if (eqHistValid) std::memset (eqHist, 0, sizeof (eqHist));
    if (satPrevValid) satPrev[0] = satPrev[1] = 0.f;
    if (keepPrepan && prepanL != nullptr)
    {
        std::fill (prepanL, prepanL + n, 0.f);
        std::fill (prepanR, prepanR + n, 0.f);
    }
    if (updateMeter) meter.processSilence (n);
}

void ChannelStrip::process (float* L, float* R, int n, IPlugin* const* chain, int chainLen, const TransportInfo& t,
                            const StripParams& p, const float* autoGain, bool updateMeter, bool keepPrepan,
                            float* prepanL, float* prepanR)
{
    if (p.mute)
    {
        std::fill (L, L + n, 0.f);
        std::fill (R, R + n, 0.f);
        if (updateMeter) meter.process (L, R, n);
        compGrDb = 0.0;
        if (keepPrepan && prepanL != nullptr)
        {
            std::fill (prepanL, prepanL + n, 0.f);
            std::fill (prepanR, prepanR + n, 0.f);
        }
        return;
    }
    if (n <= 0) return;

    int activePlugins = 0;
    for (int k = 0; k < chainLen; ++k)
        if (chain[k] != nullptr && chain[k]->active()) ++activePlugins;

    if (quiet && chainLen == 0)
    {
        bool anyNonZero = false;
        for (int i = 0; i < n && ! anyNonZero; ++i) anyNonZero = (L[i] != 0.f) || (R[i] != 0.f);
        if (! anyNonZero)
        {
            silentBlock (L, R, n, p, updateMeter, keepPrepan, prepanL, prepanR);
            return;
        }
    }

    // 0. trim wejściowy
    if (p.inputGainDb != 0.0)
    {
        const float g = (float) dbToLin (p.inputGainDb);
        for (int i = 0; i < n; ++i) { L[i] *= g; R[i] *= g; }
    }
    // 1. faza
    if (p.phaseInvert)
        for (int i = 0; i < n; ++i) { L[i] = -L[i]; R[i] = -R[i]; }

    const double sr = sampleRate;
    std::vector<double> levels;

    // 2. bramka
    if (p.gateOn)
    {
        const double threshLin = dbToLin (p.gateThreshDb);
        const double rangeLin = dbToLin (p.gateRangeDb);
        const double att = std::exp (-1.0 / std::max (1.0, (p.gateAttackMs / 1000.0) * sr));
        const double rel = std::exp (-1.0 / std::max (1.0, (p.gateReleaseMs / 1000.0) * sr));
        const int64_t holdSamples = (int64_t) ((p.gateHoldMs / 1000.0) * sr);
        const int step = 16;
        segmentLevels (L, R, n, step, levels);
        double env = gateEnv;
        int64_t hold = gateHold;
        const double cAtt = std::pow (att, step), cRel = std::pow (rel, step);
        for (size_t k = 0; k < levels.size(); ++k)
        {
            const double lvl = levels[k];
            double target;
            if (lvl >= threshLin) { target = 1.0; hold = holdSamples; }
            else if (hold > 0) { target = 1.0; hold -= step; }
            else target = rangeLin;
            const double c = target > env ? cAtt : cRel;
            env = c * env + (1.0 - c) * target;
            const float g = (float) env;
            const int a = (int) k * step, b = std::min (n, a + step);
            for (int i = a; i < b; ++i) { L[i] *= g; R[i] *= g; }
        }
        gateEnv = env;
        gateHold = hold;
        gateIsOpen = env > 0.5;
    }
    else
        gateIsOpen = true;

    // 3. EQ (historia przenoszona zawsze)
    processEq (L, R, n, p);

    // 4. kompresor
    if (p.compOn)
    {
        const double thresh = p.compThreshDb;
        const double ratio = std::max (1.0, p.compRatio);
        const double knee = std::max (0.0, p.compKneeDb);
        const double makeup = dbToLin (p.compMakeupDb);
        const double att = std::exp (-1.0 / std::max (1.0, (p.compAttackMs / 1000.0) * sr));
        const double rel = std::exp (-1.0 / std::max (1.0, (p.compReleaseMs / 1000.0) * sr));
        const int step = 16;
        segmentLevels (L, R, n, step, levels);
        double env = compEnv, lastGr = 0.0;
        const double cAtt = std::pow (att, step), cRel = std::pow (rel, step);
        const double loK = thresh - knee / 2.0, hiK = thresh + knee / 2.0;
        const double slope = 1.0 - 1.0 / ratio;
        for (size_t k = 0; k < levels.size(); ++k)
        {
            const double lvl = levels[k];
            const double c = lvl > env ? cAtt : cRel;
            env = c * env + (1.0 - c) * lvl;
            const double envDb = env > 1e-6 ? 20.0 * std::log10 (env) : -120.0;
            double over;
            if (knee > 0.0 && loK < envDb && envDb < hiK) { const double x = envDb - loK; over = x * x / (2.0 * knee); }
            else if (envDb > thresh) over = envDb - thresh;
            else over = 0.0;
            const double gr = over * slope;
            lastGr = gr;
            const float g = (float) (gr != 0.0 ? std::pow (10.0, -gr / 20.0) * makeup : makeup);
            const int a = (int) k * step, b = std::min (n, a + step);
            for (int i = a; i < b; ++i) { L[i] *= g; R[i] *= g; }
        }
        compEnv = env;
        compGrDb = lastGr;
    }
    else
        compGrDb = 0.0;

    // 5. saturator
    if (p.satOn)
    {
        const float drive = (float) dbToLin (p.satDriveDb);
        const double tanhDrive = std::max (1.0, std::tanh ((double) drive));
        const double mix = std::min (1.0, std::max (0.0, p.satMix));
        const float outTrim = (float) dbToLin (p.satOutputDb);
        const bool tone = std::fabs (p.satTone) > 0.05;
        if (! satPrevValid) { satPrev[0] = satPrev[1] = 0.f; satPrevValid = true; }
        float* chs[2] = { L, R };
        for (int c = 0; c < 2; ++c)
        {
            float* x = chs[c];
            float prevWet = satPrev[c];
            float lastRaw = 0.f;
            for (int i = 0; i < n; ++i)
            {
                const float dry = x[i];
                const float d = dry * drive;
                float wet;
                if (p.satMode == 1) wet = (float) (std::tanh ((double) (d + 0.15f * d * d)) / tanhDrive);
                else if (p.satMode == 2)
                {
                    float w = std::min (1.2f, std::max (-1.2f, d));
                    wet = (float) ((w - (w * w * w) / 4.5f) / std::max (1.0, (double) drive * 0.65));
                }
                else wet = (float) (std::tanh ((double) d) / tanhDrive);
                const float raw = wet;
                if (tone) wet = wet + (float) p.satTone * 0.35f * (raw - prevWet);
                prevWet = raw;
                lastRaw = raw;
                x[i] = (float) (((1.0 - mix) * dry + mix * wet)) * outTrim;
            }
            satPrev[c] = lastRaw;
        }
    }

    // 6. wtyczki
    if (activePlugins > 0)
    {
        float* chs[2] = { L, R };
        for (int k = 0; k < chainLen; ++k)
            if (chain[k] != nullptr && chain[k]->active())
                chain[k]->process (chs, 2, n, t);
    }

    // 7. głośność (fader albo automatyka) + panorama
    if (autoGain != nullptr)
        for (int i = 0; i < n; ++i) { L[i] *= autoGain[i]; R[i] *= autoGain[i]; }
    else
    {
        const double g = dbToLin (p.gainDb);
        if (g != 1.0)
        {
            const float gf = (float) g;
            for (int i = 0; i < n; ++i) { L[i] *= gf; R[i] *= gf; }
        }
    }
    if (keepPrepan && prepanL != nullptr)
    {
        std::memcpy (prepanL, L, sizeof (float) * (size_t) n);
        std::memcpy (prepanR, R, sizeof (float) * (size_t) n);
    }
    const double ang = (p.pan + 1.0) * (3.14159265358979323846 / 4.0);
    const float gl = (float) std::cos (ang), gr = (float) std::sin (ang);
    for (int i = 0; i < n; ++i) { L[i] *= gl; R[i] *= gr; }

    // 8. miernik
    if (updateMeter) meter.process (L, R, n);
    bool any = false;
    for (int i = 0; i < n && ! any; ++i) any = (L[i] != 0.f) || (R[i] != 0.f);
    quiet = ! any;
}

} // namespace mydaw
