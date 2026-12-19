#include "audio_processor.hpp"
#include "lecture_analyzer.hpp"
#include "model_downloader.hpp"
#include "pipeline.hpp"
#include "report.hpp"
#include "transcriber.hpp"
#include "utf8_utils.hpp"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <vector>

#define CHECK(cond)                                                                           \
    do {                                                                                      \
        if (!(cond)) {                                                                        \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " -> " #cond << "\n";    \
            std::exit(1);                                                                     \
        }                                                                                     \
    } while (0)

namespace fs = std::filesystem;

static void test_utf8_utils() {
    CHECK(stt::utf8::to_lower("ПРИВЕТ Ёж Hello") == "привет ёж hello");
    CHECK(stt::utf8::capitalize_first("привет мир") == "Привет мир");
    CHECK(stt::utf8::capitalize_first("ёлка") == "Ёлка");
    CHECK(stt::utf8::strip_cjk("Тест 中文 текста 漢字") == "Тест  текста");
    CHECK(stt::utf8::count_words("  Раз   два\tтри\nчетыре ") == 4);
    CHECK(stt::utf8::icontains("Сбер GigaAM-v3 e2e_ctc (Normalized)", "сбер"));
    CHECK(stt::utf8::icontains("Сбер GigaAM-v3 e2e_ctc (Normalized)", "E2E_CTC"));
    std::cout << "[PASS] test_utf8_utils\n";
}

static void test_models_registry_and_tablet_preset() {
    stt::BenchmarkConfig cfg;
    auto all = stt::create_all_transcribers(cfg);
    CHECK(all.size() == 4);
    CHECK(stt::utf8::icontains(all[0]->name(), "e2e_rnnt"));
    CHECK(stt::utf8::icontains(all[1]->name(), "e2e_ctc"));
    CHECK(stt::utf8::icontains(all[2]->name(), "OpenAI Whisper"));
    CHECK(stt::utf8::icontains(all[3]->name(), "Russian"));

    // Пресет планшета: только быстрая новая модель Сбера CTC
    cfg.enable_sber_rnnt = false;
    cfg.enable_sber_ctc = true;
    cfg.enable_whisper_base = false;
    cfg.enable_whisper_ru = false;
    auto fast_only = stt::create_all_transcribers(cfg);
    CHECK(fast_only.size() == 1);
    CHECK(stt::utf8::icontains(fast_only[0]->name(), "e2e_ctc"));

    // Проверка каталога загрузчика моделей
    const auto& catalog = stt::get_model_catalog();
    CHECK(catalog.size() == 6);
    CHECK(stt::find_model_in_catalog("sber_ctc") != nullptr);
    CHECK(stt::find_model_in_catalog("sber_rnnt") != nullptr);
    CHECK(stt::find_model_in_catalog("whisper_turbo") != nullptr);
    CHECK(stt::find_model_in_catalog("whisper_ru") != nullptr);
    CHECK(stt::find_model_in_catalog("qwen_1_5b") != nullptr);
    CHECK(stt::find_model_in_catalog("qwen_3b") != nullptr);
    std::cout << "[PASS] test_models_registry_and_tablet_preset\n";
}

static void test_audio_processor_dsp() {
    const int sr = 16000;
    const size_t n = sr * 2;
    std::vector<float> quiet_noisy(n);
    for (size_t i = 0; i < n; ++i) {
        double t = static_cast<double>(i) / sr;
        double tone = (i > sr / 2 && i < 3 * sr / 2) ? 0.02 * std::sin(2.0 * 3.14159265 * 440.0 * t) : 0.0;
        double noise = 0.004 * std::sin(2.0 * 3.14159265 * 3700.0 * t);
        quiet_noisy[i] = static_cast<float>(tone + noise);
    }

    fs::path tmp_dir = fs::temp_directory_path() / "stt_cpp_unit_test";
    fs::create_directories(tmp_dir);
    fs::path in_wav = tmp_dir / "synthetic.wav";

    CHECK(stt::AudioProcessor::write_wav(in_wav.string(), quiet_noisy, sr));

    stt::AudioProcessor proc(16000);
    auto variants = proc.generate_all_variants(in_wav.string(), (tmp_dir / "variants").string());
    CHECK(variants.size() == 4);
    for (const auto& v : variants) {
        CHECK(fs::exists(v.file_path));
        std::vector<float> loaded;
        int out_sr = 0;
        CHECK(stt::AudioProcessor::read_wav(v.file_path, loaded, out_sr));
        CHECK(out_sr == 16000);
        CHECK(loaded.size() == n);
    }

    auto norm = proc.normalize_volume(quiet_noisy, -20.0f);
    float peak = 0.0f;
    double rms_before = 0.0, rms_after = 0.0;
    for (size_t i = 0; i < n; ++i) {
        rms_before += quiet_noisy[i] * quiet_noisy[i];
        rms_after += norm[i] * norm[i];
        peak = std::max(peak, std::fabs(norm[i]));
    }
    rms_before = std::sqrt(rms_before / n);
    rms_after = std::sqrt(rms_after / n);
    CHECK(rms_after > rms_before * 5.0);
    CHECK(peak <= 0.951f);

    std::vector<float> long_audio(sr * 35, 0.05f);
    for (size_t i = static_cast<size_t>(18.3 * sr); i < static_cast<size_t>(18.7 * sr); ++i) {
        long_audio[i] = 0.0001f;
    }
    auto chunks = stt::SberGigaAMTranscriber::split_audio_by_pauses(long_audio, sr);
    CHECK(chunks.size() == 2);
    double first_sec = static_cast<double>(chunks[0].size()) / sr;
    CHECK(first_sec >= 18.0 && first_sec <= 19.0);

    std::error_code ec;
    fs::remove_all(tmp_dir, ec);
    std::cout << "[PASS] test_audio_processor_dsp\n";
}

