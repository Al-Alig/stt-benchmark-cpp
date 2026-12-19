#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace stt {

inline int default_tablet_threads() {
    unsigned int hw = std::thread::hardware_concurrency();
    if (hw == 0) return 4;
    // На планшете (ARM big.LITTLE) оставляем 1-2 ядра системе, чтобы UI не тормозил и SoC не троттлил
    if (hw >= 8) return static_cast<int>(hw - 2);
    if (hw >= 4) return static_cast<int>(hw - 1);
    return static_cast<int>(hw);
}

struct AudioVariant {
    std::string label;      // e.g. "1. Без обработки (Raw)"
    std::string file_path;  // path to generated 16kHz mono PCM16 WAV
    double duration_sec = 0.0;
};

struct TranscriptionResult {
    int id = 0;
    std::string model;
    std::string preprocessing;
    double time_sec = 0.0;
    std::string audio_file;
    std::string text;
    bool ok = true;
};

struct LlmAnalysisResult {
    std::string model_used;
    std::string perfect_text;
    std::string student_essentials;
    std::string summary;
    std::string plan;
    std::string full_analysis;
    bool llm_backend_available = false;
    bool used_extractive_fallback = false;
};

struct BenchmarkConfig {
    std::string audio_path;
    std::string output_txt_path;
    std::string cache_dir = "models_cache";
    std::string device = "cpu";        // На планшете по умолчанию "cpu", на ПК можно "cuda"
    std::string engine = "faster";     // "faster" (whisper.cpp) или "transformers"
    int beam_size = 5;
    std::string llm_model = "auto";    // "auto", "3b", "7b", "1.5b", "extractive"
    bool run_llm = true;
    int threads = default_tablet_threads();
    bool tablet_mode = true;

    // Выбор активных моделей (можно включать/выключать в GUI и CLI для экономии времени на планшете)
    bool enable_sber_rnnt = true;      // 1. Сбер GigaAM-v3 e2e_rnnt
    bool enable_sber_ctc = true;       // 2. Сбер GigaAM-v3 e2e_ctc (новая, быстрая для планшета)
    bool enable_whisper_base = true;   // 3. OpenAI Whisper Large v3
    bool enable_whisper_ru = true;     // 4. Whisper Large v3 Russian (antony66)

    // Опциональные явные пути к нативным бинарникам
    std::string whisper_cli_bin;
    std::string llama_cli_bin;
    std::string gigaam_cli_bin;
};

struct PipelineCallbacks {
    std::function<void(const std::string&)> on_log;
    std::function<void(double fraction, const std::string& status)> on_progress;
    std::function<void(const TranscriptionResult&)> on_variant_done;
    std::atomic<bool>* cancel_flag = nullptr;

    void log(const std::string& msg) const {
        if (on_log) {
            on_log(msg);
        }
    }

    void progress(double fraction, const std::string& status) const {
        if (on_progress) {
            on_progress(fraction, status);
        }
    }

    bool is_cancelled() const {
        return cancel_flag != nullptr && cancel_flag->load();
    }
};

struct BenchmarkReport {
    std::string input_audio;
    std::string timestamp;
    std::string temp_audio_dir;
    std::string output_txt_path;
    std::string output_json_path;
    std::vector<AudioVariant> audio_variants;
    std::vector<TranscriptionResult> results;
    bool has_llm_analysis = false;
    LlmAnalysisResult llm_analysis;
};

} // namespace stt
