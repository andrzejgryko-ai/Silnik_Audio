/* MyDAW Engine — interfejs C (ładowany z Pythona przez ctypes).
   Wszystkie napisy w UTF-8. Funkcje zwracające tekst do bufora (buf, len) zwracają wymaganą długość
   (bez kończącego zera) — gdy jest >= len, wywołaj ponownie z większym buforem. */
#pragma once

#include <stdint.h>

#if defined(_WIN32)
  #define MDE_API __declspec(dllexport)
#else
  #define MDE_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef void* mde_handle;

MDE_API const char* mde_version(void);
MDE_API int mde_api_level(void);

MDE_API mde_handle mde_create(int with_host);
MDE_API void mde_destroy(mde_handle h);
MDE_API const char* mde_last_error(mde_handle h);

/* bufory dźwięku: data = (kanały, ramki) float32 C-contiguous; pamięć należy do wywołującego */
MDE_API void mde_set_buffer(mde_handle h, const char* id, const float* data, int channels, int64_t frames);
MDE_API void mde_remove_buffer(mde_handle h, const char* id);

/* graf miksera (JSON) */
MDE_API int mde_commit(mde_handle h, const char* json);

/* transport */
MDE_API void mde_set_position(mde_handle h, int64_t sample);
MDE_API int64_t mde_get_position(mde_handle h);
MDE_API void mde_set_playing(mde_handle h, int playing);
MDE_API int mde_is_playing(mde_handle h);

/* render offline (eksport / testy): L, R po `frames` próbek; przesuwa pozycję */
MDE_API void mde_render_offline(mde_handle h, float* L, float* R, int frames);

/* mierniki: out[14] = instL, instR, rmsL, rmsR, maxPeak, minDb, avgRms, hasMax, hasMin, hasAvg, clips, compGr, gateOpen, peakLin */
MDE_API int mde_read_meter(mde_handle h, const char* channel_id, float* out14);
MDE_API void mde_reset_meter_stats(mde_handle h);
/* API 2: ostatnie n próbek wyjścia Master (analizator widma): out[0..n) = L, out[n..2n) = R; zwraca liczbę ramek */
MDE_API int mde_read_scope(mde_handle h, float* out, int n);
/* out[4] = obciążenie średnie, szczytowe, liczba przeciążeń, xruny karty */
MDE_API void mde_get_stats(mde_handle h, double* out4);
MDE_API void mde_reset_peak_load(mde_handle h);

/* odsłuch (edytor audio) */
MDE_API int mde_preview_start(mde_handle h, const char* buffer_id);
MDE_API void mde_preview_stop(mde_handle h);
MDE_API double mde_preview_seconds(mde_handle h);

/* wtyczki testowe (rdzeń bez JUCE): kind 1 = gain (value = współczynnik), 2 = sonda pozycji */
MDE_API int mde_test_add_plugin(mde_handle h, const char* key, int kind, double value);
MDE_API int64_t mde_test_probe_position(mde_handle h, const char* key);

/* karta dźwiękowa */
MDE_API int mde_host_available(mde_handle h);
MDE_API int mde_device_types(mde_handle h, char* buf, int len);
MDE_API int mde_device_names(mde_handle h, const char* type, int output, char* buf, int len);
MDE_API int mde_device_open(mde_handle h, const char* type, const char* out_name, const char* in_name,
                            double sample_rate, int block_size);
MDE_API void mde_device_close(mde_handle h);
/* out[5] = częstotliwość, bufor, liczba wyjść, opóźnienie ms, xruny */
MDE_API void mde_device_info(mde_handle h, double* out5);
MDE_API int mde_device_name(mde_handle h, char* buf, int len);

/* wtyczki VST3 */
MDE_API int mde_plugin_load(mde_handle h, const char* key, const char* path, const char* state_b64);
MDE_API void mde_plugin_unload(mde_handle h, const char* key);
MDE_API int mde_plugin_get_state(mde_handle h, const char* key, char* buf, int len);
MDE_API int mde_plugin_set_state(mde_handle h, const char* key, const char* state_b64);
MDE_API int mde_plugin_info(mde_handle h, const char* key, char* buf, int len);
MDE_API int mde_plugin_param_count(mde_handle h, const char* key);
MDE_API int mde_plugin_param_get(mde_handle h, const char* key, int index, float* value,
                                 char* name, int name_len, char* text, int text_len);
MDE_API int mde_plugin_param_set(mde_handle h, const char* key, int index, float value);
MDE_API void mde_plugin_set_bypass(mde_handle h, const char* key, int bypass);
MDE_API int mde_plugin_show_editor(mde_handle h, const char* key, const char* title);
MDE_API void mde_plugin_close_editor(mde_handle h, const char* key);
MDE_API int mde_plugin_editor_open(mde_handle h, const char* key);
/* ile razy w oknie wtyczki naciśnięto spację od ostatniego sprawdzenia (program przełącza wtedy odtwarzanie) */
/* API 2: Ctrl+S w oknie wtyczki */
MDE_API int mde_poll_save_requests(mde_handle h);
MDE_API int mde_poll_transport_requests(mde_handle h);
/* test: jeden blok „karty” (wywołuje to, co robi wątek audio) — tylko do testów */
MDE_API void mde_test_device_tick(mde_handle h, float* L, float* R, int frames);

#ifdef __cplusplus
}
#endif
