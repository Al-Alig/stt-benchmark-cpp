#include "gui.hpp"

#include "lecture_analyzer.hpp"
#include "model_downloader.hpp"
#include "pipeline.hpp"
#include "utf8_utils.hpp"

#include <gtk/gtk.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <sstream>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace stt {

namespace {

enum {
    COL_ID = 0,
    COL_MODEL,
    COL_PREP,
    COL_TIME,
    COL_WORDS,
    COL_STATUS,
    COL_TEXT,
    NUM_COLS
};

struct RecentAudioEntry {
    std::string full_path;
    std::string display_label;
    fs::file_time_type mtime;
};

struct AppState {
    GtkWidget* window = nullptr;
    GtkWidget* audio_entry = nullptr;
    GtkWidget* recent_combo = nullptr;
    GtkWidget* model_combo = nullptr;
    GtkWidget* summary_combo = nullptr;
    GtkWidget* device_combo = nullptr;

    GtkWidget* btn_run = nullptr;
    GtkWidget* btn_summarize_txt = nullptr;
    GtkWidget* btn_preprocess = nullptr;
    GtkWidget* btn_download = nullptr;
    GtkWidget* btn_stop = nullptr;
    GtkWidget* qa_entry = nullptr;
    GtkWidget* btn_ask = nullptr;

    GtkWidget* progress_bar = nullptr;
    GtkWidget* notebook = nullptr;

    GtkTextBuffer* summary_buf = nullptr;
    GtkTextBuffer* perfect_text_buf = nullptr;
    GtkTextBuffer* student_buf = nullptr;
    GtkTextBuffer* qa_buf = nullptr;
    GtkWidget* qa_view = nullptr;
    GtkTextBuffer* log_buf = nullptr;
    GtkWidget* log_view = nullptr;

    GtkListStore* table_store = nullptr;
    GtkWidget* tree_view = nullptr;

    std::string cache_dir = "models_cache";
    std::string current_lecture_text;
    std::vector<RecentAudioEntry> recent_files;
    bool updating_recent = false;

    std::atomic<bool> running{false};
    std::atomic<bool> cancel_requested{false};
    std::thread worker;
};

void set_text_buffer(GtkTextBuffer* buf, const std::string& text) {
    gtk_text_buffer_set_text(buf, text.c_str(), -1);
}

void append_log_ui(AppState* app, const std::string& line) {
    GtkTextIter end_iter;
    gtk_text_buffer_get_end_iter(app->log_buf, &end_iter);
    std::string with_nl = line + "\n";
    gtk_text_buffer_insert(app->log_buf, &end_iter, with_nl.c_str(), -1);

    GtkTextMark* mark = gtk_text_buffer_get_insert(app->log_buf);
    gtk_text_buffer_get_end_iter(app->log_buf, &end_iter);
    gtk_text_buffer_place_cursor(app->log_buf, &end_iter);
    gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(app->log_view), mark);
}

void set_controls_busy(AppState* app, bool busy) {
    gtk_widget_set_sensitive(app->btn_run, !busy);
    gtk_widget_set_sensitive(app->btn_summarize_txt, !busy);
    gtk_widget_set_sensitive(app->btn_preprocess, !busy);
    gtk_widget_set_sensitive(app->btn_download, !busy);
    gtk_widget_set_sensitive(app->btn_ask, !busy);
    gtk_widget_set_sensitive(app->btn_stop, busy);
}

void append_qa_ui(AppState* app, const std::string& block) {
    GtkTextIter end_iter;
    gtk_text_buffer_get_end_iter(app->qa_buf, &end_iter);
    std::string s = block + "\n\n";
    gtk_text_buffer_insert(app->qa_buf, &end_iter, s.c_str(), -1);
    GtkTextMark* mark = gtk_text_buffer_get_insert(app->qa_buf);
    gtk_text_buffer_get_end_iter(app->qa_buf, &end_iter);
    gtk_text_buffer_place_cursor(app->qa_buf, &end_iter);
    gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(app->qa_view), mark);
}

bool is_audio_extension(const fs::path& p) {
    std::string ext = utf8::to_lower(p.extension().string());
    static const std::vector<std::string> exts = {
        ".wav", ".mp3", ".m4a", ".ogg", ".opus", ".aac", ".flac", ".mp4", ".amr", ".3gp", ".webm", ".wma"
    };
    return std::find(exts.begin(), exts.end(), ext) != exts.end();
}

std::string default_downloads_dir() {
#ifdef _WIN32
    const char* up = std::getenv("USERPROFILE");
    if (up) {
        fs::path dl = fs::path(up) / "Downloads";
        if (fs::exists(dl)) return dl.string();
        return up;
    }
    return ".";
#else
    if (fs::exists("/sdcard/Download")) return "/sdcard/Download";
    const char* home = std::getenv("HOME");
    if (home) {
        fs::path dl = fs::path(home) / "Downloads";
        if (fs::exists(dl)) return dl.string();
        return home;
    }
    return ".";
#endif
}

