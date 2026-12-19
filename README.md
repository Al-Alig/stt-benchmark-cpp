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
- **Саммари, тезисный план, блок «Важно студенту» и ответы на вопросы по лекции (Q&A):**
  - Очистка артефактов STT и таймкодов, авторазбиение текста без пунктуации.
  - Вкладка **«Вопросы по лекции»** позволяет задать любой вопрос и получить ответ строго на основе только что распознанного текста.
  - Работает через локальную **Qwen2.5 GGUF** (`llama-cli`) или мгновенно через встроенный **офлайн C++ движок** (без тяжелых моделей).
- **Удобный импорт аудио:**
  - Drag & Drop файла прямо в окно, вставка пути из буфера, выпадающий список недавних файлов (Загрузки / Telegram / Музыка / Диктофон).
  - Поддержка WAV, MP3, M4A, OGG, OPUS, FLAC, MP4.

---

## Установка на Windows (без MSYS2 и `pacman`)

### Способ 1 — Самый простой (готовый `.exe` из Releases)
Перейдите на страницу **[Releases](https://github.com/Matvei52-tch/AILecture/releases/latest)** и скачайте `stt_benchmark-windows-x64.exe`. Никаких DLL и установки пакетов не требуется!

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

# Задать вопрос по распознанной лекции (или TXT-транскрипту)
./build/stt_benchmark --summarize-txt transcript.txt --ask "Сколько баллов нужно для допуска?"

# Обработка готового JSON-отчёта
./build/stt_benchmark --process-report results.json
```

## Скачивание моделей прямо через приложение

Нажмите в интерфейсе кнопку **«⬇ Скачать модель»** и выберите нужную модель — она автоматически скачается с Hugging Face в папку `models_cache/` (поддерживается докачка при обрыве связи).

Или через консоль (CLI):
```bash
# Показать список всех моделей и статус загрузки
./build/stt_benchmark --list-models

# Скачать нужную модель (sber_ctc, sber_rnnt, whisper_turbo, whisper_ru, qwen_1_5b, qwen_3b)
./build/stt_benchmark --download-model sber_ctc
./build/stt_benchmark --download-model whisper_turbo
```
