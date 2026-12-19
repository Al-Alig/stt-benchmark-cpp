#pragma once

#include "types.hpp"

#include <string>
#include <utility>
#include <vector>

namespace stt {

// Текущая метка времени YYYYMMDD_HHMMSS и DD.MM.YYYY HH:MM:SS
std::string current_timestamp_compact();
std::string current_timestamp_human();

// Сохраняет подробный .txt отчет и .json дамп (полный аналог save_results из main.py)
std::pair<std::string, std::string> save_results(
    const std::string& input_audio_path,
    const std::vector<TranscriptionResult>& results,
    const std::string& output_txt_path = "",
    const LlmAnalysisResult* llm_analysis = nullptr,
    const std::string& llm_model = "3b"
);

// Загружает существующий JSON-отчет (для process_report.py режима и GUI)
bool load_report_json(const std::string& json_path, BenchmarkReport& out_report, std::string& err_msg);

// Форматирует сводную текстовую таблицу 12 вариантов
std::string format_summary_table(const std::vector<TranscriptionResult>& results);

} // namespace stt
