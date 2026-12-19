#include "model_downloader.hpp"

#include "transcriber.hpp"

#include <cstdlib>
#include <filesystem>
#include <sstream>

namespace fs = std::filesystem;

namespace stt {

const std::vector<ModelCatalogEntry>& get_model_catalog() {
    static const std::vector<ModelCatalogEntry> catalog = {
        {
            "sber_ctc",
            "Сбер GigaAM-v3 e2e_ctc (int8 ONNX + пунктуация, ~230 МБ)",
            {
                {"https://huggingface.co/csukuangfj/sherpa-onnx-nemo-ctc-punct-giga-am-v3-russian-2025-12-16/resolve/main/model.int8.onnx",
                 "gigaam-v3-e2e-ctc/model.int8.onnx"},
                {"https://huggingface.co/csukuangfj/sherpa-onnx-nemo-ctc-punct-giga-am-v3-russian-2025-12-16/resolve/main/tokens.txt",
                 "gigaam-v3-e2e-ctc/tokens.txt"},
            }
        },
        {
            "sber_rnnt",
            "Сбер GigaAM-v3 e2e_rnnt (int8 ONNX + пунктуация, ~240 МБ)",
            {
                {"https://huggingface.co/csukuangfj/sherpa-onnx-nemo-transducer-punct-giga-am-v3-russian-2025-12-16/resolve/main/encoder.int8.onnx",
                 "gigaam-v3/encoder.int8.onnx"},
                {"https://huggingface.co/csukuangfj/sherpa-onnx-nemo-transducer-punct-giga-am-v3-russian-2025-12-16/resolve/main/decoder.onnx",
                 "gigaam-v3/decoder.onnx"},
                {"https://huggingface.co/csukuangfj/sherpa-onnx-nemo-transducer-punct-giga-am-v3-russian-2025-12-16/resolve/main/joiner.onnx",
                 "gigaam-v3/joiner.onnx"},
                {"https://huggingface.co/csukuangfj/sherpa-onnx-nemo-transducer-punct-giga-am-v3-russian-2025-12-16/resolve/main/tokens.txt",
                 "gigaam-v3/tokens.txt"},
            }
        },
        {
            "whisper_turbo",
            "OpenAI Whisper Large v3 Turbo Q5_0 (GGML, ~574 МБ)",
            {
                {"https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-large-v3-turbo-q5_0.bin",
                 "ggml-large-v3-turbo-q5_0.bin"},
            }
        },
        {
            "whisper_ru",
            "Whisper Large v3 Russian (GGML, ~1.5 ГБ)",
            {
                {"https://huggingface.co/Limtech/whisper-large-v3-russian-ggml/resolve/main/ggml-model.bin",
                 "ggml-whisper-large-v3-russian.bin"},
            }
        },
        {
            "qwen_1_5b",
            "Qwen2.5-1.5B-Instruct Q4_K_M (GGUF для саммари, ~1.1 ГБ)",
            {
                {"https://huggingface.co/Qwen/Qwen2.5-1.5B-Instruct-GGUF/resolve/main/qwen2.5-1.5b-instruct-q4_k_m.gguf",
                 "qwen2.5-1.5b-instruct-q4_k_m.gguf"},
            }
        },
        {
            "qwen_3b",
            "Qwen2.5-3B-Instruct Q4_K_M (GGUF для саммари, ~2.1 ГБ)",
            {
                {"https://huggingface.co/Qwen/Qwen2.5-3B-Instruct-GGUF/resolve/main/qwen2.5-3b-instruct-q4_k_m.gguf",
                 "qwen2.5-3b-instruct-q4_k_m.gguf"},
            }
        },
    };
    return catalog;
}

const ModelCatalogEntry* find_model_in_catalog(const std::string& model_id) {
    for (const auto& entry : get_model_catalog()) {
        if (entry.id == model_id) {
            return &entry;
        }
    }
    return nullptr;
}

bool is_model_downloaded(const std::string& model_id, const std::string& cache_dir) {
    const auto* entry = find_model_in_catalog(model_id);
    if (!entry) return false;
    std::error_code ec;
    for (const auto& f : entry->files) {
        fs::path dest = fs::path(cache_dir) / f.relative_dest;
        if (!fs::exists(dest, ec) || fs::file_size(dest, ec) == 0) {
            return false;
        }
    }
    return true;
}

bool download_model(
    const std::string& model_id,
    const std::string& cache_dir,
    const PipelineCallbacks& cb,
    std::string& err_msg
) {
    const auto* entry = find_model_in_catalog(model_id);
    if (!entry) {
        err_msg = "Неизвестный идентификатор модели: " + model_id;
        return false;
    }

    std::string curl_bin = find_executable("", {"curl"});
    if (curl_bin.empty()) {
        err_msg = "Утилита curl не найдена в PATH (на Windows 10/11 curl.exe встроен в систему).";
        return false;
    }

    std::error_code ec;
    fs::create_directories(cache_dir, ec);

    cb.log("\n================================================================================");
    cb.log("ЗАГРУЗКА МОДЕЛИ: " + entry->display_name);
    cb.log("Папка кэша:      " + fs::absolute(cache_dir, ec).string());
    cb.log("================================================================================");

    const size_t total = entry->files.size();
    for (size_t i = 0; i < total; ++i) {
        if (cb.is_cancelled()) {
            err_msg = "Загрузка отменена пользователем.";
            return false;
        }

        const auto& spec = entry->files[i];
        fs::path dest = fs::path(cache_dir) / spec.relative_dest;
        fs::path part = dest;
        part += ".part";

        fs::create_directories(dest.parent_path(), ec);

        double base_frac = static_cast<double>(i) / static_cast<double>(std::max<size_t>(1, total));
        std::string fname = dest.filename().string();

        if (fs::exists(dest, ec) && fs::file_size(dest, ec) > 0) {
            cb.log("[Пропущено] Файл уже скачан: " + spec.relative_dest);
            cb.progress(base_frac + (1.0 / static_cast<double>(total)), "Уже скачан: " + fname);
            continue;
        }

        cb.progress(base_frac + 0.05, "Скачивание " + fname + " (" + std::to_string(i + 1) + "/" + std::to_string(total) + ")...");
        cb.log("[" + std::to_string(i + 1) + "/" + std::to_string(total) + "] Скачивание " + fname + "...");
        cb.log("  URL: " + spec.url);

        std::ostringstream cmd;
        cmd << shell_escape(curl_bin)
            << " -L -C - --fail --retry 3 --connect-timeout 20 -sS"
            << " -o " << shell_escape(part.string())
            << " " << shell_escape(spec.url);

        int rc = std::system(cmd.str().c_str());
        if (rc != 0 || !fs::exists(part, ec) || fs::file_size(part, ec) == 0) {
            err_msg = "Не удалось скачать файл '" + fname + "' (код curl: " + std::to_string(rc) +
                      "). Проверьте подключение к интернету.";
            return false;
        }

        fs::rename(part, dest, ec);
        if (ec) {
            fs::copy_file(part, dest, fs::copy_options::overwrite_existing, ec);
            fs::remove(part, ec);
        }

        double mb = static_cast<double>(fs::file_size(dest, ec)) / (1024.0 * 1024.0);
        std::ostringstream done_ss;
        done_ss << "  [OK] Сохранено: " << dest.string() << " (" << static_cast<int>(mb + 0.5) << " МБ)";
        cb.log(done_ss.str());
        cb.progress(static_cast<double>(i + 1) / static_cast<double>(total), "Скачано: " + fname);
    }

    cb.log("\n[OK] Модель '" + entry->display_name + "' полностью готова к работе!");
    cb.progress(1.0, "Модель скачана!");
    return true;
}

} // namespace stt