std::vector<std::pair<std::string, std::string>> platform_audio_dirs() {
    std::vector<std::pair<std::string, std::string>> dirs;
#ifdef _WIN32
    const char* up = std::getenv("USERPROFILE");
    if (up) {
        fs::path base(up);
        dirs.push_back({(base / "Downloads").string(), "Загрузки"});
        dirs.push_back({(base / "Downloads" / "Telegram Desktop").string(), "Telegram"});
        dirs.push_back({(base / "Music").string(), "Музыка"});
        dirs.push_back({(base / "Desktop").string(), "Рабочий стол"});
    }
#else
    dirs.push_back({"/sdcard/Download/Telegram", "Telegram"});
    dirs.push_back({"/sdcard/Download", "Загрузки"});
    dirs.push_back({"/sdcard/Recordings", "Диктофон"});
    dirs.push_back({"/sdcard/Music", "Музыка"});
    const char* home = std::getenv("HOME");
    if (home) {
        dirs.push_back({(fs::path(home) / "Downloads").string(), "Downloads"});
    }
#endif
    return dirs;
}

void refresh_recent_audio_list(AppState* app) {
    app->updating_recent = true;
    app->recent_files.clear();
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(app->recent_combo));

    for (const auto& [dir, tag] : platform_audio_dirs()) {
        std::error_code ec;
        if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (ec) break;
            if (!entry.is_regular_file(ec)) continue;
            if (!is_audio_extension(entry.path())) continue;

            RecentAudioEntry item;
            item.full_path = entry.path().string();
            item.mtime = entry.last_write_time(ec);
            double mb = static_cast<double>(entry.file_size(ec)) / (1024.0 * 1024.0);
            std::ostringstream lbl;
            lbl << "[" << tag << "] " << entry.path().filename().string()
                << " (" << std::fixed << std::setprecision(1) << mb << " МБ)";
            item.display_label = lbl.str();
            app->recent_files.push_back(std::move(item));
        }
    }

    std::sort(app->recent_files.begin(), app->recent_files.end(),
              [](const RecentAudioEntry& a, const RecentAudioEntry& b) { return a.mtime > b.mtime; });
    if (app->recent_files.size() > 15) {
        app->recent_files.resize(15);
    }

    if (app->recent_files.empty()) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->recent_combo),
                                       "Недавние аудиофайлы не найдены (перетащите файл в окно)");
    } else {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->recent_combo),
                                       "Быстрый выбор недавнего аудио...");
        for (const auto& item : app->recent_files) {
            gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->recent_combo), item.display_label.c_str());
        }
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(app->recent_combo), 0);
    app->updating_recent = false;
}

// ============================================================================
// Потокобезопасные обновления UI через g_idle_add
// ============================================================================

struct LogPayload {
    AppState* app;
    std::string text;
};

gboolean idle_append_log(gpointer data) {
    std::unique_ptr<LogPayload> p(static_cast<LogPayload*>(data));
    append_log_ui(p->app, p->text);
    return G_SOURCE_REMOVE;
}

struct ProgressPayload {
    AppState* app;
    double fraction;
    std::string status;
};

gboolean idle_update_progress(gpointer data) {
    std::unique_ptr<ProgressPayload> p(static_cast<ProgressPayload*>(data));
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(p->app->progress_bar), std::clamp(p->fraction, 0.0, 1.0));
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(p->app->progress_bar), p->status.c_str());
    return G_SOURCE_REMOVE;
}

struct VariantPayload {
    AppState* app;
    TranscriptionResult item;
};

gboolean idle_add_variant(gpointer data) {
    std::unique_ptr<VariantPayload> p(static_cast<VariantPayload*>(data));
    const auto& r = p->item;

    std::ostringstream time_ss;
    time_ss << std::fixed << std::setprecision(2) << r.time_sec << " с";

    GtkTreeIter iter;
    gtk_list_store_append(p->app->table_store, &iter);
    gtk_list_store_set(
        p->app->table_store, &iter,
        COL_ID, r.id,
        COL_MODEL, r.model.c_str(),
        COL_PREP, r.preprocessing.c_str(),
        COL_TIME, time_ss.str().c_str(),
        COL_WORDS, static_cast<gint>(utf8::count_words(r.text)),
        COL_STATUS, r.ok ? "OK" : "Ошибка",
        COL_TEXT, r.text.c_str(),
        -1
    );
    return G_SOURCE_REMOVE;
}

struct FinishPayload {
    AppState* app;
    bool has_report = false;
    BenchmarkReport report;
    std::string error_msg;
    std::string qa_answer;
    int switch_tab = -1;
};

