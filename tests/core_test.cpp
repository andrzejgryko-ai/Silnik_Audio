// Szybki test rdzenia (bez JUCE): graf z jedną ścieżką i szyną, render, porównanie z oczekiwaną wartością.
#include "core/Engine.h"

#include <cmath>
#include <cstdio>
#include <vector>

int main()
{
    using namespace mydaw;
    Engine e;
    const int sr = 48000, n = 48000;
    std::vector<float> buf (2 * (size_t) n);
    for (int i = 0; i < n; ++i)
    {
        buf[(size_t) i] = 0.5f * (float) std::sin (2.0 * 3.141592653589793 * 440.0 * i / sr);
        buf[(size_t) n + (size_t) i] = buf[(size_t) i];
    }
    e.setBuffer ("a", buf.data(), 2, n);
    const char* json = R"({"sr":48000,"block":512,"bus_names":["Master"],
        "tracks":[{"id":"t1","name":"T1","out":"Master","gain_db":-6.0,"pan":0.0,
                   "clips":[{"buf":"a","start":0,"single":48000,"loops":1,"offset":0}]}],
        "buses":[],"master":{"id":"master","name":"Master","gain_db":0.0}})";
    std::string err;
    if (! e.commit (json, err)) { std::printf ("commit: %s\n", err.c_str()); return 1; }
    std::vector<float> L (4800), R (4800);
    e.renderOffline (L.data(), R.data(), 4800);
    float peak = 0.f;
    for (float v : L) peak = std::max (peak, std::fabs (v));
    // -6 dB, panorama środek (cos 45°) dwukrotnie (ścieżka i Master): 0.5 * 0.501 * 0.707 * 0.707
    const float expected = 0.5f * (float) std::pow (10.0, -6.0 / 20.0) * 0.5f;
    std::printf ("peak %.5f expected %.5f\n", peak, expected);
    if (std::fabs (peak - expected) > 1e-3f) { std::printf ("BŁĄD\n"); return 1; }
    float m[14];
    if (! e.readMeter ("t1", m)) return 1;
    std::printf ("miernik t1: %.2f dB\nOK\n", m[4]);
    return 0;
}
