#pragma once

#include "types.hpp"

#include <string>
#include <utility>
#include <vector>

namespace stt {

// Очистка типичных артефактов STT (YouTube-вставки, субтитры Whisper, лишние пробелы)
std::string clean_stt_artifacts(const std::string& text);

// Универсальная структуризация текста лекции на абзацы (3-5 предложений) и логические разделы
std::string format_transcript_with_structure(const std::string& text);

class QwenLectureAnalyzer {
public:
    explicit QwenLectureAnalyzer(const BenchmarkConfig& cfg);

    // Выбор лучшей версии транскрипции (GigaAM Normalized -> GigaAM -> Normalized -> первая валидная)
    static std::string select_canonical_transcript(const std::vector<std::pair<std::string, std::string>>& model_variants);

    // Загрузка/проверка локального GGUF и llama-cli
    bool load(const PipelineCallbacks* cb = nullptr);

    // Выгрузка ресурсов
    void unload(const PipelineCallbacks* cb = nullptr);

    // Шаг 1: Идеальный связный структурированный текст (100% нативный C++)
    std::string synthesize_perfect_text(
        const std::vector<std::pair<std::string, std::string>>& model_variants,
        const PipelineCallbacks* cb = nullptr
    ) const;

    // Шаг 2: Выделение практической информации для студента (LLM или нативный C++ экстрактор)
    std::string extract_student_essentials(
        const std::string& full_text,
        const PipelineCallbacks* cb = nullptr
    );

    // Шаг 3: Краткое саммари и структурированный тезисный план (LLM или нативный C++ экстрактивный суммаризатор)
    struct SummaryAndPlan {
        std::string full_analysis;
        std::string summary;
        std::string plan;
        bool used_extractive = false;
    };
    SummaryAndPlan generate_summary_and_plan(
        const std::string& full_text,
        const PipelineCallbacks* cb = nullptr
    );

    // Нативный офлайн-суммаризатор на C++ (работает мгновенно на планшете без GGUF)
    static SummaryAndPlan generate_extractive_summary_and_plan(const std::string& full_text);
    static std::string extract_student_essentials_native(const std::string& full_text);

    // Ответ на вопрос пользователя строго по распознанному тексту лекции (Qwen2.5 + RAG-lite или нативный C++)
    std::string answer_question(
        const std::string& lecture_text,
        const std::string& question,
        const PipelineCallbacks* cb = nullptr
    );
    static std::string answer_question_native(
        const std::string& lecture_text,
        const std::string& question
    );

    // Полный конвейер анализа (Шаги 1 + 2 + 3)
    LlmAnalysisResult process_all(
        const std::vector<std::pair<std::string, std::string>>& model_variants,
        const PipelineCallbacks* cb = nullptr
    );

private:
    BenchmarkConfig cfg_;
    std::string resolved_size_;
    std::string llama_bin_;
    std::string model_path_;
    bool loaded_ = false;
    bool force_extractive_ = false;

    std::string generate_response(
        const std::string& system_prompt,
        const std::string& user_prompt,
        int max_new_tokens,
        bool& ok_out
    ) const;
};

} // namespace stt