gboolean idle_finish_task(gpointer data) {
    std::unique_ptr<FinishPayload> p(static_cast<FinishPayload*>(data));
    AppState* app = p->app;

    if (!p->error_msg.empty()) {
        append_log_ui(app, "\n❌ ОШИБКА: " + p->error_msg);
        gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app->progress_bar), "Ошибка");
    } else if (!p->qa_answer.empty()) {
        append_qa_ui(app, "Ассистент:\n" + p->qa_answer);
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app->progress_bar), 1.0);
        gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app->progress_bar), "Ответ готов");
    } else if (p->has_report) {
        if (p->report.has_llm_analysis) {
            app->current_lecture_text = p->report.llm_analysis.perfect_text;
            set_text_buffer(app->summary_buf, p->report.llm_analysis.full_analysis);
            set_text_buffer(app->perfect_text_buf, p->report.llm_analysis.perfect_text);
            set_text_buffer(app->student_buf, p->report.llm_analysis.student_essentials);
        } else if (!p->report.results.empty()) {
            std::vector<std::pair<std::string, std::string>> cands;
            for (const auto& r : p->report.results) cands.emplace_back(r.model + " " + r.preprocessing, r.text);
            app->current_lecture_text = QwenLectureAnalyzer::select_canonical_transcript(cands);
            set_text_buffer(app->perfect_text_buf, app->current_lecture_text);
        }
        if (p->switch_tab >= 0) {
            gtk_notebook_set_current_page(GTK_NOTEBOOK(app->notebook), p->switch_tab);
        }
    }

    app->running.store(false);
    set_controls_busy(app, false);
    return G_SOURCE_REMOVE;
}

BenchmarkConfig read_config_from_ui(AppState* app) {
    BenchmarkConfig cfg;
    cfg.audio_path = utf8::trim(gtk_entry_get_text(GTK_ENTRY(app->audio_entry)));
    cfg.cache_dir = app->cache_dir;

    gint m_idx = gtk_combo_box_get_active(GTK_COMBO_BOX(app->model_combo));
    cfg.enable_sber_rnnt = (m_idx == 1 || m_idx == 2);
    cfg.enable_sber_ctc = (m_idx == 0 || m_idx == 2);
    cfg.enable_whisper_base = (m_idx == 2 || m_idx == 3);
    cfg.enable_whisper_ru = (m_idx == 2 || m_idx == 4);

    gint s_idx = gtk_combo_box_get_active(GTK_COMBO_BOX(app->summary_combo));
    if (s_idx == 2) {
        cfg.run_llm = false;
    } else {
        cfg.run_llm = true;
        cfg.llm_model = (s_idx == 1) ? "extractive" : "auto";
    }

    gchar* dev = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(app->device_combo));
    if (dev) {
        cfg.device = dev;
        g_free(dev);
    }
    return cfg;
}

PipelineCallbacks make_gui_callbacks(AppState* app) {
    PipelineCallbacks cb;
    cb.cancel_flag = &app->cancel_requested;
    cb.on_log = [app](const std::string& msg) {
        g_idle_add(idle_append_log, new LogPayload{app, msg});
    };
    cb.on_progress = [app](double frac, const std::string& status) {
        g_idle_add(idle_update_progress, new ProgressPayload{app, frac, status});
    };
    cb.on_variant_done = [app](const TranscriptionResult& r) {
        g_idle_add(idle_add_variant, new VariantPayload{app, r});
    };
    return cb;
}

void join_worker_if_needed(AppState* app) {
    if (app->worker.joinable()) {
        app->worker.join();
    }
}

void clear_results_ui(AppState* app) {
    set_text_buffer(app->log_buf, "");
    gtk_list_store_clear(app->table_store);
    set_text_buffer(app->summary_buf, "");
    set_text_buffer(app->perfect_text_buf, "");
    set_text_buffer(app->student_buf, "");
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app->progress_bar), 0.0);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app->progress_bar), "Запуск...");
}

void show_error_dialog(GtkWidget* parent, const std::string& msg) {
    GtkWidget* dlg = gtk_message_dialog_new(
        GTK_WINDOW(parent),
        GTK_DIALOG_DESTROY_WITH_PARENT,
        GTK_MESSAGE_ERROR,
        GTK_BUTTONS_OK,
        "%s",
        msg.c_str()
    );
    gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
}

void open_audio_picker(AppState* app, const std::string& start_dir) {
    GtkWidget* dialog = gtk_file_chooser_dialog_new(
        "Выберите аудиофайл",
        GTK_WINDOW(app->window),
        GTK_FILE_CHOOSER_ACTION_OPEN,
        "_Отмена", GTK_RESPONSE_CANCEL,
        "_Открыть", GTK_RESPONSE_ACCEPT,
        nullptr
    );

    std::error_code ec;
    if (!start_dir.empty() && fs::exists(start_dir, ec) && fs::is_directory(start_dir, ec)) {
        gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dialog), start_dir.c_str());
    }

    GtkFileFilter* filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, "Аудио и видео (*.wav, *.mp3, *.m4a, *.ogg, *.opus, *.flac, *.mp4)");
    for (const char* pat : {"*.wav", "*.mp3", "*.m4a", "*.ogg", "*.opus", "*.aac", "*.flac", "*.mp4", "*.webm"}) {
        gtk_file_filter_add_pattern(filter, pat);
    }
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), filter);

    GtkFileFilter* all_filter = gtk_file_filter_new();
    gtk_file_filter_set_name(all_filter, "Все файлы");
    gtk_file_filter_add_pattern(all_filter, "*");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), all_filter);

    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        gchar* filename = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        if (filename) {
            gtk_entry_set_text(GTK_ENTRY(app->audio_entry), filename);
            append_log_ui(app, std::string("[Импорт] ") + filename);
            g_free(filename);
        }
    }
    gtk_widget_destroy(dialog);
}

