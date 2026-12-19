#include "transcriber.hpp"

#include "audio_processor.hpp"
#include "utf8_utils.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <sstream>
#include <stdexcept>
#ifdef _WIN32
#include <io.h>
#include <process.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace stt {

namespace {

inline int current_pid() {
#ifdef _WIN32
    return _getpid();
#else
    return static_cast<int>(getpid());
#endif
}

inline bool is_executable_file(const fs::path& p) {
    std::error_code ec;
    if (!fs::exists(p, ec) || fs::is_directory(p, ec)) return false;
#ifdef _WIN32
    return _access(p.string().c_str(), 0) == 0;
#else
    return access(p.string().c_str(), X_OK) == 0;
#endif
}

inline const char* null_stderr_redir() {
#ifdef _WIN32
    return " 2>NUL";
#else
    return " 2>/dev/null";
#endif
}

} // namespace

std::string shell_escape(const std::string& arg) {
#ifdef _WIN32
    std::string out = "\"";
    for (char c : arg) {
        if (c == '"') out += "\\\"";
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
#else
    std::string out = "'";
    for (char c : arg) {
        if (c == '\'') {
            out += "'\\''";
        } else {
            out.push_back(c);
        }
    }
    out.push_back('\'');
    return out;
#endif
}

ProcessOutput run_command_capture(const std::string& cmd) {
    ProcessOutput result;
#ifdef _WIN32
    FILE* pipe = _popen(cmd.c_str(), "r");
#else
    FILE* pipe = popen(cmd.c_str(), "r");
#endif
    if (!pipe) {
        result.exit_code = -1;
        return result;
    }

    std::array<char, 4096> buffer{};
    while (fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) {
        result.stdout_text += buffer.data();
    }

#ifdef _WIN32
    result.exit_code = _pclose(pipe);
#else
    int status = pclose(pipe);
    if (WIFEXITED(status)) {
        result.exit_code = WEXITSTATUS(status);
    } else {
        result.exit_code = -1;
    }
#endif
    return result;
}

std::string find_executable(const std::string& explicit_path, const std::vector<std::string>& candidates) {
    if (!explicit_path.empty() && is_executable_file(explicit_path)) {
        return explicit_path;
    }

    const char* path_env = std::getenv("PATH");
    std::vector<std::string> dirs;
    if (path_env) {
#ifdef _WIN32
        const char sep = ';';
#else
        const char sep = ':';
#endif
        std::stringstream ss(path_env);
        std::string item;
        while (std::getline(ss, item, sep)) {
            if (!item.empty()) {
                dirs.push_back(item);
            }
        }
    }
    dirs.push_back(".");
    dirs.push_back("./bin");
#ifndef _WIN32
    dirs.push_back("/usr/local/bin");
#endif

    for (const auto& name : candidates) {
        std::vector<std::string> names_to_try = {name};
#ifdef _WIN32
        if (name.size() < 4 || name.substr(name.size() - 4) != ".exe") {
            names_to_try.insert(names_to_try.begin(), name + ".exe");
        }
#endif
        for (const auto& n : names_to_try) {
            if (n.find('/') != std::string::npos || n.find('\\') != std::string::npos) {
                if (is_executable_file(n)) return n;
                continue;
            }
            for (const auto& dir : dirs) {
                fs::path p = fs::path(dir) / n;
                if (is_executable_file(p)) {
                    return p.string();
                }
            }
        }
    }
    return "";
}

namespace {

std::string find_model_file(const std::string& cache_dir, const std::vector<std::string>& filenames) {
    for (const auto& f : filenames) {
        fs::path p = fs::path(cache_dir) / f;
        if (fs::exists(p)) {
            return p.string();
        }
    }
    return "";
}

std::string run_whisper_cli(
    const std::string& cli_bin,
    const std::string& model_path,
    const std::string& audio_path,
    const BenchmarkConfig& cfg
) {
    std::ostringstream cmd;
    cmd << shell_escape(cli_bin)
        << " -m " << shell_escape(model_path)
        << " -f " << shell_escape(audio_path)
        << " -l ru"
        << " -bs " << std::max(1, cfg.beam_size)
        << " -mc 0"
        << " -nt"
        << " -t " << std::max(1, cfg.threads);
    if (cfg.device == "cpu") {
        cmd << " -ng";
    }
    cmd << null_stderr_redir();

    ProcessOutput out = run_command_capture(cmd.str());
    if (out.exit_code != 0) {
        throw std::runtime_error("whisper-cli завершился с кодом " + std::to_string(out.exit_code));
    }
    return utf8::collapse_spaces(out.stdout_text);
}

std::string transcribe_chunked_wav(
    const std::string& audio_path,
    const std::string& tmp_prefix,
    const std::function<std::string(const std::string&)>& fn_chunk
) {
    std::vector<float> audio;
    int sr = 16000;
    if (!AudioProcessor::read_wav(audio_path, audio, sr)) {
        throw std::runtime_error("Не удалось прочитать WAV: " + audio_path);
    }

    double duration = static_cast<double>(audio.size()) / static_cast<double>(sr);
    if (duration <= 20.0) {
        return fn_chunk(audio_path);
    }

    auto chunks = SberGigaAMTranscriber::split_audio_by_pauses(audio, sr);
    fs::path tmp_dir = fs::temp_directory_path() / (tmp_prefix + "_" + std::to_string(current_pid()));
    fs::create_directories(tmp_dir);

    std::vector<std::string> parts;
    for (size_t i = 0; i < chunks.size(); ++i) {
        fs::path chunk_path = tmp_dir / ("chunk_" + std::to_string(i) + ".wav");
        AudioProcessor::write_wav(chunk_path.string(), chunks[i], sr);
        std::string txt = fn_chunk(chunk_path.string());
        if (!txt.empty()) {
            parts.push_back(txt);
        }
    }

    std::error_code ec;
    fs::remove_all(tmp_dir, ec);

    std::ostringstream joined;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) joined << ' ';
        joined << parts[i];
    }
    return joined.str();
}

} // namespace

