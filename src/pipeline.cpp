#include "pipeline.hpp"

#include "audio_processor.hpp"
#include "lecture_analyzer.hpp"
#include "report.hpp"
#include "transcriber.hpp"
#include "utf8_utils.hpp"

#include <chrono>
#include <filesystem>
#include <iomanip>
#include <sstream>

namespace fs = std::filesystem;

namespace stt {

std::vector<AudioVariant> run_audio_preprocessing_only(
    const BenchmarkConfig& cfg,
    const PipelineCallbacks& cb
) {
    cb.progress(0.05, "Загрузка и предобработка аудио...");
    AudioProcessor processor(16000);
    fs::path temp_dir = fs::path(cfg.audio_path).parent_path() / "temp_audio_variants";
    if (temp_dir.empty()) {
        temp_dir = "temp_audio_variants";
    }
    auto variants = processor.generate_all_variants(cfg.audio_path, temp_dir.string(), &cb);
    cb.progress(1.0, "Предобработка завершена (4 WAV)");
    return variants;
}

BenchmarkReport run_full_benchmark(
    const BenchmarkConfig& cfg,
    const PipelineCallbacks& cb
) {
    BenchmarkReport report;
    report.input_audio = cfg.audio_path;
    report.timestamp = current_timestamp_compact();

    auto transcribers = create_all_transcribers(cfg);
    const int total_variants = static_cast<int>(transcribers.size() * 4);

    cb.log("================================================================================");
    cb.log("       BENCHMARK РАСПОЗНАВАНИЯ РУССКОЙ РЕЧИ (C++17 | Tablet Ready)");
    cb.log("       " + std::to_string(transcribers.size()) + " МОДЕЛЕЙ x 4 ПРЕДОБРАБОТКИ = " +
           std::to_string(total_variants) + " ВАРИАНТОВ ТЕКСТА");
    cb.log("       Движок Whisper: " + cfg.engine + " | Beam: " + std::to_string(cfg.beam_size) +
           " | Устройство: " + cfg.device + " | Потоки: " + std::to_string(cfg.threads));
    cb.log("================================================================================");

    // 1. Предобработка аудио (4 варианта)
    cb.progress(0.05, "Подготовка 4 вариантов аудио...");
    AudioProcessor processor(16000);
    fs::path parent_dir = fs::path(cfg.audio_path).parent_path();
    fs::path temp_dir = parent_dir.empty() ? fs::path("temp_audio_variants") : (parent_dir / "temp_audio_variants");
    report.temp_audio_dir = temp_dir.string();
    report.audio_variants = processor.generate_all_variants(cfg.audio_path, report.temp_audio_dir, &cb);

    if (cb.is_cancelled()) {
        cb.log("\n[ОСТАНОВЛЕНО] Операция отменена пользователем после предобработки.");
        return report;
    }

    // 2. Последовательный прогон выбранных моделей x 4 варианта
    cb.log("\n================================================================================");
    cb.log("НАЧАЛО РАСПОЗНАВАНИЯ (МОДЕЛИ ЗАГРУЖАЮТСЯ ПО ОДНОЙ)");
    cb.log("================================================================================");

    int total_counter = 1;

    for (auto& tr : transcribers) {
        if (cb.is_cancelled()) break;

        cb.log("\n>>> [ШАГ] Подготовка модели: " + tr->name());
        cb.log("    Описание: " + tr->description());

        bool load_ok = true;
        std::string load_error;
        try {
            tr->load(&cb);
        } catch (const std::exception& e) {
            load_ok = false;
            load_error = e.what();
            cb.log("❌ Ошибка при загрузке модели " + tr->name() + ": " + load_error);
        }

        for (const auto& variant : report.audio_variants) {
            if (cb.is_cancelled()) break;

            double frac = 0.15 + 0.65 * (static_cast<double>(total_counter - 1) / std::max(1, total_variants));
            cb.progress(frac, "Тест " + std::to_string(total_counter) + "/" + std::to_string(total_variants) +
                                  ": " + tr->name());
            cb.log("  -> Тест " + std::to_string(total_counter) + "/" + std::to_string(total_variants) +
                   ": " + variant.label + "...");

            auto t0 = std::chrono::steady_clock::now();
            TranscriptionResult entry;
            entry.id = total_counter;
            entry.model = tr->name();
            entry.preprocessing = variant.label;
            entry.audio_file = variant.file_path;

            if (!load_ok) {
                entry.ok = false;
                entry.text = "[ОШИБКА ЗАГРУЗКИ МОДЕЛИ: " + load_error + "]";
            } else {
                try {
                    entry.text = tr->transcribe(variant.file_path, &cb);
                    entry.ok = true;
                } catch (const std::exception& e) {
                    entry.ok = false;
                    entry.text = std::string("[ОШИБКА РАСПОЗНАВАНИЯ: ") + e.what() + "]";
                }
            }

            auto t1 = std::chrono::steady_clock::now();
            entry.time_sec = std::chrono::duration<double>(t1 - t0).count();

            report.results.push_back(entry);
            if (cb.on_variant_done) {
                cb.on_variant_done(entry);
            }

            std::ostringstream res_log;
            res_log << "--------------------------------------------------------------------------------\n"
                    << "РЕЗУЛЬТАТ [" << entry.id << "/" << total_variants << "] | "
                    << entry.model << " | " << entry.preprocessing << " ("
                    << std::fixed << std::setprecision(2) << entry.time_sec << "s):\n"
                    << (entry.text.empty() ? "[Пустой результат]" : entry.text) << "\n"
                    << "--------------------------------------------------------------------------------";
            cb.log(res_log.str());

            ++total_counter;
        }

        tr->unload(&cb);
    }

    // 3. Этап LLM-анализа
    if (cfg.run_llm && !cb.is_cancelled() && !report.results.empty()) {
        cb.progress(0.85, "LLM-анализ лекции (Qwen2.5)...");
        try {
            QwenLectureAnalyzer analyzer(cfg);
            std::vector<std::pair<std::string, std::string>> candidates;
            candidates.reserve(report.results.size());
            for (const auto& r : report.results) {
                std::string key = "[" + std::to_string(r.id) + "] " + r.model + " (" + r.preprocessing + ")";
                candidates.emplace_back(std::move(key), r.text);
            }
            report.llm_analysis = analyzer.process_all(candidates, &cb);
            report.has_llm_analysis = true;
            analyzer.unload(&cb);
        } catch (const std::exception& e) {
            cb.log(std::string("⚠️ Ошибка при выполнении LLM-анализа: ") + e.what());
        }
    }

    // 4. Сохранение результатов
    cb.progress(0.95, "Сохранение TXT и JSON отчетов...");
    std::string chosen_model = report.has_llm_analysis ? report.llm_analysis.model_used : cfg.llm_model;
    auto [txt_path, json_path] = save_results(
        report.input_audio,
        report.results,
        cfg.output_txt_path,
        report.has_llm_analysis ? &report.llm_analysis : nullptr,
        chosen_model
    );
    report.output_txt_path = txt_path;
    report.output_json_path = json_path;

    cb.log("\n================================================================================");
    cb.log("ТЕСТИРОВАНИЕ ЗАВЕРШЕНО!");
    cb.log("================================================================================");
    cb.log("📄 Полный текстовый отчет: " + fs::absolute(txt_path).string());
    cb.log("📊 JSON-дамп:              " + fs::absolute(json_path).string());
    cb.log("📁 Аудио-варианты:         " + fs::absolute(report.temp_audio_dir).string());
    cb.log(format_summary_table(report.results));

    cb.progress(1.0, "Готово!");
    return report;
}

BenchmarkReport process_existing_report(
    const std::string& json_path,
    const BenchmarkConfig& cfg,
    const PipelineCallbacks& cb
) {
    cb.log("================================================================================");
    cb.log("ОБРАБОТКА ГОТОВОГО ОТЧЕТА: " + fs::path(json_path).filename().string());
    cb.log("Режим выбора LLM: " + cfg.llm_model);
    cb.log("================================================================================");

    cb.progress(0.10, "Загрузка JSON-отчета...");
    BenchmarkReport report;
    std::string err;
    if (!load_report_json(json_path, report, err)) {
        throw std::runtime_error(err);
    }
    if (report.results.empty()) {
        throw std::runtime_error("В файле нет результатов распознавания (variants пуст).");
    }

    std::vector<std::pair<std::string, std::string>> candidates;
    size_t total_words = 0;
    size_t max_words = 0;
    for (const auto& r : report.results) {
        std::string key = "[" + std::to_string(r.id) + "] " + r.model + " (" + r.preprocessing + ")";
        size_t wc = utf8::count_words(r.text);
        total_words += wc;
        max_words = std::max(max_words, wc);
        candidates.emplace_back(std::move(key), r.text);
        if (cb.on_variant_done) {
            cb.on_variant_done(r);
        }
    }

    cb.log("[OK] Загружено версий для анализа: " + std::to_string(candidates.size()));
    cb.log("  -> Максимальная длина одного варианта: " + std::to_string(max_words) + " слов");
    cb.log("  -> Суммарный объем всех вариантов: " + std::to_string(total_words) + " слов");

    cb.progress(0.40, "Структуризация и LLM-анализ...");
    QwenLectureAnalyzer analyzer(cfg);
    report.llm_analysis = analyzer.process_all(candidates, &cb);
    report.has_llm_analysis = true;
    analyzer.unload(&cb);

    cb.progress(0.90, "Сохранение обновленных отчетов...");
    std::string txt_path = json_path;
    if (txt_path.size() > 5 && txt_path.substr(txt_path.size() - 5) == ".json") {
        txt_path = txt_path.substr(0, txt_path.size() - 5) + ".txt";
    } else {
        txt_path += ".txt";
    }

    auto [saved_txt, saved_json] = save_results(
        report.input_audio,
        report.results,
        txt_path,
        &report.llm_analysis,
        report.llm_analysis.model_used
    );
    report.output_txt_path = saved_txt;
    report.output_json_path = saved_json;

    cb.log("\n[OK] Обновленный текстовый отчет сохранен в: " + saved_txt);
    cb.log("[OK] JSON-отчет обновлен в: " + saved_json);
    cb.progress(1.0, "Отчет обработан!");
    return report;
}

} // namespace stt
