#include "report.hpp"

#include "utf8_utils.hpp"

#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <nlohmann/json.hpp>
#include <sstream>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace stt {

std::string current_timestamp_compact() {
    std::time_t t = std::time(nullptr);
    std::tm tm_val{};
#ifdef _WIN32
    localtime_s(&tm_val, &t);
#else
    localtime_r(&t, &tm_val);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y%m%d_%H%M%S", &tm_val);
    return buf;
}

std::string current_timestamp_human() {
    std::time_t t = std::time(nullptr);
    std::tm tm_val{};
#ifdef _WIN32
    localtime_s(&tm_val, &t);
#else
    localtime_r(&t, &tm_val);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%d.%m.%Y %H:%M:%S", &tm_val);
    return buf;
}

std::pair<std::string, std::string> save_results(
    const std::string& input_audio_path,
    const std::vector<TranscriptionResult>& results,
    const std::string& output_txt_path,
    const LlmAnalysisResult* llm_analysis,
    const std::string& llm_model
) {
    std::string base_name = fs::path(input_audio_path).stem().string();
    if (base_name.empty()) base_name = "audio";
    std::string ts = current_timestamp_compact();

    std::string txt_path = output_txt_path.empty()
                               ? ("results_" + base_name + "_" + ts + ".txt")
                               : output_txt_path;
    std::string json_path;
    if (txt_path.size() > 4 && txt_path.substr(txt_path.size() - 4) == ".txt") {
        json_path = txt_path.substr(0, txt_path.size() - 4) + ".json";
    } else {
        json_path = "results_" + base_name + "_" + ts + ".json";
    }

    const std::string sep80(80, '=');
    const std::string dash80(80, '-');

    // 1. Запись TXT отчета
    {
        std::ofstream f(txt_path);
        if (!f) {
            throw std::runtime_error("Не удалось открыть файл для записи отчета: " + txt_path);
        }
        f << sep80 << "\n";
        f << " ОТЧЕТ О РАСПОЗНАВАНИИ АУДИО (" << results.size() << " ВАРИАНТОВ)\n";
        f << " Исходный файл: " << input_audio_path << "\n";
        f << " Дата теста:    " << current_timestamp_human() << "\n";
        f << sep80 << "\n\n";

        for (const auto& item : results) {
            f << "[" << item.id << "/" << results.size() << "] МОДЕЛЬ: " << item.model << "\n";
            f << "      ПРЕДОБРАБОТКА: " << item.preprocessing << "\n";
            f << "      ВРЕМЯ РАСПОЗНАВАНИЯ: " << std::fixed << std::setprecision(2) << item.time_sec << " сек.\n";
            f << "      ФАЙЛ АУДИО: " << item.audio_file << "\n";
            f << dash80 << "\n";
            f << item.text << "\n";
            f << sep80 << "\n\n";
        }

        if (llm_analysis != nullptr) {
            std::string upper_model = llm_model;
            for (char& c : upper_model) {
                if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
            }
            f << sep80 << "\n";
            f << " ИНТЕЛЛЕКТУАЛЬНЫЙ АНАЛИЗ И КОНСПЕКТ (Qwen2.5-" << upper_model << " GGUF)\n";
            f << sep80 << "\n\n";

            if (!llm_analysis->student_essentials.empty()) {
                f << sep80 << "\n";
                f << " 🎓 ВАЖНО ДЛЯ СТУДЕНТА (БАЛЛЫ, ДЕДЛАЙНЫ, КОНТРОЛЬНЫЕ И АТТЕСТАЦИЯ)\n";
                f << sep80 << "\n\n";
                f << llm_analysis->student_essentials << "\n\n";
            }

            f << sep80 << "\n";
            f << " 📌 КРАТКОЕ САММАРИ И 📋 ТЕЗИСНЫЙ ПЛАН ЛЕКЦИИ\n";
            f << sep80 << "\n\n";
            f << llm_analysis->full_analysis << "\n\n";

            f << sep80 << "\n";
            f << " ✨ ИТОГОВЫЙ СВЯЗНЫЙ ТЕКСТ ЛЕКЦИИ (РЕДАКЦИЯ)\n";
            f << sep80 << "\n\n";
            f << llm_analysis->perfect_text << "\n\n";
            f << sep80 << "\n";
        }
    }

    // 2. Запись JSON дампа
    {
        json j;
        j["input_audio"] = input_audio_path;
        j["timestamp"] = ts;
        j["variants"] = json::array();

        for (const auto& item : results) {
            j["variants"].push_back({
                {"id", item.id},
                {"model", item.model},
                {"preprocessing", item.preprocessing},
                {"time_sec", std::round(item.time_sec * 100.0) / 100.0},
                {"audio_file", item.audio_file},
                {"text", item.text},
            });
        }

        if (llm_analysis != nullptr) {
            j["llm_analysis"] = {
                {"model_used", llm_analysis->model_used},
                {"perfect_text", llm_analysis->perfect_text},
                {"student_essentials", llm_analysis->student_essentials},
                {"summary", llm_analysis->summary},
                {"plan", llm_analysis->plan},
                {"full_analysis", llm_analysis->full_analysis},
            };
        }

        std::ofstream jf(json_path);
        if (!jf) {
            throw std::runtime_error("Не удалось записать JSON-дамп: " + json_path);
        }
        jf << j.dump(2) << "\n";
    }

    return {txt_path, json_path};
}