// ============================================================================
// 1. Sber GigaAM-v3 e2e_rnnt
// ============================================================================

SberGigaAMTranscriber::SberGigaAMTranscriber(const BenchmarkConfig& cfg) : cfg_(cfg) {
    fs::create_directories(cfg_.cache_dir);
}

std::vector<std::vector<float>> SberGigaAMTranscriber::split_audio_by_pauses(
    const std::vector<float>& audio,
    int sr
) {
    const size_t max_chunk_samples = static_cast<size_t>(20.0 * sr);
    const size_t min_chunk_samples = static_cast<size_t>(10.0 * sr);
    const size_t search_window_samples = static_cast<size_t>(3.0 * sr);
    const size_t min_valid_chunk = static_cast<size_t>(0.4 * sr);

    std::vector<std::vector<float>> chunks;
    if (audio.size() <= max_chunk_samples) {
        if (!audio.empty()) {
            chunks.push_back(audio);
        }
        return chunks;
    }

    size_t start = 0;
    const size_t total_len = audio.size();
    const size_t win_size = std::max<size_t>(1, static_cast<size_t>(0.1 * sr)); // 100 мс
    const size_t win_step = std::max<size_t>(1, win_size / 2);                  // 50 мс

    while (start < total_len) {
        size_t end = std::min(start + max_chunk_samples, total_len);
        if (end == total_len) {
            if (end - start >= min_valid_chunk) {
                chunks.emplace_back(audio.begin() + static_cast<std::ptrdiff_t>(start),
                                    audio.begin() + static_cast<std::ptrdiff_t>(end));
            }
            break;
        }

        size_t search_start = std::max(start + min_chunk_samples,
                                       (end > search_window_samples) ? (end - search_window_samples) : 0);
        size_t cut_point = end;

        if (end > search_start + win_size) {
            double best_energy = std::numeric_limits<double>::max();
            size_t best_pos = search_start;
            for (size_t pos = search_start; pos + win_size <= end; pos += win_step) {
                double energy = 0.0;
                for (size_t k = 0; k < win_size; ++k) {
                    double v = static_cast<double>(audio[pos + k]);
                    energy += v * v;
                }
                energy /= static_cast<double>(win_size);
                if (energy < best_energy) {
                    best_energy = energy;
                    best_pos = pos;
                }
            }
            cut_point = best_pos + win_step;
        }

        if (cut_point > start && (cut_point - start) >= min_valid_chunk) {
            chunks.emplace_back(audio.begin() + static_cast<std::ptrdiff_t>(start),
                                audio.begin() + static_cast<std::ptrdiff_t>(cut_point));
        }
        start = cut_point;
    }
    return chunks;
}