// ============================================================================
// Обработчики
// ============================================================================

void on_choose_audio_clicked(GtkButton*, gpointer user_data) {
    auto* app = static_cast<AppState*>(user_data);
    open_audio_picker(app, default_downloads_dir());
}

void on_paste_clipboard_clicked(GtkButton*, gpointer user_data) {
    auto* app = static_cast<AppState*>(user_data);
    GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gchar* txt = gtk_clipboard_wait_for_text(cb);
    if (txt) {
        std::string s = utf8::trim(txt);
        g_free(txt);
        if (!s.empty() && (s.front() == '"' || s.front() == '\'')) s.erase(s.begin());
        if (!s.empty() && (s.back() == '"' || s.back() == '\'')) s.pop_back();
        gtk_entry_set_text(GTK_ENTRY(app->audio_entry), s.c_str());
        append_log_ui(app, "[Из буфера] " + s);
    } else {
        show_error_dialog(app->window, "Буфер обмена пуст.");
    }
}

void on_recent_changed(GtkComboBox* combo, gpointer user_data) {
    auto* app = static_cast<AppState*>(user_data);
    if (app->updating_recent) return;
    gint idx = gtk_combo_box_get_active(combo);
    if (idx > 0 && static_cast<size_t>(idx - 1) < app->recent_files.size()) {
        const auto& path = app->recent_files[static_cast<size_t>(idx - 1)].full_path;
        gtk_entry_set_text(GTK_ENTRY(app->audio_entry), path.c_str());
        append_log_ui(app, "[Недавний файл] " + path);
    }
}

void on_refresh_recent_clicked(GtkButton*, gpointer user_data) {
    refresh_recent_audio_list(static_cast<AppState*>(user_data));
}

void on_drag_data_received(
    GtkWidget*, GdkDragContext* ctx, gint, gint,
    GtkSelectionData* sel_data, guint, guint time, gpointer user_data
) {
    auto* app = static_cast<AppState*>(user_data);
    gchar** uris = gtk_selection_data_get_uris(sel_data);
    bool success = false;
    if (uris && uris[0]) {
        gchar* path = g_filename_from_uri(uris[0], nullptr, nullptr);
        if (path) {
            gtk_entry_set_text(GTK_ENTRY(app->audio_entry), path);
            append_log_ui(app, std::string("[Drag & Drop] ") + path);
            g_free(path);
            success = true;
        }
        g_strfreev(uris);
    }
    gtk_drag_finish(ctx, success ? TRUE : FALSE, FALSE, time);
}

void on_choose_cache_clicked(GtkButton*, gpointer user_data) {
    auto* app = static_cast<AppState*>(user_data);
    GtkWidget* dialog = gtk_file_chooser_dialog_new(
        "Выберите папку с моделями (models_cache)",
        GTK_WINDOW(app->window),
        GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER,
        "_Отмена", GTK_RESPONSE_CANCEL,
        "_Выбрать", GTK_RESPONSE_ACCEPT,
        nullptr
    );
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        gchar* folder = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        if (folder) {
            app->cache_dir = folder;
            append_log_ui(app, "[Папка моделей] " + app->cache_dir);
            g_free(folder);
        }
    }
    gtk_widget_destroy(dialog);
}

void on_preprocess_clicked(GtkButton*, gpointer user_data) {
    auto* app = static_cast<AppState*>(user_data);
    if (app->running.load()) return;

    BenchmarkConfig cfg = read_config_from_ui(app);
    if (cfg.audio_path.empty() || !fs::exists(cfg.audio_path)) {
        show_error_dialog(app->window, "Выберите существующий аудиофайл.");
        return;
    }

    join_worker_if_needed(app);
    clear_results_ui(app);
    app->cancel_requested.store(false);
    app->running.store(true);
    set_controls_busy(app, true);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(app->notebook), 4); // Лог

    app->worker = std::thread([app, cfg]() {
        auto cb = make_gui_callbacks(app);
        auto* fin = new FinishPayload{app, false, {}, "", "", -1};
        try {
            auto variants = run_audio_preprocessing_only(cfg, cb);
            cb.log("\nГотовые WAV-файлы:");
            for (const auto& v : variants) {
                cb.log("  • " + v.label + " -> " + v.file_path);
            }
        } catch (const std::exception& e) {
            fin->error_msg = e.what();
        }
        g_idle_add(idle_finish_task, fin);
    });
}

