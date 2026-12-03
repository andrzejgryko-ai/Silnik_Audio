# MyDAW Studio — silnik C++

Ta wersja programu potrafi grać przez szybki silnik w C++ (`mydaw_engine.dll`).

## Instalacja

1. Podmień pliki programu na pliki z tej paczki (nowy plik: `cpp_engine.py`).
2. Zbuduj silnik z drugiej paczki (`MyDAWEngine_zrodla.zip`) — instrukcja w jej `README.md` (GitHub Actions).
3. Pobrany `mydaw_engine.dll` połóż obok `main.py`.

Bez pliku `.dll` program działa dokładnie jak dotąd (silnik Python).

## Skąd wiadomo, który silnik gra

Dolny pasek: **„C++ · DSP 4% …”** albo **„Py · DSP …”**. Program sam wybiera silnik Python, gdy projekt ma
coś, czego silnik C++ jeszcze nie obsługuje: nagrywanie, ścieżki MIDI z nutami / instrumenty VSTi, wtyczki VST2,
metronom MIDI, drugie wyjście Mastera na innej karcie. Na stałe: ⚙️ Ustawienia → Audio → Silnik audio.

## Wtyczki w silniku C++

- okno wtyczki nie blokuje programu (możesz klikać w MyDAW przy otwartym oknie),
- spacja w oknie wtyczki = Play / Pauza,
- wtyczki dostają pozycję transportu — DrawTune nagrywa bez obejść,
- ustawienia wtyczek zapisane w projekcie przechodzą między silnikami (ten sam format stanu).

## Wersja interfejsu 2 (analizator widma, Ctrl+S w oknach wtyczek)

- `mde_read_scope` — ostatnie próbki wyjścia Master dla analizatorów widma L/R na pasku transportu.
- `mde_poll_save_requests` — Ctrl+S naciśnięte w oknie wtyczki VST3 zapisuje projekt.
- Program działa też ze starszą `mydaw_engine.dll` (interfejs 1): gra normalnie, tylko analizator widma
  w trybie C++ stoi, a Ctrl+S w oknie wtyczki nic nie robi. Po przebudowaniu na GitHubie wszystko działa.
