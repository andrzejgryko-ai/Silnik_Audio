// Interfejs C silnika (dla ctypes w Pythonie).
#include "../include/mydaw_engine.h"
#include "HostLayer.h"

#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using namespace mydaw;

namespace {

struct MdeEngine
{
    Engine engine;
    std::unique_ptr<HostLayer> host;
    std::string lastError;
    std::string lastJson;
    std::vector<std::unique_ptr<IPlugin>> builtins;
    std::map<std::string, BuiltinPosProbe*> probes;
    std::mutex apiMutex; // wywołania sterujące z Pythona (GIL i tak serializuje, ale na wszelki wypadek)
};

MdeEngine* E (mde_handle h) { return static_cast<MdeEngine*> (h); }

int copyOut (const std::string& s, char* buf, int len)
{
    if (buf != nullptr && len > 0)
    {
        const size_t n = std::min (s.size(), (size_t) (len - 1));
        std::memcpy (buf, s.data(), n);
        buf[n] = '\0';
    }
    return (int) s.size();
}

std::string str (const char* s) { return s ? std::string (s) : std::string(); }

} // namespace

namespace mydaw {
// Karta „na niby” do testów programu bez JUCE (zmienna środowiskowa MYDAW_NULL_DEVICE=1): nie ma wątku audio —
// bloki liczy test przez mde_test_device_tick. Wtyczki „builtin:gain:<współczynnik>”.
class NullTestHost : public HostLayer
{
public:
    explicit NullTestHost (Engine& e) : engine (e) {}
    bool available() const override { return true; }
    std::string deviceTypes() override { return "Null\n"; }
    std::string deviceNames (const std::string&, bool) override { return "Null Device\n"; }
    bool openDevice (const std::string&, const std::string& outName, const std::string&, double sr, int block,
                     std::string&) override
    {
        rate = sr > 0 ? sr : 44100.0;
        if (forcedRate > 0) rate = forcedRate;
        blk = block > 0 ? block : 512;
        name = outName.empty() ? "Null Device" : outName;
        open = true;
        return true;
    }
    void closeDevice() override { open = false; }
    void deviceInfo (double* o) override { o[0] = open ? rate : 0; o[1] = open ? blk : 0; o[2] = open ? 2 : 0; o[3] = 0; o[4] = 0; }
    std::string deviceName() override { return name; }
    bool loadPlugin (const std::string& key, const std::string& path, const std::string& state, std::string& err) override
    {
        if (path.rfind ("builtin:gain:", 0) != 0) { err = "brak JUCE: tylko wtyczki builtin:gain:<x>"; return false; }
        std::unique_ptr<BuiltinGain> p (new BuiltinGain ((float) std::atof (path.c_str() + 13)));
        if (! state.empty()) p->gain = (float) std::atof (state.c_str());
        engine.registerPlugin (key, p.get());
        plugins[key] = std::move (p);
        return true;
    }
    void unloadPlugin (const std::string& key) override { plugins.erase (key); }
    std::string pluginState (const std::string& key) override
    {
        auto it = plugins.find (key);
        return it == plugins.end() ? std::string() : std::to_string (it->second->gain);
    }
    bool setPluginState (const std::string& key, const std::string& st) override
    {
        auto it = plugins.find (key);
        if (it == plugins.end()) return false;
        it->second->gain = (float) std::atof (st.c_str());
        return true;
    }
    std::string pluginInfo (const std::string& key) override
    {
        return plugins.count (key) ? "{\"name\":\"Gain\",\"is_instrument\":false,\"params\":1,\"has_editor\":false}" : "{}";
    }
    int paramCount (const std::string& key) override { return plugins.count (key) ? 1 : 0; }
    bool paramGet (const std::string& key, int idx, float& v, std::string& n, std::string& t) override
    {
        auto it = plugins.find (key);
        if (it == plugins.end() || idx != 0) return false;
        v = it->second->gain / 2.f;
        n = "Gain";
        t = std::to_string (it->second->gain);
        return true;
    }
    bool paramSet (const std::string& key, int idx, float v) override
    {
        auto it = plugins.find (key);
        if (it == plugins.end() || idx != 0) return false;
        it->second->gain = v * 2.f;
        return true;
    }
    Engine& engine;
    double rate = 44100.0, forcedRate = 0.0;
    int blk = 512;
    bool open = false;
    std::string name;
    std::map<std::string, std::unique_ptr<BuiltinGain>> plugins;
};
}

