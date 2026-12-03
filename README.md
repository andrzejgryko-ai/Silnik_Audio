# MyDAW Engine — silnik audio w C++ dla MyDAW Studio

Biblioteka `mydaw_engine.dll`, którą program MyDAW Studio (Python) wczytuje sam, gdy leży obok `main.py`.
Bez niej program działa jak dotąd, na silniku w Pythonie.

## Jak zbudować (GitHub, bez instalowania czegokolwiek)

1. Załóż nowe repozytorium na GitHubie (może być prywatne).
2. Wrzuć do niego **całą zawartość** tego archiwum (razem z ukrytym folderem `.github`).
3. GitHub sam zacznie budować: zakładka **Actions** → przebieg „Build MyDAW Engine”. Trwa to ok. 10–20 minut
   (za pierwszym razem pobiera JUCE).
4. Na dole strony przebiegu, w **Artifacts**, pobierz `mydaw_engine-windows` i rozpakuj.
5. Plik `mydaw_engine.dll` skopiuj do folderu programu MyDAW — tam, gdzie leży `main.py`.
6. Uruchom program. Na dolnym pasku zobaczysz **„C++ · DSP …”** zamiast „Py · DSP …”.

Jeśli budowanie się nie uda, w Artifacts pojawi się `logi-windows` — przyślij go, poprawię błędy.

## Co robi silnik C++

- miksowanie: klipy (przycięcie, pętle, efekty klipów: głośność / fade / ściszone piki), automatyka głośności,
- tor kanału: Gate, EQ, Kompresor, Saturator, głośność, panorama, odwrócenie fazy — **liczone tak samo jak w Pythonie**
  (sprawdzone próbka w próbkę: różnica poniżej 0,0000001),
- sendy, szyny (w kolejności przepływu sygnału), Master, solo / mute, mierniki,
- **wtyczki VST3 przez JUCE**: z pozycją transportu (DrawTune i podobne działają bez obejść), okna wtyczek
  w osobnym wątku — program nie jest blokowany, a spacja w oknie wtyczki włącza / zatrzymuje odtwarzanie,
- metronom (dźwięk), odsłuch z edytora audio, render do eksportu WAV / MP3,
- karta dźwiękowa: Windows Audio (WASAPI), DirectSound.

Wydajność (24 ścieżki ze wszystkimi modułami): ok. **4% czasu** jednego bloku, w Pythonie było 26–72%.

## Co jeszcze gra silnik Python (program przełącza się sam)

- nagrywanie,
- ścieżki MIDI z nutami i instrumenty VSTi,
- wtyczki VST2,
- metronom MIDI,
- drugie wyjście Mastera na innej karcie.

Na dolnym pasku widać, który silnik pracuje („C++” / „Py”). W ⚙️ Ustawieniach → Audio można też na stałe
wybrać silnik Python.

## ASIO

Wersja domyślna jest zbudowana bez ASIO (JUCE wymaga do tego osobnego pakietu Steinberg ASIO SDK). Jeśli
potrzebujesz ASIO, daj znać — dodam pobieranie SDK do budowania.

## Budowanie lokalne (dla programistów)

```
cmake -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target mydaw_engine
```

Sam rdzeń bez JUCE (testy): `cmake -B build -DMYDAW_WITH_JUCE=OFF -DMYDAW_BUILD_TESTS=ON`.

## Budowa

```
include/mydaw_engine.h      interfejs C (ładowany z Pythona przez ctypes)
src/capi.cpp                implementacja interfejsu C
src/core/Engine.*           graf miksera, transport, render, mierniki, metronom, odsłuch
src/core/Dsp.*              Gate / EQ / Kompresor / Saturator / miernik (port z dsp_engine.py)
src/core/Json.h             opis grafu z Pythona
src/juce/JuceHost.cpp       karta dźwiękowa, wtyczki VST3, okna wtyczek (JUCE 8)
.github/workflows/build.yml budowanie na GitHubie
```

## Interfejs 2
Dodane `mde_read_scope` (analizator widma) i `mde_poll_save_requests` (Ctrl+S w oknach wtyczek). `mde_api_level()` zwraca 2; program w Pythonie przyjmuje 1 albo 2.