static void test_fixed_summary_and_reports() {
    std::string raw =
        "добрый день студенты! подписывайтесь на наш канал! "
        "минимальный балл для допуска к сессии равен 25 баллам, а на оценку пять нужно набрать от 45 баллов. "
        "ставьте лайки. "
        "журнал лабораторных работ заполняется на каждом занятии и проверяется перед зачетом. "
        "субтитры сделал DimaTorzok "
        "тему индивидуального задания нужно выбрать до следующего четверга. "
        "далее мы рассмотрим основы цифровой обработки сигналов и быстрое преобразование Фурье. "
        "спектральный анализ позволяет эффективно отделять полезный речевой сигнал от фонового шума. "
        "в конце семестра пройдут две контрольные работы по алгоритмам и структурам данных.";

    std::string cleaned = stt::clean_stt_artifacts(raw);
    CHECK(!stt::utf8::icontains(cleaned, "подписывайтесь"));
    CHECK(!stt::utf8::icontains(cleaned, "ставьте лайки"));
    CHECK(!stt::utf8::icontains(cleaned, "dimatorzok"));

    // Проверяем работу исправленного нативного саммари и плана
    stt::BenchmarkConfig cfg;
    cfg.llm_model = "extractive";
    stt::QwenLectureAnalyzer analyzer(cfg);
    auto analysis = analyzer.process_all({{"2. Сбер GigaAM-v3 e2e_ctc (Normalized)", raw}});

    CHECK(analysis.used_extractive_fallback);
    CHECK(analysis.model_used == "extractive-cpp");
    CHECK(!analysis.summary.empty());
    CHECK(!analysis.plan.empty());
    CHECK(analysis.plan.find("1.") != std::string::npos);
    CHECK(analysis.student_essentials.find("25") != std::string::npos);
    CHECK(analysis.student_essentials.find("контрольные") != std::string::npos);
    CHECK(analysis.full_analysis.find("КРАТКОЕ САММАРИ") != std::string::npos);
    CHECK(analysis.full_analysis.find("ТЕЗИСНЫЙ ПЛАН") != std::string::npos);

    // Проверка Q&A по распознанному тексту лекции
    std::string qa_ans = analyzer.answer_question(analysis.perfect_text, "Сколько баллов нужно для допуска к сессии?");
    CHECK(qa_ans.find("25") != std::string::npos);
    std::string qa_none = analyzer.answer_question(analysis.perfect_text, "Какая погода на Марсе?");
    CHECK(stt::utf8::icontains(qa_none, "не найдено"));

    // Проверка сохранения и загрузки JSON/TXT отчета
    fs::path tmp_dir = fs::temp_directory_path() / "stt_cpp_report_test";
    fs::create_directories(tmp_dir);
    fs::path txt_out = tmp_dir / "test_report.txt";

    std::vector<stt::TranscriptionResult> results = {
        {1, "2. Сбер GigaAM-v3 e2e_ctc (Быстрый CTC для планшета)", "2. Нормализация громкости (Normalized)", 1.15, "a.wav", raw, true},
    };
    auto [saved_txt, saved_json] = stt::save_results("lecture.wav", results, txt_out.string(), &analysis, analysis.model_used);
    CHECK(fs::exists(saved_txt));
    CHECK(fs::exists(saved_json));

    stt::BenchmarkReport loaded;
    std::string err;
    CHECK(stt::load_report_json(saved_json, loaded, err));
    CHECK(loaded.results.size() == 1);
    CHECK(loaded.has_llm_analysis);
    CHECK(!loaded.llm_analysis.summary.empty());

    std::error_code ec;
    fs::remove_all(tmp_dir, ec);
    std::cout << "[PASS] test_fixed_summary_and_reports\n";
}

int main() {
    test_utf8_utils();
    test_models_registry_and_tablet_preset();
    test_audio_processor_dsp();
    test_fixed_summary_and_reports();
    std::cout << "\nВсе юнит-тесты STT Benchmark C++ (Tablet Edition) успешно пройдены!\n";
    return 0;
}
