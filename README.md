# STT Benchmark C++

Простая кроссплатформенная программа на **C++17** с графическим интерфейсом (**GTK3**) для распознавания русской речи, предобработки сложного аудио (тихий голос, шумы) и автоматического составления саммари и тезисного плана. Работает на **Windows**, **Linux** и **Android-планшетах** (Termux/Linux).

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
  - Автоматическая очистка артефактов STT и таймкодов.
  - Работает через локальную **Qwen2.5 GGUF** (`llama-cli`) или мгновенно через встроенный **офлайн C++ суммаризатор** (без тяжелых моделей).
- **Простой и удобный интерфейс (Windows / Linux / Планшет):**
  - Drag & Drop аудиофайлов прямо в окно, вставка пути из буфера, список недавних аудиофайлов из Загрузок / Telegram / Диктофона.
  - Поддержка WAV, MP3, M4A, OGG, OPUS, FLAC, MP4 (через встроенный WAV-парсер и `ffmpeg`).
  - Быстрое создание саммари из готовых `.txt` и `.json` отчётов.

---

## Сборка

### Windows (MSYS2 MinGW64)

1. Установите [MSYS2](https://www.msys2.org/) и откройте терминал **MSYS2 MinGW 64-bit**.
2. Установите зависимости:
   ```bash
   pacman -S mingw-w64-x86_64-gcc mingw-w64-x86_64-cmake mingw-w64-x86_64-gtk3 mingw-w64-x86_64-nlohmann-json mingw-w64-x86_64-pkgconf mingw-w64-x86_64-ffmpeg
   ```
3. Запустите `build_windows.bat` или соберите вручную:
   ```bash
   cmake -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
   cmake --build build -j
   ```
4. Готовый файл: `build\stt_benchmark.exe`.

### Linux / Планшет (Ubuntu / Debian / Termux proot)

```bash
sudo apt install g++ cmake pkg-config libgtk-3-dev nlohmann-json3-dev ffmpeg
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
```

---

## Использование

**Графический интерфейс:**
```bash
./build/stt_benchmark
```

**Консольный режим (CLI):**
```bash
# Только 4 варианта предобработки (WAV)
./build/stt_benchmark --preprocess-only -a lecture.wav

# Полный запуск (или быстрый режим с новой моделью Сбера CTC)
./build/stt_benchmark -a lecture.wav --only-sber-ctc --cache-dir ./models_cache

# Саммари и тезисный план из готового TXT-транскрипта
./build/stt_benchmark --summarize-txt transcript.txt --llm-model extractive

# Обработка готового JSON-отчёта
./build/stt_benchmark --process-report results.json
```

**Юнит-тесты:**
```bash
./build/stt_tests
```

## Папка моделей (`models_cache/`)

Поместите нужные локальные веса в папку `models_cache/` (и установите соответствующие CLI-движки в `PATH`):
- **GigaAM-v3 CTC:** `models_cache/gigaam-v3-e2e-ctc/model.int8.onnx` + `tokens.txt` (`sherpa-onnx-offline`)
- **GigaAM-v3 RNNT:** `models_cache/gigaam-v3/encoder.onnx`, `decoder.onnx`, `joiner.onnx`, `tokens.txt` (`sherpa-onnx-offline`)
- **Whisper:** `models_cache/ggml-large-v3.bin` или `ggml-large-v3-turbo-q5_0.bin`, `ggml-whisper-large-v3-russian.bin` (`whisper-cli`)
- **Qwen2.5 (опционально):** `models_cache/qwen2.5-3b-instruct-q4_k_m.gguf` (`llama-cli`)