void on_run_clicked(GtkButton*, gpointer user_data) {
    auto* app = static_cast<AppState*>(user_data);
    if (app->running.load()) return;

    BenchmarkConfig cfg = read_config_from_ui(app);
    if (cfg.audio_path.empty() || !fs::exists(cfg.audio_path)) {
        show_error_dialog(app->window, "Выберите существующий аудиофайл.");
        return;
    }

    join_worker_if_needed(app);
    clear_results_ui(app);
    app->cancel_requested.store(false);
    app->running.store(true);
    set_controls_busy(app, true);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(app->notebook), 4); // Лог

    app->worker = std::thread([app, cfg]() {
        auto cb = make_gui_callbacks(app);
        auto* fin = new FinishPayload{app, false, {}, "", "", 0}; // После завершения открыть «Саммари и план»
        try {
            fin->report = run_full_benchmark(cfg, cb);
            fin->has_report = true;
        } catch (const std::exception& e) {
            fin->error_msg = e.what();
        }
        g_idle_add(idle_finish_task, fin);
    });
}

void on_summarize_txt_clicked(GtkButton*, gpointer user_data) {
    auto* app = static_cast<AppState*>(user_data);
    if (app->running.load()) return;

    GtkWidget* dialog = gtk_file_chooser_dialog_new(
        "Выберите TXT или JSON файл для саммари",
        GTK_WINDOW(app->window),
        GTK_FILE_CHOOSER_ACTION_OPEN,
        "_Отмена", GTK_RESPONSE_CANCEL,
        "_Открыть", GTK_RESPONSE_ACCEPT,
        nullptr
    );
    std::string dl = default_downloads_dir();
    if (fs::exists(dl)) {
        gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dialog), dl.c_str());
    }

    GtkFileFilter* filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, "Текст и отчеты (*.txt, *.json, *.md)");
    gtk_file_filter_add_pattern(filter, "*.txt");
    gtk_file_filter_add_pattern(filter, "*.json");
    gtk_file_filter_add_pattern(filter, "*.md");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), filter);

    std::string file_path;
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        gchar* filename = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        if (filename) {
            file_path = filename;
            g_free(filename);
        }
    }
    gtk_widget_destroy(dialog);
    if (file_path.empty()) return;

    BenchmarkConfig cfg = read_config_from_ui(app);
    join_worker_if_needed(app);
    clear_results_ui(app);
    app->cancel_requested.store(false);
    app->running.store(true);
    set_controls_busy(app, true);

    app->worker = std::thread([app, cfg, file_path]() {
        auto cb = make_gui_callbacks(app);
        auto* fin = new FinishPayload{app, false, {}, "", "", 0};
        try {
            if (utf8::to_lower(fs::path(file_path).extension().string()) == ".json") {
                fin->report = process_existing_report(file_path, cfg, cb);
                fin->has_report = true;
            } else {
                cb.progress(0.2, "Чтение файла...");
                std::ifstream in(file_path);
                if (!in) throw std::runtime_error("Не удалось открыть файл: " + file_path);
                std::ostringstream ss;
                ss << in.rdbuf();

                cb.progress(0.5, "Создание саммари и плана...");
                QwenLectureAnalyzer analyzer(cfg);
                fin->report.llm_analysis = analyzer.process_all({{"TXT", ss.str()}}, &cb);
                fin->report.has_llm_analysis = true;
                fin->has_report = true;
                analyzer.unload(&cb);
                cb.progress(1.0, "Готово!");
            }
        } catch (const std::exception& e) {
            fin->error_msg = e.what();
        }
        g_idle_add(idle_finish_task, fin);
    });
}

void on_download_model_clicked(GtkButton*, gpointer user_data) {
    auto* app = static_cast<AppState*>(user_data);
    if (app->running.load()) return;

    GtkWidget* dialog = gtk_dialog_new_with_buttons(
        "Скачать модель в models_cache",
        GTK_WINDOW(app->window),
        static_cast<GtkDialogFlags>(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
        "_Отмена", GTK_RESPONSE_CANCEL,
        "_Скачать", GTK_RESPONSE_ACCEPT,
        nullptr
    );
    gtk_window_set_default_size(GTK_WINDOW(dialog), 520, 140);

    GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(content), 12);

    GtkWidget* lbl = gtk_label_new("Выберите модель для скачивания с Hugging Face:");
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(content), lbl, FALSE, FALSE, 4);

    GtkWidget* combo = gtk_combo_box_text_new();
    const auto& catalog = get_model_catalog();
    for (const auto& m : catalog) {
        std::string status = is_model_downloaded(m.id, app->cache_dir) ? "[✓ Скачана] " : "";
        std::string item = status + m.display_name;
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), item.c_str());
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0);
    gtk_box_pack_start(GTK_BOX(content), combo, FALSE, FALSE, 6);
    gtk_widget_show_all(dialog);

    std::string chosen_id;
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        gint idx = gtk_combo_box_get_active(GTK_COMBO_BOX(combo));
        if (idx >= 0 && static_cast<size_t>(idx) < catalog.size()) {
            chosen_id = catalog[static_cast<size_t>(idx)].id;
        }
    }
    gtk_widget_destroy(dialog);

    if (chosen_id.empty()) return;

    std::string cache_dir = app->cache_dir;
    join_worker_if_needed(app);
    app->cancel_requested.store(false);
    app->running.store(true);
    set_controls_busy(app, true);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(app->notebook), 4); // Лог

    app->worker = std::thread([app, chosen_id, cache_dir]() {
        auto cb = make_gui_callbacks(app);
        auto* fin = new FinishPayload{app, false, {}, "", "", -1};
        std::string err;
        if (!download_model(chosen_id, cache_dir, cb, err)) {
            fin->error_msg = err;
        }
        g_idle_add(idle_finish_task, fin);
    });
}

