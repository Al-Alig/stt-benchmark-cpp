#include "lecture_analyzer.hpp"
#include "model_downloader.hpp"
#include "pipeline.hpp"
#include "types.hpp"

#ifdef ENABLE_GTK_GUI
#include "gui.hpp"
#endif

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace {

void print_help(const char* prog) {
    std::cout
        << "Использование: " << prog << " [ОПЦИИ]\n\n"
        << "По умолчанию запускается графический интерфейс GTK3 (адаптированный под планшет).\n"
        << "Если передан флаг --cli, -a/--audio, --preprocess-only, --process-report или --summarize-txt,\n"
        << "программа работает в консольном режиме (CLI).\n\n"
        << "Опции:\n"
        << "  --gui                          Принудительно запустить графический интерфейс (GTK3)\n"
        << "  --cli                          Принудительно запустить в консольном режиме\n"
        << "  -a, --audio <путь>             Путь к аудиофайлу (WAV/MP3/M4A/OGG/OPUS/AAC/FLAC/MP4)\n"
        << "  -o, --output <путь>            Путь для сохранения текстового отчета (.txt)\n"
        << "  --preprocess-only              Сгенерировать только 4 варианта предобработки WAV\n"
        << "  --process-report <json>        Постобработка готового JSON-отчета (аналог process_report.py)\n"
        << "  --summarize-txt <txt>          Сделать саммари, план и блок для студента из готового TXT\n"
        << "  --ask \"<вопрос>\"               Задать вопрос по распознанной лекции (или TXT/JSON)\n"
        << "  --list-models                  Показать каталог моделей для скачивания и их статус\n"
        << "  --download-model <id>          Скачать модель (sber_ctc, sber_rnnt, whisper_turbo, whisper_ru, qwen_1_5b, qwen_3b)\n"
        << "  --tablet-preset                Быстрый режим для планшета (Сбер GigaAM-v3 e2e_ctc + C++ саммари)\n"
        << "  --only-sber-ctc                Запустить только новую модель Сбера GigaAM-v3 e2e_ctc\n"
        << "  --device <cpu|cuda>            Устройство (по умолчанию cpu)\n"
        << "  --cache-dir <папка>            Папка кэша моделей (по умолчанию models_cache)\n"
        << "  --engine <faster|transformers> Движок Whisper (по умолчанию faster)\n"
        << "  --beam-size <N>                Ширина луча для Whisper (по умолчанию 5)\n"
        << "  --llm-model <auto|extractive|1.5b|3b|7b>  Режим анализа (по умолчанию auto)\n"
        << "  --no-llm                       Отключить анализ/саммари\n"
        << "  --threads <N>                  Количество CPU-потоков (автоподбор под планшет)\n"
        << "  --whisper-bin <путь>           Путь к бинарнику whisper-cli\n"
        << "  --llama-bin <путь>             Путь к бинарнику llama-cli\n"
        << "  --gigaam-bin <путь>            Путь к бинарнику sherpa-onnx-offline / gigaam-cli\n"
        << "  -h, --help                     Показать эту справку\n";
}

} // namespace

int main(int argc, char** argv) {
    stt::BenchmarkConfig cfg;
    bool force_gui = false;
    bool force_cli = false;
    bool preprocess_only = false;
    std::string process_report_json;
    std::string summarize_txt_path;
    std::string ask_question;
    bool list_models = false;
    std::string download_model_id;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto need_val = [&](const std::string& flag) -> std::string {
            if (i + 1 >= argc) {
                std::cerr << "Ошибка: опция " << flag << " требует аргумент.\n";
                std::exit(1);
            }
            return argv[++i];
        };

        if (arg == "-h" || arg == "--help") {
            print_help(argv[0]);
            return 0;
        } else if (arg == "--gui") {
            force_gui = true;
        } else if (arg == "--cli") {
            force_cli = true;
        } else if (arg == "-a" || arg == "--audio") {
            cfg.audio_path = need_val(arg);
        } else if (arg == "-o" || arg == "--output") {
            cfg.output_txt_path = need_val(arg);
        } else if (arg == "--preprocess-only") {
            preprocess_only = true;
        } else if (arg == "--process-report") {
            process_report_json = need_val(arg);
        } else if (arg == "--summarize-txt") {
            summarize_txt_path = need_val(arg);
        } else if (arg == "--ask") {
            ask_question = need_val(arg);
        } else if (arg == "--list-models") {
            list_models = true;
        } else if (arg == "--download-model") {
            download_model_id = need_val(arg);
        } else if (arg == "--tablet-preset") {
            cfg.tablet_mode = true;
            cfg.device = "cpu";
            cfg.enable_sber_rnnt = false;
            cfg.enable_sber_ctc = true;
            cfg.enable_whisper_base = false;
            cfg.enable_whisper_ru = false;
            cfg.llm_model = "extractive";
        } else if (arg == "--only-sber-ctc") {
            cfg.enable_sber_rnnt = false;
            cfg.enable_sber_ctc = true;
            cfg.enable_whisper_base = false;
            cfg.enable_whisper_ru = false;
        } else if (arg == "--device") {
            cfg.device = need_val(arg);
        } else if (arg == "--cache-dir") {
            cfg.cache_dir = need_val(arg);
        } else if (arg == "--engine") {
            cfg.engine = need_val(arg);
        } else if (arg == "--beam-size") {
            cfg.beam_size = std::stoi(need_val(arg));
        } else if (arg == "--llm-model") {
            cfg.llm_model = need_val(arg);
        } else if (arg == "--no-llm") {
            cfg.run_llm = false;
        } else if (arg == "--threads") {
            cfg.threads = std::stoi(need_val(arg));
        } else if (arg == "--whisper-bin") {
            cfg.whisper_cli_bin = need_val(arg);
        } else if (arg == "--llama-bin") {
            cfg.llama_cli_bin = need_val(arg);
        } else if (arg == "--gigaam-bin") {
            cfg.gigaam_cli_bin = need_val(arg);
        } else {
            std::cerr << "Неизвестный аргумент: " << arg << "\n";
            print_help(argv[0]);
            return 1;
        }
    }

    bool should_run_cli = force_cli || preprocess_only || !process_report_json.empty() ||
                          !summarize_txt_path.empty() || list_models || !download_model_id.empty() ||
                          !cfg.audio_path.empty();
    if (force_gui) {
        should_run_cli = false;
    }

