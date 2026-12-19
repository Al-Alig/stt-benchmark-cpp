#pragma once

#include "types.hpp"

#include <memory>
#include <string>
#include <vector>

namespace stt {

struct ProcessOutput {
    int exit_code = -1;
    std::string stdout_text;
};

ProcessOutput run_command_capture(const std::string& cmd);
std::string find_executable(const std::string& explicit_path, const std::vector<std::string>& candidates);
std::string shell_escape(const std::string& arg);

class ITranscriber {
public:
    virtual ~ITranscriber() = default;

    virtual std::string name() const = 0;
    virtual std::string description() const = 0;
    virtual void load(const PipelineCallbacks* cb = nullptr) = 0;
    virtual std::string transcribe(const std::string& audio_path, const PipelineCallbacks* cb = nullptr) = 0;
    virtual void unload(const PipelineCallbacks* cb = nullptr) = 0;
};

// 1. Сбер GigaAM-v3 e2e_rnnt (Conformer-RNNT, максимальная точность + пунктуация)
class SberGigaAMTranscriber : public ITranscriber {
public:
    explicit SberGigaAMTranscriber(const BenchmarkConfig& cfg);

    std::string name() const override { return "1. Сбер GigaAM-v3 e2e_rnnt (Conformer-RNNT)"; }
    std::string description() const override {
        return "Conformer-RNNT с пунктуацией, устойчив к шуму, без галлюцинаций";
    }

    void load(const PipelineCallbacks* cb = nullptr) override;
    std::string transcribe(const std::string& audio_path, const PipelineCallbacks* cb = nullptr) override;
    void unload(const PipelineCallbacks* cb = nullptr) override;

    // Алгоритм нарезки аудио длиннее 20 сек по точкам минимальной энергии в окне [end-3s, end]
    static std::vector<std::vector<float>> split_audio_by_pauses(const std::vector<float>& audio, int sr);

private:
    BenchmarkConfig cfg_;
    std::string cli_bin_;
    std::string model_dir_;
    bool loaded_ = false;

    std::string transcribe_chunk_file(const std::string& wav_path) const;
};

// 2. НОВАЯ МОДЕЛЬ СБЕРА: GigaAM-v3 e2e_ctc (Conformer-CTC, неавторегрессионная, в 2-3x быстрее на CPU планшета)
class SberGigaAMv3CtcTranscriber : public ITranscriber {
public:
    explicit SberGigaAMv3CtcTranscriber(const BenchmarkConfig& cfg);

    std::string name() const override { return "2. Сбер GigaAM-v3 e2e_ctc (Быстрый CTC для планшета)"; }
    std::string description() const override {
        return "Новая сквозная модель Сбера (700k ч речи, Conformer-CTC + пунктуация, оптимизирована под ARM64 CPU)";
    }

    void load(const PipelineCallbacks* cb = nullptr) override;
    std::string transcribe(const std::string& audio_path, const PipelineCallbacks* cb = nullptr) override;
    void unload(const PipelineCallbacks* cb = nullptr) override;

private:
    BenchmarkConfig cfg_;
    std::string cli_bin_;
    std::string model_dir_;
    std::string onnx_model_path_;
    std::string tokens_path_;
    bool loaded_ = false;

    std::string transcribe_chunk_file(const std::string& wav_path) const;
};

// 3. OpenAI Whisper Large v3 (whisper.cpp / GGML, поддерживает квантованные turbo/q5 для планшета)
class WhisperBaseTranscriber : public ITranscriber {
public:
    explicit WhisperBaseTranscriber(const BenchmarkConfig& cfg);

    std::string name() const override;
    std::string description() const override;

    void load(const PipelineCallbacks* cb = nullptr) override;
    std::string transcribe(const std::string& audio_path, const PipelineCallbacks* cb = nullptr) override;
    void unload(const PipelineCallbacks* cb = nullptr) override;

private:
    BenchmarkConfig cfg_;
    std::string cli_bin_;
    std::string model_path_;
    bool loaded_ = false;
};

// 4. Whisper Large v3 Russian (antony66 / bzikst GGML)
class WhisperRuTranscriber : public ITranscriber {
public:
    explicit WhisperRuTranscriber(const BenchmarkConfig& cfg);

    std::string name() const override;
    std::string description() const override;

    void load(const PipelineCallbacks* cb = nullptr) override;
    std::string transcribe(const std::string& audio_path, const PipelineCallbacks* cb = nullptr) override;
    void unload(const PipelineCallbacks* cb = nullptr) override;

private:
    BenchmarkConfig cfg_;
    std::string cli_bin_;
    std::string model_path_;
    bool loaded_ = false;
};

std::vector<std::unique_ptr<ITranscriber>> create_all_transcribers(const BenchmarkConfig& cfg);

} // namespace stt