void on_ask_question_triggered(GtkWidget*, gpointer user_data) {
    auto* app = static_cast<AppState*>(user_data);
    if (app->running.load()) return;

    std::string question = utf8::trim(gtk_entry_get_text(GTK_ENTRY(app->qa_entry)));
    if (question.empty()) return;

    if (app->current_lecture_text.empty()) {
        show_error_dialog(app->window, "Сначала распознайте аудио или откройте TXT/JSON файл, чтобы задать вопрос по тексту.");
        return;
    }

    gtk_entry_set_text(GTK_ENTRY(app->qa_entry), "");
    append_qa_ui(app, "Вы: " + question);

    BenchmarkConfig cfg = read_config_from_ui(app);
    std::string lecture = app->current_lecture_text;

    join_worker_if_needed(app);
    app->cancel_requested.store(false);
    app->running.store(true);
    set_controls_busy(app, true);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app->progress_bar), 0.35);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app->progress_bar), "Поиск ответа по лекции...");

    app->worker = std::thread([app, cfg, lecture, question]() {
        auto cb = make_gui_callbacks(app);
        auto* fin = new FinishPayload{app, false, {}, "", "", -1};
        try {
            QwenLectureAnalyzer analyzer(cfg);
            fin->qa_answer = analyzer.answer_question(lecture, question, &cb);
            analyzer.unload(&cb);
        } catch (const std::exception& e) {
            fin->error_msg = e.what();
        }
        g_idle_add(idle_finish_task, fin);
    });
}

void on_stop_clicked(GtkButton*, gpointer user_data) {
    auto* app = static_cast<AppState*>(user_data);
    app->cancel_requested.store(true);
    append_log_ui(app, "\n[Остановка] Отмена текущей операции...");
}

void on_table_selection_changed(GtkTreeSelection* selection, gpointer user_data) {
    auto* app = static_cast<AppState*>(user_data);
    GtkTreeModel* model = nullptr;
    GtkTreeIter iter;
    if (gtk_tree_selection_get_selected(selection, &model, &iter)) {
        gchar* text = nullptr;
        gtk_tree_model_get(model, &iter, COL_TEXT, &text, -1);
        if (text) {
            set_text_buffer(app->perfect_text_buf, text);
            g_free(text);
        }
    }
}

GtkWidget* make_scrolled_textview(GtkTextBuffer** out_buf, GtkWidget** out_view, bool monospace) {
    GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);

    GtkWidget* tv = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(tv), 10);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(tv), 10);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(tv), 8);
    if (monospace) {
        gtk_text_view_set_monospace(GTK_TEXT_VIEW(tv), TRUE);
    }

    gtk_container_add(GTK_CONTAINER(scroll), tv);
    if (out_buf) *out_buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv));
    if (out_view) *out_view = tv;
    return scroll;
}

void apply_clean_css() {
    const char* css = R"(
        window {
            font-family: "Segoe UI", "Noto Sans", sans-serif;
            font-size: 13px;
        }
        button {
            min-height: 36px;
            padding: 4px 12px;
            border-radius: 7px;
        }
        button.primary-cta {
            background-image: none;
            background-color: #2563eb;
            color: #ffffff;
            font-weight: bold;
        }
        button.primary-cta:hover {
            background-color: #1d4ed8;
        }
        button.danger-cta {
            background-image: none;
            background-color: #dc2626;
            color: #ffffff;
        }
        entry, combobox button {
            min-height: 36px;
            border-radius: 6px;
        }
        notebook tab {
            min-height: 34px;
            padding: 5px 12px;
        }
        progressbar trough, progressbar progress {
            min-height: 18px;
            border-radius: 8px;
        }
    )";

    GtkCssProvider* provider = gtk_css_provider_new();
    gtk_css_provider_load_from_data(provider, css, -1, nullptr);
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );
    g_object_unref(provider);
}

} // namespace