void SberGigaAMTranscriber::load(const PipelineCallbacks* cb) {
    if (loaded_) return;

    if (cb) {
        cb->log("\n[GigaAM-v3 e2e_rnnt] Подготовка модели 'ai-sage/GigaAM-v3' (e2e_rnnt) на " + cfg_.device + "...");
        cb->log("[GigaAM-v3 e2e_rnnt] Папка кэша: " + cfg_.cache_dir);
    }

    cli_bin_ = find_executable(cfg_.gigaam_cli_bin, {"sherpa-onnx-offline", "gigaam-cli"});
    fs::path gigaam_dir = fs::path(cfg_.cache_dir) / "gigaam-v3";
    if (!fs::exists(gigaam_dir)) {
        fs::path alt_dir = fs::path(cfg_.cache_dir) / "gigaam-v3-e2e-rnnt";
        if (fs::exists(alt_dir)) gigaam_dir = alt_dir;
    }
    if (fs::exists(gigaam_dir)) {
        model_dir_ = gigaam_dir.string();
    }

    if (cli_bin_.empty() || model_dir_.empty()) {
        throw std::runtime_error(
            "Нативный движок GigaAM-v3 RNNT (sherpa-onnx-offline / gigaam-cli) или ONNX-веса не найдены в '" +
            gigaam_dir.string() + "'."
        );
    }

    loaded_ = true;
    if (cb) cb->log("[GigaAM-v3 e2e_rnnt] Нативный движок готов: " + cli_bin_);
}

std::string SberGigaAMTranscriber::transcribe_chunk_file(const std::string& wav_path) const {
    fs::path encoder = fs::path(model_dir_) / "encoder.int8.onnx";
    if (!fs::exists(encoder)) encoder = fs::path(model_dir_) / "encoder.onnx";
    fs::path decoder = fs::path(model_dir_) / "decoder.onnx";
    fs::path joiner = fs::path(model_dir_) / "joiner.int8.onnx";
    if (!fs::exists(joiner)) joiner = fs::path(model_dir_) / "joiner.onnx";
    fs::path tokens = fs::path(model_dir_) / "tokens.txt";

    std::ostringstream cmd;
    if (cli_bin_.find("sherpa-onnx") != std::string::npos) {
        cmd << shell_escape(cli_bin_)
            << " --tokens=" << shell_escape(tokens.string())
            << " --encoder=" << shell_escape(encoder.string())
            << " --decoder=" << shell_escape(decoder.string())
            << " --joiner=" << shell_escape(joiner.string())
            << " --num-threads=" << std::max(1, cfg_.threads)
            << " " << shell_escape(wav_path) << null_stderr_redir();
    } else {
        cmd << shell_escape(cli_bin_)
            << " --mode rnnt --model-dir " << shell_escape(model_dir_)
            << " --audio " << shell_escape(wav_path) << null_stderr_redir();
    }

    ProcessOutput out = run_command_capture(cmd.str());
    if (out.exit_code != 0) {
        throw std::runtime_error("GigaAM-v3 RNNT CLI завершился с кодом " + std::to_string(out.exit_code));
    }
    return utf8::collapse_spaces(out.stdout_text);
}