bool load_report_json(const std::string& json_path, BenchmarkReport& out_report, std::string& err_msg) {
    try {
        std::ifstream f(json_path);
        if (!f) {
            err_msg = "Не удалось открыть JSON-файл: " + json_path;
            return false;
        }
        json j;
        f >> j;

        out_report = BenchmarkReport{};
        out_report.input_audio = j.value("input_audio", "unknown.wav");
        out_report.timestamp = j.value("timestamp", "");
        out_report.output_json_path = json_path;

        if (j.contains("variants") && j["variants"].is_array()) {
            int fallback_id = 1;
            for (const auto& v : j["variants"]) {
                TranscriptionResult tr;
                tr.id = v.value("id", fallback_id++);
                tr.model = v.value("model", "");
                tr.preprocessing = v.value("preprocessing", "");
                tr.time_sec = v.value("time_sec", 0.0);
                tr.audio_file = v.value("audio_file", "");
                tr.text = v.value("text", "");
                tr.ok = tr.text.rfind("[ОШИБКА", 0) != 0;
                out_report.results.push_back(std::move(tr));
            }
        }

        if (j.contains("llm_analysis") && j["llm_analysis"].is_object()) {
            const auto& la = j["llm_analysis"];
            out_report.has_llm_analysis = true;
            out_report.llm_analysis.model_used = la.value("model_used", "3b");
            out_report.llm_analysis.perfect_text = la.value("perfect_text", "");
            out_report.llm_analysis.student_essentials = la.value("student_essentials", "");
            out_report.llm_analysis.summary = la.value("summary", "");
            out_report.llm_analysis.plan = la.value("plan", "");
            out_report.llm_analysis.full_analysis = la.value("full_analysis", "");
        }
        return true;
    } catch (const std::exception& e) {
        err_msg = std::string("Ошибка разбора JSON: ") + e.what();
        return false;
    }
}

std::string format_summary_table(const std::vector<TranscriptionResult>& results) {
    std::ostringstream oss;
    oss << "\n" << std::string(88, '=') << "\n";
    oss << "СВОДНАЯ ТАБЛИЦА (" << results.size() << " ВАРИАНТОВ):\n";
    oss << std::string(88, '=') << "\n";
    oss << "№   | Модель                              | Обработка                        | Время  | Слов\n";
    oss << std::string(88, '-') << "\n";
    for (const auto& r : results) {
        size_t wc = utf8::count_words(r.text);
        oss << std::left << std::setw(3) << r.id << " | "
            << utf8::truncate_codepoints(r.model, 35) << " | "
            << utf8::truncate_codepoints(r.preprocessing, 32) << " | "
            << std::fixed << std::setprecision(1) << r.time_sec << "s | "
            << wc << "\n";
    }
    oss << std::string(88, '=') << "\n";
    return oss.str();
}

} // namespace stt