int run_gui(int argc, char** argv, const BenchmarkConfig& initial_cfg) {
    if (!gtk_init_check(&argc, &argv)) {
        return 1;
    }

    apply_clean_css();
    auto app = std::make_unique<AppState>();
    app->cache_dir = initial_cfg.cache_dir;

    app->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(app->window), "STT Benchmark C++");
    gtk_window_set_default_size(GTK_WINDOW(app->window), 900, 620);
    gtk_container_set_border_width(GTK_CONTAINER(app->window), 12);

    // Drag & Drop аудиофайлов в окно (Windows + Linux)
    static GtkTargetEntry drop_targets[] = {
        {const_cast<gchar*>("text/uri-list"), 0, 0}
    };
    gtk_drag_dest_set(app->window, GTK_DEST_DEFAULT_ALL, drop_targets, 1, GDK_ACTION_COPY);
    g_signal_connect(app->window, "drag-data-received", G_CALLBACK(on_drag_data_received), app.get());

    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_add(GTK_CONTAINER(app->window), root);

    // 1. Выбор аудиофайла
    GtkWidget* file_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(root), file_row, FALSE, FALSE, 0);

    app->audio_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->audio_entry), "Перетащите аудиофайл сюда или нажмите «Выбрать...»");
    if (!initial_cfg.audio_path.empty()) {
        gtk_entry_set_text(GTK_ENTRY(app->audio_entry), initial_cfg.audio_path.c_str());
    }
    gtk_box_pack_start(GTK_BOX(file_row), app->audio_entry, TRUE, TRUE, 0);

    GtkWidget* btn_browse = gtk_button_new_with_label("Выбрать...");
    g_signal_connect(btn_browse, "clicked", G_CALLBACK(on_choose_audio_clicked), app.get());
    gtk_box_pack_start(GTK_BOX(file_row), btn_browse, FALSE, FALSE, 0);

    GtkWidget* btn_paste = gtk_button_new_with_label("Из буфера");
    g_signal_connect(btn_paste, "clicked", G_CALLBACK(on_paste_clipboard_clicked), app.get());
    gtk_box_pack_start(GTK_BOX(file_row), btn_paste, FALSE, FALSE, 0);

    // Недавние аудиофайлы
    GtkWidget* recent_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(root), recent_row, FALSE, FALSE, 0);

    app->recent_combo = gtk_combo_box_text_new();
    g_signal_connect(app->recent_combo, "changed", G_CALLBACK(on_recent_changed), app.get());
    gtk_box_pack_start(GTK_BOX(recent_row), app->recent_combo, TRUE, TRUE, 0);

    GtkWidget* btn_refresh = gtk_button_new_with_label("↻");
    gtk_widget_set_tooltip_text(btn_refresh, "Обновить список недавних файлов");
    g_signal_connect(btn_refresh, "clicked", G_CALLBACK(on_refresh_recent_clicked), app.get());
    gtk_box_pack_start(GTK_BOX(recent_row), btn_refresh, FALSE, FALSE, 0);

    // 2. Одна компактная строка настроек
    GtkWidget* opts_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(root), opts_row, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(opts_row), gtk_label_new("Модель:"), FALSE, FALSE, 0);
    app->model_combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->model_combo), "Сбер GigaAM-v3 CTC (быстрая)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->model_combo), "Сбер GigaAM-v3 RNNT");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->model_combo), "Все 4 модели (бенчмарк)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->model_combo), "OpenAI Whisper Large v3");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->model_combo), "Whisper Large v3 Russian");
    gtk_combo_box_set_active(GTK_COMBO_BOX(app->model_combo), 0);
    gtk_box_pack_start(GTK_BOX(opts_row), app->model_combo, TRUE, TRUE, 0);

    gtk_box_pack_start(GTK_BOX(opts_row), gtk_label_new("Саммари:"), FALSE, FALSE, 0);
    app->summary_combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->summary_combo), "Авто (LLM / C++)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->summary_combo), "Быстрое C++");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->summary_combo), "Выкл");
    gtk_combo_box_set_active(GTK_COMBO_BOX(app->summary_combo), 0);
    gtk_box_pack_start(GTK_BOX(opts_row), app->summary_combo, FALSE, FALSE, 0);

    app->device_combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->device_combo), "cpu");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->device_combo), "cuda");
    gtk_combo_box_set_active(GTK_COMBO_BOX(app->device_combo), initial_cfg.device == "cuda" ? 1 : 0);
    gtk_box_pack_start(GTK_BOX(opts_row), app->device_combo, FALSE, FALSE, 0);

    GtkWidget* btn_cache = gtk_button_new_with_label("Папка моделей...");
    g_signal_connect(btn_cache, "clicked", G_CALLBACK(on_choose_cache_clicked), app.get());
    gtk_box_pack_start(GTK_BOX(opts_row), btn_cache, FALSE, FALSE, 0);

    // 3. Кнопки действий
    GtkWidget* act_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(root), act_row, FALSE, FALSE, 0);

    app->btn_run = gtk_button_new_with_label("▶ Запустить");
    gtk_style_context_add_class(gtk_widget_get_style_context(app->btn_run), "primary-cta");
    app->btn_summarize_txt = gtk_button_new_with_label("Саммари TXT / JSON");
    app->btn_preprocess = gtk_button_new_with_label("Только 4 WAV");
    app->btn_download = gtk_button_new_with_label("⬇ Скачать модель");
    app->btn_stop = gtk_button_new_with_label("■ Стоп");
    gtk_style_context_add_class(gtk_widget_get_style_context(app->btn_stop), "danger-cta");
    gtk_widget_set_sensitive(app->btn_stop, FALSE);

    g_signal_connect(app->btn_run, "clicked", G_CALLBACK(on_run_clicked), app.get());
    g_signal_connect(app->btn_summarize_txt, "clicked", G_CALLBACK(on_summarize_txt_clicked), app.get());
    g_signal_connect(app->btn_preprocess, "clicked", G_CALLBACK(on_preprocess_clicked), app.get());
    g_signal_connect(app->btn_download, "clicked", G_CALLBACK(on_download_model_clicked), app.get());
    g_signal_connect(app->btn_stop, "clicked", G_CALLBACK(on_stop_clicked), app.get());

    gtk_box_pack_start(GTK_BOX(act_row), app->btn_run, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(act_row), app->btn_summarize_txt, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(act_row), app->btn_preprocess, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(act_row), app->btn_download, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(act_row), app->btn_stop, FALSE, FALSE, 0);

    // 4. Прогресс-бар
    app->progress_bar = gtk_progress_bar_new();
    gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(app->progress_bar), TRUE);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app->progress_bar), "Готов к работе");
    gtk_box_pack_start(GTK_BOX(root), app->progress_bar, FALSE, FALSE, 0);

    // 5. 4 чистые вкладки результатов
    app->notebook = gtk_notebook_new();
    gtk_box_pack_start(GTK_BOX(root), app->notebook, TRUE, TRUE, 0);

    GtkWidget* summary_tab = make_scrolled_textview(&app->summary_buf, nullptr, false);
    gtk_notebook_append_page(GTK_NOTEBOOK(app->notebook), summary_tab, gtk_label_new("Саммари и план"));

    GtkWidget* paned = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    gtk_paned_set_position(GTK_PANED(paned), 170);

    app->table_store = gtk_list_store_new(
        NUM_COLS, G_TYPE_INT, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT, G_TYPE_STRING, G_TYPE_STRING
    );
    app->tree_view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(app->table_store));

    auto add_col = [&](const char* title, int col_id, bool expand) {
        GtkCellRenderer* r = gtk_cell_renderer_text_new();
        g_object_set(r, "ypad", 4, nullptr);
        GtkTreeViewColumn* col = gtk_tree_view_column_new_with_attributes(title, r, "text", col_id, nullptr);
        gtk_tree_view_column_set_resizable(col, TRUE);
        gtk_tree_view_column_set_expand(col, expand);
        gtk_tree_view_append_column(GTK_TREE_VIEW(app->tree_view), col);
    };
    add_col("№", COL_ID, false);
    add_col("Модель", COL_MODEL, true);
    add_col("Предобработка", COL_PREP, true);
    add_col("Время", COL_TIME, false);
    add_col("Слов", COL_WORDS, false);
    add_col("Статус", COL_STATUS, false);

    GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(app->tree_view));
    g_signal_connect(sel, "changed", G_CALLBACK(on_table_selection_changed), app.get());

    GtkWidget* table_scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_container_add(GTK_CONTAINER(table_scroll), app->tree_view);
    gtk_paned_add1(GTK_PANED(paned), table_scroll);

    GtkWidget* text_view = make_scrolled_textview(&app->perfect_text_buf, nullptr, false);
    gtk_paned_add2(GTK_PANED(paned), text_view);
    gtk_notebook_append_page(GTK_NOTEBOOK(app->notebook), paned, gtk_label_new("Текст и варианты"));

    GtkWidget* student_tab = make_scrolled_textview(&app->student_buf, nullptr, false);
    gtk_notebook_append_page(GTK_NOTEBOOK(app->notebook), student_tab, gtk_label_new("Важно студенту"));

    // Вкладка «Вопросы по лекции» (Q&A)
    GtkWidget* qa_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(qa_vbox), 6);
    GtkWidget* qa_scroll = make_scrolled_textview(&app->qa_buf, &app->qa_view, false);
    gtk_box_pack_start(GTK_BOX(qa_vbox), qa_scroll, TRUE, TRUE, 0);

    GtkWidget* qa_input_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    app->qa_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->qa_entry), "Задайте вопрос по распознанной лекции (Enter)...");
    g_signal_connect(app->qa_entry, "activate", G_CALLBACK(on_ask_question_triggered), app.get());
    app->btn_ask = gtk_button_new_with_label("Спросить");
    gtk_style_context_add_class(gtk_widget_get_style_context(app->btn_ask), "primary-cta");
    g_signal_connect(app->btn_ask, "clicked", G_CALLBACK(on_ask_question_triggered), app.get());
    gtk_box_pack_start(GTK_BOX(qa_input_row), app->qa_entry, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(qa_input_row), app->btn_ask, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(qa_vbox), qa_input_row, FALSE, FALSE, 0);
    gtk_notebook_append_page(GTK_NOTEBOOK(app->notebook), qa_vbox, gtk_label_new("Вопросы по лекции"));

    GtkWidget* log_tab = make_scrolled_textview(&app->log_buf, &app->log_view, true);
    gtk_notebook_append_page(GTK_NOTEBOOK(app->notebook), log_tab, gtk_label_new("Лог"));

    g_signal_connect(app->window, "destroy", G_CALLBACK(gtk_main_quit), nullptr);

    refresh_recent_audio_list(app.get());
    gtk_widget_show_all(app->window);
    gtk_main();

    app->cancel_requested.store(true);
    join_worker_if_needed(app.get());
    return 0;
}

} // namespace stt