std::string SberGigaAMTranscriber::transcribe(const std::string& audio_path, const PipelineCallbacks* cb) {
    if (!loaded_) load(cb);
    if (!fs::exists(audio_path)) {
        throw std::runtime_error("Файл не найден: " + audio_path);
    }
    return transcribe_chunked_wav(audio_path, "gigaam_rnnt_chunks",
                                  [this](const std::string& p) { return transcribe_chunk_file(p); });
}

void SberGigaAMTranscriber::unload(const PipelineCallbacks* cb) {
    if (loaded_) {
        if (cb) cb->log("[GigaAM-v3 e2e_rnnt] Выгрузка модели и освобождение ресурсов...");
        loaded_ = false;
    }
}

// ============================================================================
// 2. НОВАЯ МОДЕЛЬ СБЕРА: GigaAM-v3 e2e_ctc (оптимизирована для ARM64 планшета)
// ============================================================================

SberGigaAMv3CtcTranscriber::SberGigaAMv3CtcTranscriber(const BenchmarkConfig& cfg) : cfg_(cfg) {
    fs::create_directories(cfg_.cache_dir);
}

void SberGigaAMv3CtcTranscriber::load(const PipelineCallbacks* cb) {
    if (loaded_) return;

    if (cb) {
        cb->log("\n[GigaAM-v3 e2e_ctc] Подготовка новой модели Сбера (Conformer-CTC, оптимизация для планшета)...");
        cb->log("[GigaAM-v3 e2e_ctc] Потоков CPU: " + std::to_string(cfg_.threads) +
                " | Папка кэша: " + cfg_.cache_dir);
    }

    cli_bin_ = find_executable(cfg_.gigaam_cli_bin, {"sherpa-onnx-offline", "gigaam-cli"});

    const std::vector<std::string> dir_candidates = {
        "gigaam-v3-e2e-ctc",
        "gigaam-v3-ctc",
        "gigaam_v3_e2e_ctc"
    };
    for (const auto& d : dir_candidates) {
        fs::path p = fs::path(cfg_.cache_dir) / d;
        if (fs::exists(p)) {
            model_dir_ = p.string();
            break;
        }
    }

    if (!model_dir_.empty()) {
        // Для планшета в приоритете квантованная int8 ONNX модель
        const std::vector<std::string> onnx_candidates = {
            "model.int8.onnx",
            "gigaam_v3_e2e_ctc.int8.onnx",
            "model.onnx",
            "gigaam_v3_e2e_ctc.onnx"
        };
        for (const auto& fn : onnx_candidates) {
            fs::path mp = fs::path(model_dir_) / fn;
            if (fs::exists(mp)) {
                onnx_model_path_ = mp.string();
                break;
            }
        }
        fs::path tp = fs::path(model_dir_) / "tokens.txt";
        if (fs::exists(tp)) {
            tokens_path_ = tp.string();
        }
    }

    if (cli_bin_.empty() || onnx_model_path_.empty() || tokens_path_.empty()) {
        fs::path expected = fs::path(cfg_.cache_dir) / "gigaam-v3-e2e-ctc";
        throw std::runtime_error(
            "Движок GigaAM-v3 e2e_ctc (sherpa-onnx-offline) или файлы (model.int8.onnx / model.onnx + tokens.txt) "
            "не найдены в '" + expected.string() + "'."
        );
    }

    loaded_ = true;
    if (cb) cb->log("[GigaAM-v3 e2e_ctc] Готова: " + onnx_model_path_);
}

