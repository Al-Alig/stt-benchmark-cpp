#pragma once

#include "types.hpp"

#include <string>
#include <vector>

namespace stt {

// Запуск только предобработки аудио (4 варианта WAV)
std::vector<AudioVariant> run_audio_preprocessing_only(
    const BenchmarkConfig& cfg,
    const PipelineCallbacks& cb
);

// Полный бенчмарк: 4 предобработки -> 3 модели x 4 = 12 распознаваний -> LLM-анализ -> TXT/JSON отчет
BenchmarkReport run_full_benchmark(
    const BenchmarkConfig& cfg,
    const PipelineCallbacks& cb
);

// Постобработка готового JSON-отчета (аналог process_report.py)
BenchmarkReport process_existing_report(
    const std::string& json_path,
    const BenchmarkConfig& cfg,
    const PipelineCallbacks& cb
);

} // namespace stt
