#include "Engine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>

namespace mydaw {

static inline double dbToLin (double db) { return std::pow (10.0, db / 20.0); }
static constexpr double SEND_OFF_DB = -60.0;
static constexpr double MAX_CLICK_SEC = 0.12;

Engine::Engine() = default;

Engine::~Engine()
{
    Graph* g = current.exchange (nullptr);
    retire (g);
}

// ------------------------------------------------------------------------------------------- bufory, wtyczki
void Engine::setBuffer (const std::string& id, const float* data, int channels, int64_t frames)
{
    std::lock_guard<std::mutex> lk (ctrlMutex);
    buffers[id] = BufferRef { data, channels, frames };
}

void Engine::removeBuffer (const std::string& id)
{
    std::lock_guard<std::mutex> lk (ctrlMutex);
    buffers.erase (id);
}

BufferRef Engine::findBuffer (const std::string& id) const
{
    auto it = buffers.find (id);
    return it == buffers.end() ? BufferRef {} : it->second;
}

void Engine::registerPlugin (const std::string& key, IPlugin* p)
{
    std::lock_guard<std::mutex> lk (ctrlMutex);
    plugins[key] = p;
}

void Engine::unregisterPlugin (const std::string& key)
{
    std::lock_guard<std::mutex> lk (ctrlMutex);
    plugins.erase (key);
}

IPlugin* Engine::findPlugin (const std::string& key) const
{
    auto it = plugins.find (key);
    return it == plugins.end() ? nullptr : it->second;
}

// ------------------------------------------------------------------------------------------- graf
static StripParams parseStrip (const JVal& j)
{
    StripParams p;
    p.mute = j["mute"].boolean();
    p.phaseInvert = j["phase"].boolean();
    p.inputGainDb = j["input_gain_db"].num (0.0);
    p.gainDb = j["gain_db"].num (0.0);
    p.pan = j["pan"].num (0.0);
    const JVal& g = j["gate"];
    p.gateOn = g["on"].boolean();
    p.gateThreshDb = g["thresh_db"].num (-50.0);
    p.gateRangeDb = g["range_db"].num (-80.0);
    p.gateAttackMs = g["attack_ms"].num (1.0);
    p.gateReleaseMs = g["release_ms"].num (100.0);
    p.gateHoldMs = g["hold_ms"].num (50.0);
    const JVal& e = j["eq"];
    p.eqOn = e["on"].boolean();
    p.eqLowDb = e["low_db"].num (0.0);
    p.eqMidDb = e["mid_db"].num (0.0);
    p.eqHighDb = e["high_db"].num (0.0);
    const JVal& c = j["comp"];
    p.compOn = c["on"].boolean();
    p.compThreshDb = c["thresh_db"].num (-20.0);
    p.compRatio = c["ratio"].num (4.0);
    p.compKneeDb = c["knee_db"].num (6.0);
    p.compMakeupDb = c["makeup_db"].num (0.0);
    p.compAttackMs = c["attack_ms"].num (10.0);
    p.compReleaseMs = c["release_ms"].num (100.0);
    const JVal& s = j["sat"];
    p.satOn = s["on"].boolean();
    const std::string mode = s["mode"].str ("Tape");
    p.satMode = mode == "Tube" ? 1 : (mode == "Transistor" ? 2 : 0);
    p.satDriveDb = s["drive_db"].num (0.0);
    p.satTone = s["tone"].num (0.0);
    p.satMix = s["mix"].num (1.0);
    p.satOutputDb = s["output_db"].num (0.0);
    return p;
}

bool Engine::parseChannel (const JVal& j, ChannelDesc& ch, const std::map<std::string, int>& busIdx, double sr,
                           std::string& err)
{
    ch.id = j["id"].str();
    ch.name = j["name"].str();
    if (ch.id.empty()) { err = "kanał bez id"; return false; }
    ch.p = parseStrip (j);
    ch.audible = j["audible"].boolean (true);
    for (const auto& k : j["plugins"].a)
        if (IPlugin* p = findPlugin (k.str()))
            ch.chain.push_back (p);
    const std::string out = j["out"].str();
    auto it = busIdx.find (out);
    ch.out = it == busIdx.end() ? -1 : it->second;
    for (const auto& s : j["sends"].a)
    {
        const std::string target = s["target"].str ("Brak");
        const double lvl = s["level_db"].num (-6.0);
        auto bt = busIdx.find (target);
        if (target == "Brak" || target == ch.name || bt == busIdx.end() || lvl <= SEND_OFF_DB) continue;
        const double g = dbToLin (lvl);
        const double th = (s["pan"].num (0.0) + 1.0) * (3.14159265358979323846 / 4.0);
        ch.sends.push_back (SendDesc { bt->second, (float) (g * std::cos (th)), (float) (g * std::sin (th)) });
    }
    for (const auto& pnt : j["auto"].a)
    {
        ch.autoT.push_back (pnt.at (0).num());
        ch.autoDb.push_back (pnt.at (1).num());
    }
    for (const auto& c : j["clips"].a)
    {
        ClipDesc cd;
        cd.buf = findBuffer (c["buf"].str());
        if (cd.buf.data == nullptr) continue; // bufor nie wczytany — jak w Pythonie: klip pominięty
        cd.start = c["start"].i64();
        cd.single = c["single"].i64();
        cd.loops = std::max<int64_t> (1, c["loops"].i64 (1));
        cd.offset = c["offset"].i64();
        if (cd.single <= 0) continue;
        for (const auto& o : c["ops"].a)
        {
            GainOp op;
            const std::string type = o["type"].str ("gain");
            op.type = type == "fade_in" ? 1 : (type == "fade_out" ? 2 : (type == "peaks" ? 3 : 0));
            op.start = o["start"].num() * sr;
            op.end = o["end"].num() * sr;
            op.value = o["value"].num (1.0);
            if (op.end <= op.start) continue;
            for (const auto& r : o["regions"].a)
            {
                op.regStart.push_back (r.at (0).num() * sr);
                op.regEnd.push_back (r.at (1).num() * sr);
                op.regVal.push_back (r.at (2).num (1.0));
            }
            cd.ops.push_back (std::move (op));
        }
        cd.hasFx = c["fx"].size() > 0;
        for (const auto& k : c["fx"].a)
            if (IPlugin* p = findPlugin (k.str()))
                cd.fx.push_back (p);
        ch.clips.push_back (std::move (cd));
    }
    return true;
}

bool Engine::commit (const std::string& json, std::string& error)
{
    std::unique_ptr<Graph> g (new Graph());
    std::vector<std::unique_ptr<ChannelState>> dropped;
    {
        std::lock_guard<std::mutex> lk (ctrlMutex);
        JVal j;
        try { j = JsonParser::parse (json); }
        catch (const std::exception& e) { error = e.what(); return false; }

        g->sr = std::max (8000.0, j["sr"].num (44100.0));
        g->maxBlock = (int) std::max<int64_t> (64, std::min<int64_t> (16384, j["block"].i64 (4096)));
        g->clipFxTail = (int64_t) (j["clip_fx_tail"].num (2.0) * g->sr);

        std::map<std::string, int> busIdx;
        for (const auto& n : j["bus_names"].a)
        {
            const std::string name = n.str();
            if (! busIdx.count (name)) { const int k = (int) busIdx.size(); busIdx[name] = k; }
        }
        if (! busIdx.count ("Master")) { const int k = (int) busIdx.size(); busIdx["Master"] = k; }
        g->numBusBuffers = (int) busIdx.size();
        g->masterBuf = busIdx["Master"];

        for (const auto& t : j["tracks"].a)
        {
            ChannelDesc ch;
            ch.kind = 0;
            if (! parseChannel (t, ch, busIdx, g->sr, error)) return false;
            g->tracks.push_back (std::move (ch));
        }
        for (const auto& b : j["buses"].a)
        {
            ChannelDesc ch;
            ch.kind = 1;
            if (! parseChannel (b, ch, busIdx, g->sr, error)) return false;
            if (ch.out < 0) ch.out = g->masterBuf; // jak w Pythonie: brak / nieznane wyjście szyny = Master
            auto si = busIdx.find (ch.name);
            ch.selfBuf = si == busIdx.end() ? -1 : si->second;
            g->buses.push_back (std::move (ch));
        }
        if (j["master"].isObj())
        {
            ChannelDesc ch;
            ch.kind = 2;
            if (! parseChannel (j["master"], ch, busIdx, g->sr, error)) return false;
            g->master = std::move (ch);
            g->hasMaster = true;
        }

        const JVal& m = j["metro"];
        g->metroOn = m["on"].boolean();
        g->bpm = m["bpm"].num (120.0);
        g->num = (int) m["num"].i64 (4);
        g->den = (int) m["den"].i64 (4);
        g->metroGain = (float) m["gain"].num (0.0);
        g->metroAccent = m["accent"].boolean (true);
        g->clickAccent = findBuffer (m["accent_buf"].str());
        g->clickNormal = findBuffer (m["normal_buf"].str());
        if (g->clickAccent.data == nullptr || g->clickNormal.data == nullptr) g->metroOn = false;

        outFirst.store ((int) j["out_first"].i64 (0));
        outFirst2.store ((int) j["out_first2"].i64 (-1));

        // stany kanałów (obwiednie, mierniki) przetrwają podmianę grafu
        if (j["fresh"].boolean())
            for (auto& kv : states) dropped.push_back (std::move (kv.second)), (void) 0;
        if (j["fresh"].boolean()) states.clear();
        std::map<std::string, bool> alive;
        auto bindState = [&] (ChannelDesc& ch)
        {
            auto& st = states[ch.id];
            if (! st) st.reset (new ChannelState());
            st->strip.setSampleRate (g->sr);
            ch.state = st.get();
            alive[ch.id] = true;
        };
        for (auto& ch : g->tracks) bindState (ch);
        for (auto& ch : g->buses) bindState (ch);
        if (g->hasMaster) bindState (g->master);
        for (auto it = states.begin(); it != states.end();)
        {
            if (! alive.count (it->first)) { dropped.push_back (std::move (it->second)); it = states.erase (it); }
            else ++it;
        }

        const size_t B = (size_t) g->maxBlock;
        g->busBuf.assign ((size_t) g->numBusBuffers, std::vector<float> (2 * B, 0.f));
        for (auto* v : { &g->trkL, &g->trkR, &g->tmpL, &g->tmpR, &g->preL, &g->preR, &g->autoCurve, &g->zeros,
                         &g->outL, &g->outR })
            v->assign (B, 0.f);
        currentSr.store (g->sr);
    }

    Graph* old = current.exchange (g.release(), std::memory_order_acq_rel);
    retire (old);
    dropped.clear(); // stany usuniętych kanałów — stary graf już nieużywany
    return true;
}

void Engine::retire (Graph* g)
{
    if (g == nullptr) return;
    // wątek audio mógł zacząć blok ze starym grafem — poczekaj, aż skończy (zwykle < 1 blok)
    for (int k = 0; k < 4000 && inUse.load (std::memory_order_acquire) == g; ++k)
        std::this_thread::sleep_for (std::chrono::microseconds (500));
    delete g;
}

// ------------------------------------------------------------------------------------------- odsłuch
bool Engine::startPreview (const std::string& id)
{
    previewActive.store (false);
    BufferRef b;
    {
        std::lock_guard<std::mutex> lk (ctrlMutex);
        b = findBuffer (id);
    }
    if (b.data == nullptr) return false;
    // poczekaj, aż wątek audio skończy ewentualny blok ze starym podglądem
    for (int k = 0; k < 200 && inUse.load() != nullptr; ++k) std::this_thread::sleep_for (std::chrono::microseconds (200));
    previewBuf = b;
    previewPos.store (0);
    previewSr.store (currentSr.load());
    previewActive.store (true, std::memory_order_release);
    return true;
}

double Engine::previewSeconds() const
{
    if (! previewActive.load()) return -1.0;
    return (double) previewPos.load() / std::max (1.0, previewSr.load());
}

// ------------------------------------------------------------------------------------------- render
void Engine::mixClip (const ClipDesc& c, float* L, float* R, int64_t start, int frames) const
{
    const int64_t clipEnd = c.start + c.single * c.loops;
    const int64_t a = std::max (start, c.start), b = std::min (start + frames, clipEnd);
    if (b <= a) return;
    const float* s0 = c.buf.data;
    const float* s1 = c.buf.channels > 1 ? c.buf.data + c.buf.frames : c.buf.data;
    for (int64_t p = a; p < b; ++p)
    {
        const int64_t src = c.offset + (p - c.start) % c.single;
        if (src < 0 || src >= c.buf.frames) continue;
        float g = 1.f;
        if (! c.ops.empty())
        {
            const double t = (double) src;
            double gd = 1.0;
            for (const auto& op : c.ops)
            {
                if (op.type == 3)
                {
                    const auto& rs = op.regStart;
                    if (rs.empty()) continue;
                    auto it = std::upper_bound (rs.begin(), rs.end(), t);
                    if (it == rs.begin()) continue;
                    const size_t k = (size_t) (it - rs.begin()) - 1;
                    if (t < op.regEnd[k]) gd *= op.regVal[k];
                    continue;
                }
                if (! (t >= op.start && t < op.end)) continue;
                if (op.type == 1) gd *= (t - op.start) / (op.end - op.start);
                else if (op.type == 2) gd *= (op.end - t) / (op.end - op.start);
                else gd *= op.value;
            }
            g = (float) gd;
        }
        const int i = (int) (p - start);
        if (g == 1.f) { L[i] += s0[src]; R[i] += s1[src]; }
        else { L[i] += s0[src] * g; R[i] += s1[src] * g; }
    }
}

void Engine::processChannel (Graph& g, ChannelDesc& ch, float* L, float* R, int frames, const TransportInfo& t,
                             int64_t start, bool keepPrepan)
{
    const float* autoGain = nullptr;
    if (! ch.autoT.empty())
    {
        float* cur = g.autoCurve.data();
        const auto& T = ch.autoT;
        const auto& D = ch.autoDb;
        size_t k = 0;
        for (int i = 0; i < frames; ++i)
        {
            const double tt = (double) (start + i) / g.sr;
            double db;
            if (tt <= T.front()) db = D.front();
            else if (tt >= T.back()) db = D.back();
            else
            {
                while (k + 1 < T.size() && T[k + 1] <= tt) ++k;
                if (k + 1 >= T.size()) db = D.back();
                else
                {
                    const double span = T[k + 1] - T[k];
                    db = span > 0 ? D[k] + (D[k + 1] - D[k]) * (tt - T[k]) / span : D[k + 1];
                }
            }
            cur[i] = db <= -59.95 ? 0.f : (float) dbToLin (db);
        }
        autoGain = cur;
    }
    ch.state->strip.process (L, R, frames, ch.chain.data(), (int) ch.chain.size(), t, ch.p, autoGain, true,
                             keepPrepan, g.preL.data(), g.preR.data());
}

void Engine::addSends (Graph& g, const ChannelDesc& ch, int frames)
{
    for (const auto& s : ch.sends)
    {
        float* dL = g.busBuf[(size_t) s.target].data();
        float* dR = dL + g.maxBlock;
        for (int i = 0; i < frames; ++i)
        {
            dL[i] += g.preL[(size_t) i] * s.gL;
            dR[i] += g.preR[(size_t) i] * s.gR;
        }
    }
}

void Engine::addMetronome (Graph& g, float* L, float* R, int frames, int64_t start) const
{
    if (! g.metroOn || g.metroGain <= 0.f) return;
    const double beat = 60.0 / std::max (1e-6, g.bpm) * 4.0 / std::max (1, g.den) * g.sr;
    if (beat <= 1.0) return;
    const int64_t look = (int64_t) (MAX_CLICK_SEC * g.sr);
    const int64_t from = std::max<int64_t> (0, start - look), to = start + frames;
    int64_t k = std::max<int64_t> (0, (int64_t) std::ceil ((double) from / beat - 1e-9));
    for (;; ++k)
    {
        const int64_t p = (int64_t) std::llround ((double) k * beat);
        if (p >= to) break;
        if (p < from) continue;
        const bool acc = g.metroAccent && (k % std::max (1, g.num) == 0);
        const BufferRef& c = acc ? g.clickAccent : g.clickNormal;
        const int64_t a = std::max<int64_t> (0, start - p);
        if (a >= c.frames) continue;
        const int64_t o = std::max<int64_t> (0, p - start);
        const int64_t m = std::min (c.frames - a, (int64_t) frames - o);
        for (int64_t i = 0; i < m; ++i)
        {
            const float v = c.data[a + i] * g.metroGain;
            L[o + i] += v;
            R[o + i] += v;
        }
    }
}

void Engine::renderBlock (Graph& g, float* L, float* R, int n, int64_t start)
{
    if (resetStatsRequest.exchange (false))
    {
        for (auto* v : { &g.tracks, &g.buses })
            for (auto& ch : *v) ch.state->strip.meter.resetStats();
        if (g.hasMaster) g.master.state->strip.meter.resetStats();
    }
    TransportInfo t;
    t.playing = true;
    t.positionSamples = start;
    t.sampleRate = g.sr;
    t.bpm = g.bpm;
    t.timeSigNum = g.num;
    t.timeSigDen = g.den;

    const int B = g.maxBlock;
    for (auto& bb : g.busBuf)
    {
        std::fill (bb.begin(), bb.begin() + n, 0.f);
        std::fill (bb.begin() + B, bb.begin() + B + n, 0.f);
    }
    float* tL = g.trkL.data();
    float* tR = g.trkR.data();
    float* xL = g.tmpL.data();
    float* xR = g.tmpR.data();
    const float* z = g.zeros.data();

    auto publish = [] (ChannelDesc& ch)
    {
        ch.state->strip.meter.publish (ch.state->snap);
        ch.state->snap.compGrDb.store ((float) ch.state->strip.compGrDb, std::memory_order_relaxed);
        ch.state->snap.gateOpen.store (ch.state->strip.gateIsOpen ? 1 : 0, std::memory_order_relaxed);
    };

    for (auto& ch : g.tracks)
    {
        if (! ch.audible)
        {
            ch.state->strip.meter.process (z, z, n);
            publish (ch);
            continue;
        }
        std::fill (tL, tL + n, 0.f);
        std::fill (tR, tR + n, 0.f);
        for (const auto& c : ch.clips)
        {
            if (c.hasFx)
            {
                const int64_t c0 = c.start, c1 = c0 + c.single * c.loops + g.clipFxTail;
                if (start + n <= c0 || start >= c1) continue;
                if (! c.fx.empty())
                {
                    std::fill (xL, xL + n, 0.f);
                    std::fill (xR, xR + n, 0.f);
                    mixClip (c, xL, xR, start, n);
                    float* chs[2] = { xL, xR };
                    for (IPlugin* p : c.fx)
                        if (p->active()) p->process (chs, 2, n, t);
                    for (int i = 0; i < n; ++i) { tL[i] += xL[i]; tR[i] += xR[i]; }
                    continue;
                }
            }
            mixClip (c, tL, tR, start, n);
        }
        const bool sends = ! ch.sends.empty();
        processChannel (g, ch, tL, tR, n, t, start, sends);
        publish (ch);
        if (ch.out >= 0)
        {
            float* dL = g.busBuf[(size_t) ch.out].data();
            float* dR = dL + B;
            for (int i = 0; i < n; ++i) { dL[i] += tL[i]; dR[i] += tR[i]; }
        }
        if (sends) addSends (g, ch, n);
    }

    for (auto& ch : g.buses)
    {
        if (! ch.audible || ch.selfBuf < 0)
        {
            ch.state->strip.meter.process (z, z, n);
            publish (ch);
            continue;
        }
        // wynik liczony na kopii wejścia (wejście szyny może być jednocześnie celem innych szyn)
        const float* iL = g.busBuf[(size_t) ch.selfBuf].data();
        const float* iR = iL + B;
        std::memcpy (xL, iL, sizeof (float) * (size_t) n);
        std::memcpy (xR, iR, sizeof (float) * (size_t) n);
        const bool sends = ! ch.sends.empty();
        processChannel (g, ch, xL, xR, n, t, start, sends);
        publish (ch);
        float* dL = g.busBuf[(size_t) ch.out].data();
        float* dR = dL + B;
        for (int i = 0; i < n; ++i) { dL[i] += xL[i]; dR[i] += xR[i]; }
        if (sends) addSends (g, ch, n);
    }

    const float* mL = g.busBuf[(size_t) g.masterBuf].data();
    const float* mR = mL + B;
    std::memcpy (L, mL, sizeof (float) * (size_t) n);
    std::memcpy (R, mR, sizeof (float) * (size_t) n);
    if (g.hasMaster)
    {
        processChannel (g, g.master, L, R, n, t, start, false);
        publish (g.master);
    }
    for (int i = 0; i < n; ++i)
    {
        L[i] = std::min (1.f, std::max (-1.f, L[i]));
        R[i] = std::min (1.f, std::max (-1.f, R[i]));
    }
    if (g.metroOn)
    {
        addMetronome (g, L, R, n, start);
        for (int i = 0; i < n; ++i)
        {
            L[i] = std::min (1.f, std::max (-1.f, L[i]));
            R[i] = std::min (1.f, std::max (-1.f, R[i]));
        }
    }
}

void Engine::renderOffline (float* L, float* R, int frames)
{
    Graph* g = current.load (std::memory_order_acquire);
    inUse.store (g, std::memory_order_release);
    if (g != nullptr && g != current.load (std::memory_order_acquire)) { g = current.load(); inUse.store (g); }
    if (posChanged.exchange (false)) pos.store (pendingPos.load());
    int done = 0;
    while (done < frames)
    {
        const int n = g ? std::min (g->maxBlock, frames - done) : frames - done;
        if (g == nullptr)
        {
            std::fill (L + done, L + done + n, 0.f);
            std::fill (R + done, R + done + n, 0.f);
        }
        else
            renderBlock (*g, L + done, R + done, n, pos.load());
        pos.fetch_add (n);
        done += n;
    }
    inUse.store (nullptr, std::memory_order_release);
}

void Engine::scopeWrite (const float* L, const float* R, int n)
{
    int64_t w = scopeW.load (std::memory_order_relaxed);
    for (int i = 0; i < n; ++i)
    {
        const int k = (int) ((w + i) & (kScopeSize - 1));
        scopeL[k] = L[i];
        scopeR[k] = R[i];
    }
    scopeW.store (w + n, std::memory_order_release);
}

int Engine::readScope (float* outL, float* outR, int n) const
{
    const int64_t w = scopeW.load (std::memory_order_acquire);
    n = (int) std::min<int64_t> (std::min (n, kScopeSize / 2), w);
    for (int i = 0; i < n; ++i)
    {
        const int k = (int) ((w - n + i) & (kScopeSize - 1));
        outL[i] = scopeL[k];
        outR[i] = scopeR[k];
    }
    return n;
}

void Engine::renderToDevice (float* const* out, int numOut, int frames)
{
    Graph* g = current.load (std::memory_order_acquire);
    inUse.store (g, std::memory_order_seq_cst);
    // commit() mógł podmienić graf między odczytem a oznaczeniem — wtedy weź nowy (stary czeka na retire)
    Graph* g2 = current.load (std::memory_order_seq_cst);
    if (g2 != g) { g = g2; inUse.store (g, std::memory_order_seq_cst); }
    for (int c = 0; c < numOut; ++c)
        if (out[c] != nullptr) std::fill (out[c], out[c] + frames, 0.f);
    if (g == nullptr) { inUse.store (nullptr); return; }
    if (posChanged.exchange (false)) pos.store (pendingPos.load());

    int f1 = outFirst.load(), f2 = outFirst2.load();
    if (f1 < 0 || f1 + 1 >= numOut) f1 = 0;
    if (f2 >= 0 && f2 + 1 >= numOut) f2 = -1;
    float* L = g->outL.empty() ? nullptr : g->outL.data();
    float* R = g->outR.empty() ? nullptr : g->outR.data();
    int done = 0;
    const bool play = playing.load();
    while (done < frames && L != nullptr)
    {
        const int n = std::min (g->maxBlock, frames - done);
        if (play)
        {
            renderBlock (*g, L, R, n, pos.load());
            pos.fetch_add (n);
        }
        else
        {
            std::fill (L, L + n, 0.f);
            std::fill (R, R + n, 0.f);
            if (previewActive.load (std::memory_order_acquire))
            {
                const BufferRef& b = previewBuf;
                const int64_t p0 = previewPos.load();
                const int64_t m = std::max<int64_t> (0, std::min<int64_t> (n, b.frames - p0));
                const float* s0 = b.data;
                const float* s1 = b.channels > 1 ? b.data + b.frames : b.data;
                for (int64_t i = 0; i < m; ++i)
                {
                    L[i] = std::min (1.f, std::max (-1.f, s0[p0 + i]));
                    R[i] = std::min (1.f, std::max (-1.f, s1[p0 + i]));
                }
                previewPos.store (p0 + m);
                if (p0 + m >= b.frames) previewActive.store (false);
            }
        }
        scopeWrite (L, R, n);
        if (numOut >= 2)
        {
            if (out[f1]) std::memcpy (out[f1] + done, L, sizeof (float) * (size_t) n);
            if (out[f1 + 1]) std::memcpy (out[f1 + 1] + done, R, sizeof (float) * (size_t) n);
            if (f2 >= 0)
            {
                if (out[f2]) std::memcpy (out[f2] + done, L, sizeof (float) * (size_t) n);
                if (out[f2 + 1]) std::memcpy (out[f2 + 1] + done, R, sizeof (float) * (size_t) n);
            }
        }
        else if (numOut == 1 && out[0])
            for (int i = 0; i < n; ++i) out[0][done + i] = 0.5f * (L[i] + R[i]);
        done += n;
    }
    inUse.store (nullptr, std::memory_order_release);
}

void Engine::measureLoad (double seconds, int frames)
{
    const double sr = currentSr.load();
    if (frames <= 0 || sr <= 0) return;
    const double load = seconds * sr / frames;
    stats.loadAvg.store (0.9 * stats.loadAvg.load() + 0.1 * load);
    if (load > stats.loadPeak.load()) stats.loadPeak.store (load);
    if (load > 0.9) stats.overloads.fetch_add (1);
}

bool Engine::readMeter (const std::string& id, float* o) const
{
    std::lock_guard<std::mutex> lk (ctrlMutex);
    auto it = states.find (id);
    if (it == states.end()) return false;
    const MeterSnapshot& s = it->second->snap;
    o[0] = s.instL.load();
    o[1] = s.instR.load();
    o[2] = s.rmsL.load();
    o[3] = s.rmsR.load();
    o[4] = s.maxPeakDb.load();
    o[5] = s.minDb.load();
    o[6] = s.avgRmsDb.load();
    o[7] = (float) s.hasMax.load();
    o[8] = (float) s.hasMin.load();
    o[9] = (float) s.hasAvg.load();
    o[10] = (float) s.clipCount.load();
    o[11] = s.compGrDb.load();
    o[12] = (float) s.gateOpen.load();
    o[13] = s.peakLinear.load();
    return true;
}

} // namespace mydaw