#ifndef MYDAW_WITH_JUCE
namespace mydaw {
std::unique_ptr<HostLayer> createHostLayer (Engine& e)
{
    if (const char* v = std::getenv ("MYDAW_NULL_DEVICE"))
    {
        auto* h = new NullTestHost (e);
        if (const char* r = std::getenv ("MYDAW_NULL_RATE")) h->forcedRate = std::atof (r);
        (void) v;
        return std::unique_ptr<HostLayer> (h);
    }
    return std::unique_ptr<HostLayer> (new HostLayer());
}
int hostTakeTransportRequests() { return 0; }
int hostTakeSaveRequests() { return 0; }
}
#else
namespace mydaw { int hostTakeTransportRequests(); int hostTakeSaveRequests(); }
#endif

extern "C" {

MDE_API const char* mde_version (void) { return "1.0.0"; }
MDE_API int mde_api_level (void) { return 2; }

MDE_API mde_handle mde_create (int with_host)
{
    auto* e = new MdeEngine();
    if (with_host) e->host = createHostLayer (e->engine);
    else e->host.reset (new HostLayer());
    return e;
}

MDE_API void mde_destroy (mde_handle h)
{
    if (! h) return;
    auto* e = E (h);
    if (e->host) e->host->closeDevice();
    e->engine.commit ("{}", e->lastError); // graf bez wtyczek, zanim zostaną usunięte
    e->host.reset();
    delete e;
}

MDE_API const char* mde_last_error (mde_handle h) { return h ? E (h)->lastError.c_str() : ""; }

MDE_API void mde_set_buffer (mde_handle h, const char* id, const float* data, int channels, int64_t frames)
{
    E (h)->engine.setBuffer (str (id), data, channels, frames);
}

MDE_API void mde_remove_buffer (mde_handle h, const char* id) { E (h)->engine.removeBuffer (str (id)); }

MDE_API int mde_commit (mde_handle h, const char* json)
{
    auto* e = E (h);
    std::lock_guard<std::mutex> lk (e->apiMutex);
    std::string err;
    if (! e->engine.commit (str (json), err)) { e->lastError = err; return 0; }
    e->lastJson = str (json);
    return 1;
}

MDE_API void mde_set_position (mde_handle h, int64_t s) { E (h)->engine.setPosition (s); }
MDE_API int64_t mde_get_position (mde_handle h) { return E (h)->engine.position(); }
MDE_API void mde_set_playing (mde_handle h, int p) { E (h)->engine.setPlaying (p != 0); }
MDE_API int mde_is_playing (mde_handle h) { return E (h)->engine.isPlaying() ? 1 : 0; }

MDE_API void mde_render_offline (mde_handle h, float* L, float* R, int frames)
{
    E (h)->engine.renderOffline (L, R, frames);
}

MDE_API int mde_read_meter (mde_handle h, const char* id, float* out14)
{
    return E (h)->engine.readMeter (str (id), out14) ? 1 : 0;
}

MDE_API void mde_reset_meter_stats (mde_handle h) { E (h)->engine.resetMeterStats(); }

MDE_API void mde_get_stats (mde_handle h, double* out4)
{
    auto* e = E (h);
    out4[0] = e->engine.stats.loadAvg.load();
    out4[1] = e->engine.stats.loadPeak.load();
    out4[2] = (double) e->engine.stats.overloads.load();
    double info[5] = { 0, 0, 0, 0, 0 };
    if (e->host) e->host->deviceInfo (info);
    out4[3] = info[4];
}

MDE_API void mde_reset_peak_load (mde_handle h)
{
    E (h)->engine.stats.loadPeak.store (0.0);
    E (h)->engine.stats.overloads.store (0);
}

MDE_API int mde_preview_start (mde_handle h, const char* id) { return E (h)->engine.startPreview (str (id)) ? 1 : 0; }
MDE_API void mde_preview_stop (mde_handle h) { E (h)->engine.stopPreview(); }
MDE_API double mde_preview_seconds (mde_handle h) { return E (h)->engine.previewSeconds(); }

MDE_API int mde_test_add_plugin (mde_handle h, const char* key, int kind, double value)
{
    auto* e = E (h);
    IPlugin* p = nullptr;
    if (kind == 1) { e->builtins.emplace_back (new BuiltinGain ((float) value)); p = e->builtins.back().get(); }
    else if (kind == 2)
    {
        auto* probe = new BuiltinPosProbe();
        e->builtins.emplace_back (probe);
        e->probes[str (key)] = probe;
        p = probe;
    }
    if (! p) return 0;
    e->engine.registerPlugin (str (key), p);
    return 1;
}

MDE_API int64_t mde_test_probe_position (mde_handle h, const char* key)
{
    auto* e = E (h);
    auto it = e->probes.find (str (key));
    return it == e->probes.end() ? -1 : it->second->lastPos;
}

// ------------------------------------------------------------------------------------------- karta
MDE_API int mde_host_available (mde_handle h) { return E (h)->host && E (h)->host->available() ? 1 : 0; }

MDE_API int mde_device_types (mde_handle h, char* buf, int len) { return copyOut (E (h)->host->deviceTypes(), buf, len); }

MDE_API int mde_device_names (mde_handle h, const char* type, int output, char* buf, int len)
{
    return copyOut (E (h)->host->deviceNames (str (type), output != 0), buf, len);
}

MDE_API int mde_device_open (mde_handle h, const char* type, const char* out_name, const char* in_name,
                             double sample_rate, int block_size)
{
    auto* e = E (h);
    std::string err;
    if (! e->host->openDevice (str (type), str (out_name), str (in_name), sample_rate, block_size, err))
    {
        e->lastError = err;
        return 0;
    }
    return 1;
}

MDE_API void mde_device_close (mde_handle h) { E (h)->host->closeDevice(); }
MDE_API void mde_device_info (mde_handle h, double* out5) { E (h)->host->deviceInfo (out5); }
MDE_API int mde_device_name (mde_handle h, char* buf, int len) { return copyOut (E (h)->host->deviceName(), buf, len); }

// ------------------------------------------------------------------------------------------- wtyczki
MDE_API int mde_plugin_load (mde_handle h, const char* key, const char* path, const char* state_b64)
{
    auto* e = E (h);
    std::string err;
    if (! e->host->loadPlugin (str (key), str (path), str (state_b64), err)) { e->lastError = err; return 0; }
    return 1;
}

MDE_API void mde_plugin_unload (mde_handle h, const char* key)
{
    auto* e = E (h);
    std::lock_guard<std::mutex> lk (e->apiMutex);
    // najpierw graf bez tej wtyczki (stary graf zwolniony), dopiero potem usunięcie instancji
    e->engine.unregisterPlugin (str (key));
    std::string err;
    if (! e->lastJson.empty()) e->engine.commit (e->lastJson, err);
    e->host->unloadPlugin (str (key));
}

MDE_API int mde_plugin_get_state (mde_handle h, const char* key, char* buf, int len)
{
    return copyOut (E (h)->host->pluginState (str (key)), buf, len);
}

MDE_API int mde_plugin_set_state (mde_handle h, const char* key, const char* b64)
{
    return E (h)->host->setPluginState (str (key), str (b64)) ? 1 : 0;
}

MDE_API int mde_plugin_info (mde_handle h, const char* key, char* buf, int len)
{
    return copyOut (E (h)->host->pluginInfo (str (key)), buf, len);
}

MDE_API int mde_plugin_param_count (mde_handle h, const char* key) { return E (h)->host->paramCount (str (key)); }

MDE_API int mde_plugin_param_get (mde_handle h, const char* key, int index, float* value, char* name, int name_len,
                                  char* text, int text_len)
{
    float v = 0.f;
    std::string n, t;
    if (! E (h)->host->paramGet (str (key), index, v, n, t)) return 0;
    if (value) *value = v;
    copyOut (n, name, name_len);
    copyOut (t, text, text_len);
    return 1;
}

MDE_API int mde_plugin_param_set (mde_handle h, const char* key, int index, float value)
{
    return E (h)->host->paramSet (str (key), index, value) ? 1 : 0;
}

MDE_API void mde_plugin_set_bypass (mde_handle h, const char* key, int b) { E (h)->host->setBypass (str (key), b != 0); }

MDE_API int mde_plugin_show_editor (mde_handle h, const char* key, const char* title)
{
    return E (h)->host->showEditor (str (key), str (title)) ? 1 : 0;
}

MDE_API void mde_plugin_close_editor (mde_handle h, const char* key) { E (h)->host->closeEditor (str (key)); }
MDE_API int mde_plugin_editor_open (mde_handle h, const char* key) { return E (h)->host->editorOpen (str (key)) ? 1 : 0; }

MDE_API int mde_poll_transport_requests (mde_handle) { return mydaw::hostTakeTransportRequests(); }
MDE_API int mde_poll_save_requests (mde_handle) { return mydaw::hostTakeSaveRequests(); }

MDE_API int mde_read_scope (mde_handle h, float* out, int n)
{
    if (out == nullptr || n <= 0) return 0;
    return E (h)->engine.readScope (out, out + n, n);
}

MDE_API void mde_test_device_tick (mde_handle h, float* L, float* R, int frames)
{
    float* outs[2] = { L, R };
    E (h)->engine.renderToDevice (outs, 2, frames);
}

} // extern "C"