std::string SberGigaAMv3CtcTranscriber::transcribe_chunk_file(const std::string& wav_path) const {
    std::ostringstream cmd;
    if (cli_bin_.find("sherpa-onnx") != std::string::npos) {
        cmd << shell_escape(cli_bin_)
            << " --nemo-ctc-model=" << shell_escape(onnx_model_path_)
            << " --tokens=" << shell_escape(tokens_path_)
            << " --num-threads=" << std::max(1, cfg_.threads)
            << " " << shell_escape(wav_path) << null_stderr_redir();
    } else {
        cmd << shell_escape(cli_bin_)
            << " --mode ctc --model " << shell_escape(onnx_model_path_)
            << " --tokens " << shell_escape(tokens_path_)
            << " --audio " << shell_escape(wav_path) << null_stderr_redir();
    }

    ProcessOutput out = run_command_capture(cmd.str());
    if (out.exit_code != 0) {
        throw std::runtime_error("GigaAM-v3 e2e_ctc CLI завершился с кодом " + std::to_string(out.exit_code));
    }
    return utf8::collapse_spaces(out.stdout_text);
}

std::string SberGigaAMv3CtcTranscriber::transcribe(const std::string& audio_path, const PipelineCallbacks* cb) {
    if (!loaded_) load(cb);
    if (!fs::exists(audio_path)) {
        throw std::runtime_error("Файл не найден: " + audio_path);
    }
    return transcribe_chunked_wav(audio_path, "gigaam_ctc_chunks",
                                  [this](const std::string& p) { return transcribe_chunk_file(p); });
}

void SberGigaAMv3CtcTranscriber::unload(const PipelineCallbacks* cb) {
    if (loaded_) {
        if (cb) cb->log("[GigaAM-v3 e2e_ctc] Выгрузка модели и освобождение памяти...");
        loaded_ = false;
    }
}

// ============================================================================
// 3. OpenAI Whisper Large v3
// ============================================================================

WhisperBaseTranscriber::WhisperBaseTranscriber(const BenchmarkConfig& cfg) : cfg_(cfg) {
    fs::create_directories(cfg_.cache_dir);
}

std::string WhisperBaseTranscriber::name() const {
    return (cfg_.engine == "faster")
               ? "3. OpenAI Whisper Large v3 (whisper.cpp)"
               : "3. OpenAI Whisper Large v3 (Reference C++)";
}

std::string WhisperBaseTranscriber::description() const {
    return "Базовый мировой эталон от OpenAI (" + cfg_.engine + ", beam=" + std::to_string(cfg_.beam_size) + ")";
}

void WhisperBaseTranscriber::load(const PipelineCallbacks* cb) {
    if (loaded_) return;
    if (cb) {
        cb->log("\n[Whisper Large v3] Подготовка модели на " + cfg_.device + " (beam=" + std::to_string(cfg_.beam_size) + ")...");
        cb->log("[Whisper Large v3] Папка кэша: " + cfg_.cache_dir);
    }

    cli_bin_ = find_executable(cfg_.whisper_cli_bin, {"whisper-cli", "whisper-cpp", "main"});
    // В режиме планшета в приоритете квантованные turbo/q5 модели для экономии RAM
    std::vector<std::string> candidates = cfg_.tablet_mode
        ? std::vector<std::string>{
            "ggml-large-v3-turbo-q5_0.bin",
            "ggml-large-v3-q5_0.bin",
            "ggml-medium-q5_0.bin",
            "ggml-small-q5_1.bin",
            "ggml-large-v3-turbo.bin",
            "ggml-large-v3.bin",
            "whisper-large-v3.bin"
          }
        : std::vector<std::string>{
            "ggml-large-v3.bin",
            "ggml-large-v3-q5_0.bin",
            "ggml-large-v3-turbo.bin",
            "whisper-large-v3.bin"
          };

    model_path_ = find_model_file(cfg_.cache_dir, candidates);

    if (cli_bin_.empty() || model_path_.empty()) {
        throw std::runtime_error(
            "whisper-cli (whisper.cpp) или файл весов Whisper (например ggml-large-v3-turbo-q5_0.bin / ggml-large-v3.bin) "
            "не найдены в '" + cfg_.cache_dir + "'."
        );
    }

    loaded_ = true;
    if (cb) cb->log("[Whisper Large v3] Готов: " + cli_bin_ + " (" + model_path_ + ")");
}

