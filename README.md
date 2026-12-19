# STT Benchmark C++

Простая кроссплатформенная программа на **C++17** с графическим интерфейсом для распознавания русской речи, предобработки сложного аудио (тихий голос, шумы) и автоматического составления саммари и тезисного плана.

- На **Windows** используется встроенный нативный **Win32 GUI** — **без MSYS2, без `pacman` и без установки GTK**.
- На **Linux / Android-планшете** используется **GTK3 GUI**.

## Возможности

- **4 модели распознавания речи:**
  1. **Сбер GigaAM-v3 `e2e_ctc`** — быстрая модель Conformer-CTC (оптимизирована для CPU / планшетов).
  2. **Сбер GigaAM-v3 `e2e_rnnt`** — максимальная точность Conformer-RNNT с пунктуацией и паузной нарезкой длинных записей.
  3. **OpenAI Whisper Large v3** (`whisper.cpp` / GGML).
  4. **Whisper Large v3 Russian** (`antony66`, `whisper.cpp` / GGML).
- **4 варианта предобработки звука на чистом C++ (DSP):**
  - `Raw` (16 кГц mono)
  - `Normalized` (RMS `-20 dBFS` + защита от клиппинга)
  - `Denoised` (спектральное шумоподавление STFT Spectral Gating)
  - `Denoised + Normalized`
- **Саммари, тезисный план и блок «Важно студенту»:**
  - Очистка артефактов STT и таймкодов, авторазбиение текста без пунктуации.
  - Работает через локальную **Qwen2.5 GGUF** (`llama-cli`) или мгновенно через встроенный **офлайн C++ суммаризатор** (без тяжелых моделей).
- **Удобный импорт аудио:**
  - Drag & Drop файла прямо в окно, вставка пути из буфера, выпадающий список недавних файлов (Загрузки / Telegram / Музыка / Диктофон).
  - Поддержка WAV, MP3, M4A, OGG, OPUS, FLAC, MP4.

---

## Установка на Windows (без MSYS2 и `pacman`)

### Способ 1 — Самый простой (готовый `.exe` с GitHub Actions)
Откройте вкладку **Actions** в этом репозитории → последний успешный запуск **Build Windows Executable** → скачайте артефакт `stt_benchmark-windows-x64` (`stt_benchmark.exe`). Никаких DLL не требуется!

### Способ 2 — В 1 клик через `winget` (встроен в Windows 10/11)
Просто запустите двойным кликом `build_windows.bat` — скрипт сам установит `CMake`, `FFmpeg` и компилятор через `winget`, автоматически скачает `nlohmann/json` и соберёт `build\stt_benchmark.exe`.

Или выполните вручную в PowerShell:
```powershell
winget install Kitware.CMake Gyan.FFmpeg BrechtSanders.WinLibs.POSIX.UCRT
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release -j
```

### Способ 3 — Через `scoop`
```powershell
scoop install cmake mingw ffmpeg
cmake -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

### Способ 4 — Через `Chocolatey` (`choco`)
```powershell
choco install cmake mingw ffmpeg -y
cmake -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

---

## Сборка на Linux / Планшете (Ubuntu / Debian / Termux proot)

```bash
sudo apt install g++ cmake pkg-config libgtk-3-dev nlohmann-json3-dev ffmpeg
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
```

---

## Использование

**Графический интерфейс:**
```bash
# Windows
.\build\stt_benchmark.exe

# Linux / Планшет
./build/stt_benchmark
```

**Консольный режим (CLI):**
```bash
# Только 4 варианта предобработки (WAV)
./build/stt_benchmark --preprocess-only -a lecture.wav

# Распознавание новой быстрой моделью Сбера GigaAM-v3 CTC
./build/stt_benchmark -a lecture.wav --only-sber-ctc --cache-dir ./models_cache

# Саммари и тезисный план из готового TXT-транскрипта
./build/stt_benchmark --summarize-txt transcript.txt --llm-model extractive

# Обработка готового JSON-отчёта
./build/stt_benchmark --process-report results.json
```

## Папка моделей (`models_cache/`)

Поместите нужные веса в `models_cache/` (и добавьте CLI-движки в `PATH`):
- **GigaAM-v3 CTC:** `models_cache/gigaam-v3-e2e-ctc/model.int8.onnx` + `tokens.txt` (`sherpa-onnx-offline`)
- **GigaAM-v3 RNNT:** `models_cache/gigaam-v3/encoder.onnx`, `decoder.onnx`, `joiner.onnx`, `tokens.txt` (`sherpa-onnx-offline`)
- **Whisper:** `models_cache/ggml-large-v3-turbo-q5_0.bin` / `ggml-large-v3.bin` / `ggml-whisper-large-v3-russian.bin` (`whisper-cli`)
- **Qwen2.5 (опционально):** `models_cache/qwen2.5-3b-instruct-q4_k_m.gguf` (`llama-cli`)