#ifdef ENABLE_GTK_GUI
    if (!should_run_cli) {
        int rc = stt::run_gui(argc, argv, cfg);
        if (rc != 0) {
            std::cerr << "Не удалось запустить GTK3 GUI (проверьте переменную DISPLAY). "
                      << "Используйте --help для запуска в CLI режиме.\n";
        }
        return rc;
    }
#endif

    stt::PipelineCallbacks cb;
    cb.on_log = [](const std::string& line) {
        std::cout << line << std::endl;
    };

    try {
        if (list_models) {
            std::cout << "Доступные модели (папка кэша: " << cfg.cache_dir << "):\n";
            for (const auto& m : stt::get_model_catalog()) {
                bool ok = stt::is_model_downloaded(m.id, cfg.cache_dir);
                std::cout << "  " << (ok ? "[✓] " : "[ ] ") << m.id << " — " << m.display_name << "\n";
            }
            return 0;
        }

        if (!download_model_id.empty()) {
            std::string err;
            if (!stt::download_model(download_model_id, cfg.cache_dir, cb, err)) {
                throw std::runtime_error(err);
            }
            return 0;
        }

        if (!summarize_txt_path.empty()) {
            std::ifstream in(summarize_txt_path);
            if (!in) {
                throw std::runtime_error("Не удалось открыть TXT-файл: " + summarize_txt_path);
            }
            std::ostringstream ss;
            ss << in.rdbuf();
            stt::QwenLectureAnalyzer analyzer(cfg);
            if (!ask_question.empty()) {
                std::string ans = analyzer.answer_question(ss.str(), ask_question, &cb);
                analyzer.unload(&cb);
                std::cout << "\nОтвет на вопрос «" << ask_question << "»:\n" << ans << "\n";
            } else {
                auto res = analyzer.process_all({{"TXT", ss.str()}}, &cb);
                analyzer.unload(&cb);
                std::cout << "\n" << res.student_essentials << "\n\n" << res.full_analysis << "\n";
            }
            return 0;
        }

        if (!process_report_json.empty()) {
            auto rep = stt::process_existing_report(process_report_json, cfg, cb);
            if (!ask_question.empty() && rep.has_llm_analysis) {
                stt::QwenLectureAnalyzer analyzer(cfg);
                std::string ans = analyzer.answer_question(rep.llm_analysis.perfect_text, ask_question, &cb);
                analyzer.unload(&cb);
                std::cout << "\nОтвет на вопрос «" << ask_question << "»:\n" << ans << "\n";
            }
            return 0;
        }

        if (cfg.audio_path.empty()) {
            std::cout << "👉 Введите путь к аудиофайлу: ";
            std::getline(std::cin, cfg.audio_path);
            if (!cfg.audio_path.empty() && (cfg.audio_path.front() == '"' || cfg.audio_path.front() == '\'')) {
                cfg.audio_path.erase(cfg.audio_path.begin());
            }
            if (!cfg.audio_path.empty() && (cfg.audio_path.back() == '"' || cfg.audio_path.back() == '\'')) {
                cfg.audio_path.pop_back();
            }
        }

        if (preprocess_only) {
            auto variants = stt::run_audio_preprocessing_only(cfg, cb);
            for (const auto& v : variants) {
                std::cout << "  " << v.label << " -> " << v.file_path << "\n";
            }
            return 0;
        }

        auto rep = stt::run_full_benchmark(cfg, cb);
        if (!ask_question.empty()) {
            std::string lecture_txt = rep.has_llm_analysis ? rep.llm_analysis.perfect_text : "";
            if (lecture_txt.empty() && !rep.results.empty()) {
                std::vector<std::pair<std::string, std::string>> cands;
                for (const auto& r : rep.results) cands.emplace_back(r.model + " " + r.preprocessing, r.text);
                lecture_txt = stt::QwenLectureAnalyzer::select_canonical_transcript(cands);
            }
            stt::QwenLectureAnalyzer analyzer(cfg);
            std::string ans = analyzer.answer_question(lecture_txt, ask_question, &cb);
            analyzer.unload(&cb);
            std::cout << "\nОтвет на вопрос «" << ask_question << "»:\n" << ans << "\n";
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "❌ Ошибка: " << e.what() << "\n";
        return 1;
    }
}