std::string WhisperBaseTranscriber::transcribe(const std::string& audio_path, const PipelineCallbacks* cb) {
    if (!loaded_) load(cb);
    return run_whisper_cli(cli_bin_, model_path_, audio_path, cfg_);
}

void WhisperBaseTranscriber::unload(const PipelineCallbacks* cb) {
    if (loaded_) {
        if (cb) cb->log("[Whisper Large v3] Выгрузка модели и освобождение памяти...");
        loaded_ = false;
    }
}

// ============================================================================
// 4. Whisper Large v3 Russian (antony66)
// ============================================================================

WhisperRuTranscriber::WhisperRuTranscriber(const BenchmarkConfig& cfg) : cfg_(cfg) {
    fs::create_directories(cfg_.cache_dir);
}

std::string WhisperRuTranscriber::name() const {
    return (cfg_.engine == "faster")
               ? "4. Whisper Large v3 Russian (whisper.cpp)"
               : "4. Whisper Large v3 Russian (Reference C++)";
}

std::string WhisperRuTranscriber::description() const {
    return "Специализированный дообученный русский чекпоинт antony66 (" + cfg_.engine + ")";
}

void WhisperRuTranscriber::load(const PipelineCallbacks* cb) {
    if (loaded_) return;
    if (cb) {
        cb->log("\n[Whisper Russian] Подготовка русской модели на " + cfg_.device + " (beam=" + std::to_string(cfg_.beam_size) + ")...");
        cb->log("[Whisper Russian] Папка кэша: " + cfg_.cache_dir);
    }

    cli_bin_ = find_executable(cfg_.whisper_cli_bin, {"whisper-cli", "whisper-cpp", "main"});
    model_path_ = find_model_file(cfg_.cache_dir, {
        "ggml-large-v3-russian-q5_0.bin",
        "ggml-whisper-large-v3-russian-q5_0.bin",
        "ggml-whisper-large-v3-russian.bin",
        "ggml-large-v3-russian.bin",
        "whisper-large-v3-russian.bin"
    });

    if (cli_bin_.empty() || model_path_.empty()) {
        throw std::runtime_error(
            "whisper-cli (whisper.cpp) или русская модель 'ggml-whisper-large-v3-russian.bin' не найдены в '" +
            cfg_.cache_dir + "'."
        );
    }

    loaded_ = true;
    if (cb) cb->log("[Whisper Russian] Готов: " + cli_bin_ + " (" + model_path_ + ")");
}

std::string WhisperRuTranscriber::transcribe(const std::string& audio_path, const PipelineCallbacks* cb) {
    if (!loaded_) load(cb);
    return run_whisper_cli(cli_bin_, model_path_, audio_path, cfg_);
}

void WhisperRuTranscriber::unload(const PipelineCallbacks* cb) {
    if (loaded_) {
        if (cb) cb->log("[Whisper Russian] Выгрузка модели и освобождение памяти...");
        loaded_ = false;
    }
}

std::vector<std::unique_ptr<ITranscriber>> create_all_transcribers(const BenchmarkConfig& cfg) {
    std::vector<std::unique_ptr<ITranscriber>> list;
    if (cfg.enable_sber_rnnt) {
        list.push_back(std::make_unique<SberGigaAMTranscriber>(cfg));
    }
    if (cfg.enable_sber_ctc) {
        list.push_back(std::make_unique<SberGigaAMv3CtcTranscriber>(cfg));
    }
    if (cfg.enable_whisper_base) {
        list.push_back(std::make_unique<WhisperBaseTranscriber>(cfg));
    }
    if (cfg.enable_whisper_ru) {
        list.push_back(std::make_unique<WhisperRuTranscriber>(cfg));
    }
    return list;
}

} // namespace stt
