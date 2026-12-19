#ifdef _WIN32

#include "gui.hpp"

#include "lecture_analyzer.hpp"
#include "model_downloader.hpp"
#include "pipeline.hpp"
#include "utf8_utils.hpp"

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace stt {

namespace {

constexpr UINT WM_APP_LOG = WM_APP + 1;
constexpr UINT WM_APP_PROGRESS = WM_APP + 2;
constexpr UINT WM_APP_FINISH = WM_APP + 3;

enum ControlId {
    ID_AUDIO_EDIT = 101,
    ID_BTN_BROWSE,
    ID_BTN_PASTE,
    ID_RECENT_COMBO,
    ID_BTN_REFRESH,
    ID_MODEL_COMBO,
    ID_SUMMARY_COMBO,
    ID_DEVICE_COMBO,
    ID_BTN_CACHE,
    ID_BTN_RUN,
    ID_BTN_SUMMARIZE,
    ID_BTN_PREPROCESS,
    ID_BTN_DOWNLOAD,
    ID_BTN_STOP,
    ID_PROGRESS,
    ID_TABS,
    ID_TAB_EDIT_0,
    ID_TAB_EDIT_1,
    ID_TAB_EDIT_2,
    ID_TAB_EDIT_3,
    ID_TAB_EDIT_4,
    ID_QA_INPUT,
    ID_BTN_ASK,
    ID_DL_MENU_BASE = 200
};

std::wstring u8_to_w(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string w_to_u8(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

// Win32 EDIT требует \r\n для корректных переносов строк
std::wstring to_crlf_w(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 64);
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\n' && (i == 0 || s[i - 1] != '\r')) {
            out.push_back('\r');
        }
        out.push_back(s[i]);
    }
    return u8_to_w(out);
}

std::string get_window_text_u8(HWND h) {
    int len = GetWindowTextLengthW(h);
    if (len <= 0) return "";
    std::wstring buf(static_cast<size_t>(len + 1), L'\0');
    GetWindowTextW(h, buf.data(), len + 1);
    buf.resize(static_cast<size_t>(len));
    return w_to_u8(buf);
}

void set_edit_text(HWND h, const std::string& text) {
    std::wstring w = to_crlf_w(text);
    SetWindowTextW(h, w.c_str());
}

void append_edit_text(HWND h, const std::string& line) {
    std::wstring w = to_crlf_w(line + "\n");
    int len = GetWindowTextLengthW(h);
    SendMessageW(h, EM_SETSEL, static_cast<WPARAM>(len), static_cast<LPARAM>(len));
    SendMessageW(h, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(w.c_str()));
}

bool is_audio_extension(const fs::path& p) {
    std::string ext = utf8::to_lower(p.extension().string());
    static const std::vector<std::string> exts = {
        ".wav", ".mp3", ".m4a", ".ogg", ".opus", ".aac", ".flac", ".mp4", ".amr", ".3gp", ".webm", ".wma"
    };
    return std::find(exts.begin(), exts.end(), ext) != exts.end();
}

struct RecentEntry {
    std::string path;
    std::string label;
    fs::file_time_type mtime;
};

struct ProgressMsg {
    double fraction;
    std::string status;
};

struct FinishMsg {
    bool has_report = false;
    BenchmarkReport report;
    std::string error_msg;
    std::string qa_answer;
    int switch_tab = -1;
};

struct WinApp {
    HWND hwnd = nullptr;
    HFONT font = nullptr;
    HFONT mono_font = nullptr;

    HWND audio_edit = nullptr;
    HWND btn_browse = nullptr;
    HWND btn_paste = nullptr;
    HWND recent_combo = nullptr;
    HWND btn_refresh = nullptr;

    HWND lbl_model = nullptr;
    HWND model_combo = nullptr;
    HWND lbl_summary = nullptr;
    HWND summary_combo = nullptr;
    HWND device_combo = nullptr;
    HWND btn_cache = nullptr;

    HWND btn_run = nullptr;
    HWND btn_summarize = nullptr;
    HWND btn_preprocess = nullptr;
    HWND btn_download = nullptr;
    HWND btn_stop = nullptr;

    HWND progress = nullptr;
    HWND status_lbl = nullptr;
    HWND tabs = nullptr;
    // 0: Саммари, 1: Текст, 2: Студенту, 3: Вопросы по лекции, 4: Лог
    HWND tab_edits[5] = {nullptr, nullptr, nullptr, nullptr, nullptr};
    HWND qa_input = nullptr;
    HWND btn_ask = nullptr;

    std::string cache_dir = "models_cache";
    std::string current_lecture_text;
    std::vector<RecentEntry> recent_files;
    std::atomic<bool> running{false};
    std::atomic<bool> cancel_requested{false};
    std::thread worker;
};

void set_busy(WinApp* app, bool busy) {
    EnableWindow(app->btn_run, !busy);
    EnableWindow(app->btn_summarize, !busy);
    EnableWindow(app->btn_preprocess, !busy);
    EnableWindow(app->btn_download, !busy);
    EnableWindow(app->btn_ask, !busy);
    EnableWindow(app->btn_stop, busy);
}

void join_worker(WinApp* app) {
    if (app->worker.joinable()) {
        app->worker.join();
    }
}

void switch_tab(WinApp* app, int idx) {
    if (idx < 0 || idx > 4) return;
    TabCtrl_SetCurSel(app->tabs, idx);
    for (int i = 0; i < 5; ++i) {
        ShowWindow(app->tab_edits[i], (i == idx) ? SW_SHOW : SW_HIDE);
    }
    bool show_qa = (idx == 3);
    ShowWindow(app->qa_input, show_qa ? SW_SHOW : SW_HIDE);
    ShowWindow(app->btn_ask, show_qa ? SW_SHOW : SW_HIDE);
}

void clear_outputs(WinApp* app) {
    for (int i = 0; i < 5; ++i) {
        SetWindowTextW(app->tab_edits[i], L"");
    }
    SendMessageW(app->progress, PBM_SETPOS, 0, 0);
    SetWindowTextW(app->status_lbl, L"Запуск...");
}

void refresh_recent(WinApp* app) {
    app->recent_files.clear();
    SendMessageW(app->recent_combo, CB_RESETCONTENT, 0, 0);

    const char* up = std::getenv("USERPROFILE");
    std::vector<std::pair<fs::path, std::string>> dirs;
    if (up) {
        fs::path base(up);
        dirs.push_back({base / "Downloads", "Загрузки"});
        dirs.push_back({base / "Downloads" / "Telegram Desktop", "Telegram"});
        dirs.push_back({base / "Music", "Музыка"});
        dirs.push_back({base / "Desktop", "Рабочий стол"});
    }

    for (const auto& [dir, tag] : dirs) {
        std::error_code ec;
        if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (ec) break;
            if (!entry.is_regular_file(ec)) continue;
            if (!is_audio_extension(entry.path())) continue;

            RecentEntry item;
            item.path = entry.path().string();
            item.mtime = entry.last_write_time(ec);
            double mb = static_cast<double>(entry.file_size(ec)) / (1024.0 * 1024.0);
            std::ostringstream lbl;
            lbl << "[" << tag << "] " << entry.path().filename().string()
                << " (" << std::fixed << std::setprecision(1) << mb << " МБ)";
            item.label = lbl.str();
            app->recent_files.push_back(std::move(item));
        }
    }

    std::sort(app->recent_files.begin(), app->recent_files.end(),
              [](const RecentEntry& a, const RecentEntry& b) { return a.mtime > b.mtime; });
    if (app->recent_files.size() > 15) {
        app->recent_files.resize(15);
    }

    if (app->recent_files.empty()) {
        std::wstring empty_msg = u8_to_w("Недавние аудиофайлы не найдены (перетащите файл в окно)");
        SendMessageW(app->recent_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(empty_msg.c_str()));
    } else {
        std::wstring hdr = u8_to_w("Быстрый выбор недавнего аудио...");
        SendMessageW(app->recent_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(hdr.c_str()));
        for (const auto& r : app->recent_files) {
            std::wstring wl = u8_to_w(r.label);
            SendMessageW(app->recent_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wl.c_str()));
        }
    }
    SendMessageW(app->recent_combo, CB_SETCURSEL, 0, 0);
}

BenchmarkConfig read_cfg(WinApp* app) {
    BenchmarkConfig cfg;
    cfg.audio_path = utf8::trim(get_window_text_u8(app->audio_edit));
    cfg.cache_dir = app->cache_dir;

    LRESULT m_idx = SendMessageW(app->model_combo, CB_GETCURSEL, 0, 0);
    cfg.enable_sber_rnnt = (m_idx == 1 || m_idx == 2);
    cfg.enable_sber_ctc = (m_idx == 0 || m_idx == 2);
    cfg.enable_whisper_base = (m_idx == 2 || m_idx == 3);
    cfg.enable_whisper_ru = (m_idx == 2 || m_idx == 4);

    LRESULT s_idx = SendMessageW(app->summary_combo, CB_GETCURSEL, 0, 0);
    if (s_idx == 2) {
        cfg.run_llm = false;
    } else {
        cfg.run_llm = true;
        cfg.llm_model = (s_idx == 1) ? "extractive" : "auto";
    }

    LRESULT d_idx = SendMessageW(app->device_combo, CB_GETCURSEL, 0, 0);
    cfg.device = (d_idx == 1) ? "cuda" : "cpu";
    return cfg;
}

PipelineCallbacks make_callbacks(WinApp* app) {
    PipelineCallbacks cb;
    cb.cancel_flag = &app->cancel_requested;
    HWND target = app->hwnd;
    cb.on_log = [target](const std::string& msg) {
        PostMessageW(target, WM_APP_LOG, 0, reinterpret_cast<LPARAM>(new std::string(msg)));
    };
    cb.on_progress = [target](double frac, const std::string& status) {
        PostMessageW(target, WM_APP_PROGRESS, 0, reinterpret_cast<LPARAM>(new ProgressMsg{frac, status}));
    };
    return cb;
}

std::string open_file_dialog(HWND owner, const wchar_t* filter, const wchar_t* title) {
    wchar_t file_buf[4096] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = 4096;
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        return w_to_u8(file_buf);
    }
    return "";
}

std::string browse_folder_dialog(HWND owner, const wchar_t* title) {
    BROWSEINFOW bi{};
    bi.hwndOwner = owner;
    bi.lpszTitle = title;
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return "";
    wchar_t path_buf[MAX_PATH] = {};
    std::string out;
    if (SHGetPathFromIDListW(pidl, path_buf)) {
        out = w_to_u8(path_buf);
    }
    CoTaskMemFree(pidl);
    return out;
}

void layout_controls(WinApp* app, int w, int h) {
    const int pad = 12;
    const int gap = 8;
    int y = pad;
    const int row_h = 30;
    const int inner_w = std::max(400, w - 2 * pad);

    // Строка 1: путь к аудио + Выбрать + Из буфера
    int btn_w = 105;
    int edit_w = inner_w - 2 * btn_w - 2 * gap;
    MoveWindow(app->audio_edit, pad, y, edit_w, row_h, TRUE);
    MoveWindow(app->btn_browse, pad + edit_w + gap, y, btn_w, row_h, TRUE);
    MoveWindow(app->btn_paste, pad + edit_w + btn_w + 2 * gap, y, btn_w, row_h, TRUE);
    y += row_h + gap;

    // Строка 2: Недавние аудиофайлы + ↻
    int ref_w = 36;
    MoveWindow(app->recent_combo, pad, y, inner_w - ref_w - gap, 240, TRUE);
    MoveWindow(app->btn_refresh, pad + inner_w - ref_w, y, ref_w, row_h, TRUE);
    y += row_h + gap;

    // Строка 3: Модель, Саммари, Устройство, Папка моделей
    int x = pad;
    MoveWindow(app->lbl_model, x, y + 6, 56, 22, TRUE);
    x += 58;
    int model_w = std::max(180, inner_w - 58 - 68 - 135 - 70 - 130 - 4 * gap);
    MoveWindow(app->model_combo, x, y, model_w, 200, TRUE);
    x += model_w + gap;

    MoveWindow(app->lbl_summary, x, y + 6, 66, 22, TRUE);
    x += 68;
    MoveWindow(app->summary_combo, x, y, 135, 160, TRUE);
    x += 135 + gap;

    MoveWindow(app->device_combo, x, y, 70, 120, TRUE);
    x += 70 + gap;

    MoveWindow(app->btn_cache, x, y, 130, row_h, TRUE);
    y += row_h + gap + 2;

    // Строка 4: Кнопки действий
    int stop_w = 84;
    int dl_w = 140;
    int aux_w = 145;
    int wav_w = 112;
    int run_w = std::max(130, inner_w - aux_w - wav_w - dl_w - stop_w - 4 * gap);
    MoveWindow(app->btn_run, pad, y, run_w, 36, TRUE);
    MoveWindow(app->btn_summarize, pad + run_w + gap, y, aux_w, 36, TRUE);
    MoveWindow(app->btn_preprocess, pad + run_w + aux_w + 2 * gap, y, wav_w, 36, TRUE);
    MoveWindow(app->btn_download, pad + run_w + aux_w + wav_w + 3 * gap, y, dl_w, 36, TRUE);
    MoveWindow(app->btn_stop, pad + inner_w - stop_w, y, stop_w, 36, TRUE);
    y += 36 + gap;

    // Строка 5: Прогресс-бар + статус
    int prog_w = inner_w * 55 / 100;
    MoveWindow(app->progress, pad, y, prog_w, 20, TRUE);
    MoveWindow(app->status_lbl, pad + prog_w + gap, y + 1, inner_w - prog_w - gap, 20, TRUE);
    y += 22 + gap;

    // Строка 6: Вкладки результатов
    int tab_h = std::max(180, h - y - pad);
    MoveWindow(app->tabs, pad, y, inner_w, tab_h, TRUE);

    RECT rc = {pad, y, pad + inner_w, y + tab_h};
    TabCtrl_AdjustRect(app->tabs, FALSE, &rc);
    int content_w = std::max(100, static_cast<int>(rc.right - rc.left - 8));
    int content_h = std::max(80, static_cast<int>(rc.bottom - rc.top - 8));
    for (int i = 0; i < 5; ++i) {
        if (i == 3) {
            // Вкладка Q&A: сверху история диалога, снизу поле вопроса + кнопка «Спросить»
            int qa_bar_h = 32;
            int hist_h = std::max(60, content_h - qa_bar_h - 6);
            MoveWindow(app->tab_edits[3], rc.left + 4, rc.top + 4, content_w, hist_h, TRUE);
            int ask_w = 110;
            MoveWindow(app->qa_input, rc.left + 4, rc.top + 4 + hist_h + 6,
                       std::max(100, content_w - ask_w - 6), qa_bar_h, TRUE);
            MoveWindow(app->btn_ask, rc.left + 4 + content_w - ask_w, rc.top + 4 + hist_h + 6,
                       ask_w, qa_bar_h, TRUE);
        } else {
            MoveWindow(app->tab_edits[i], rc.left + 4, rc.top + 4, content_w, content_h, TRUE);
        }
    }
}

void set_ctrl_font(HWND h, HFONT f) {
    SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* app = reinterpret_cast<WinApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        app = static_cast<WinApp*>(cs->lpCreateParams);
        app->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));

        app->font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        app->mono_font = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");

        HINSTANCE hi = cs->hInstance;

        app->audio_edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(ID_AUDIO_EDIT), hi, nullptr);
        std::wstring ph = u8_to_w("Перетащите аудиофайл сюда или нажмите «Выбрать...»");
        SendMessageW(app->audio_edit, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(ph.c_str()));

        app->btn_browse = CreateWindowW(L"BUTTON", u8_to_w("Выбрать...").c_str(),
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(ID_BTN_BROWSE), hi, nullptr);
        app->btn_paste = CreateWindowW(L"BUTTON", u8_to_w("Из буфера").c_str(),
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(ID_BTN_PASTE), hi, nullptr);

        app->recent_combo = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(ID_RECENT_COMBO), hi, nullptr);
        app->btn_refresh = CreateWindowW(L"BUTTON", L"R",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(ID_BTN_REFRESH), hi, nullptr);

        app->lbl_model = CreateWindowW(L"STATIC", u8_to_w("Модель:").c_str(),
            WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd, nullptr, hi, nullptr);
        app->model_combo = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(ID_MODEL_COMBO), hi, nullptr);
        for (const char* s : {
            "Сбер GigaAM-v3 CTC (быстрая)",
            "Сбер GigaAM-v3 RNNT",
            "Все 4 модели (бенчмарк)",
            "OpenAI Whisper Large v3",
            "Whisper Large v3 Russian"
        }) {
            std::wstring ws = u8_to_w(s);
            SendMessageW(app->model_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(ws.c_str()));
        }
        SendMessageW(app->model_combo, CB_SETCURSEL, 0, 0);

        app->lbl_summary = CreateWindowW(L"STATIC", u8_to_w("Саммари:").c_str(),
            WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd, nullptr, hi, nullptr);
        app->summary_combo = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(ID_SUMMARY_COMBO), hi, nullptr);
        for (const char* s : {"Авто (LLM / C++)", "Быстрое C++", "Выкл"}) {
            std::wstring ws = u8_to_w(s);
            SendMessageW(app->summary_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(ws.c_str()));
        }
        SendMessageW(app->summary_combo, CB_SETCURSEL, 0, 0);

        app->device_combo = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(ID_DEVICE_COMBO), hi, nullptr);
        SendMessageW(app->device_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"cpu"));
        SendMessageW(app->device_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"cuda"));
        SendMessageW(app->device_combo, CB_SETCURSEL, 0, 0);

        app->btn_cache = CreateWindowW(L"BUTTON", u8_to_w("Папка моделей...").c_str(),
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(ID_BTN_CACHE), hi, nullptr);

        app->btn_run = CreateWindowW(L"BUTTON", u8_to_w("▶ Запустить").c_str(),
            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(ID_BTN_RUN), hi, nullptr);
        app->btn_summarize = CreateWindowW(L"BUTTON", u8_to_w("Саммари TXT / JSON").c_str(),
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(ID_BTN_SUMMARIZE), hi, nullptr);
        app->btn_preprocess = CreateWindowW(L"BUTTON", u8_to_w("Только 4 WAV").c_str(),
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(ID_BTN_PREPROCESS), hi, nullptr);
        app->btn_download = CreateWindowW(L"BUTTON", u8_to_w("⬇ Скачать модель").c_str(),
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(ID_BTN_DOWNLOAD), hi, nullptr);
        app->btn_stop = CreateWindowW(L"BUTTON", u8_to_w("■ Стоп").c_str(),
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(ID_BTN_STOP), hi, nullptr);
        EnableWindow(app->btn_stop, FALSE);

        app->progress = CreateWindowW(PROGRESS_CLASSW, L"",
            WS_CHILD | WS_VISIBLE | PBS_SMOOTH, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(ID_PROGRESS), hi, nullptr);
        SendMessageW(app->progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

        app->status_lbl = CreateWindowW(L"STATIC", u8_to_w("Готов к работе").c_str(),
            WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd, nullptr, hi, nullptr);

        app->tabs = CreateWindowW(WC_TABCONTROLW, L"",
            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(ID_TABS), hi, nullptr);

        const char* tab_names[5] = {"Саммари и план", "Текст и варианты", "Важно студенту", "Вопросы по лекции", "Лог"};
        for (int i = 0; i < 5; ++i) {
            std::wstring wn = u8_to_w(tab_names[i]);
            TCITEMW tie{};
            tie.mask = TCIF_TEXT;
            tie.pszText = wn.data();
            TabCtrl_InsertItem(app->tabs, i, &tie);

            app->tab_edits[i] = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                WS_CHILD | (i == 0 ? WS_VISIBLE : 0) | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_TAB_EDIT_0 + i)), hi, nullptr);
            SendMessageW(app->tab_edits[i], EM_SETLIMITTEXT, 0, 0);
            set_ctrl_font(app->tab_edits[i], (i == 4) ? app->mono_font : app->font);
        }

        app->qa_input = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(ID_QA_INPUT), hi, nullptr);
        std::wstring qa_ph = u8_to_w("Задайте вопрос по распознанной лекции...");
        SendMessageW(app->qa_input, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(qa_ph.c_str()));

        app->btn_ask = CreateWindowW(L"BUTTON", u8_to_w("Спросить").c_str(),
            WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd,
            reinterpret_cast<HMENU>(ID_BTN_ASK), hi, nullptr);

        for (HWND h : {app->audio_edit, app->btn_browse, app->btn_paste, app->recent_combo, app->btn_refresh,
                       app->lbl_model, app->model_combo, app->lbl_summary, app->summary_combo, app->device_combo,
                       app->btn_cache, app->btn_run, app->btn_summarize, app->btn_preprocess, app->btn_download,
                       app->btn_stop, app->status_lbl, app->tabs, app->qa_input, app->btn_ask}) {
            set_ctrl_font(h, app->font);
        }

        DragAcceptFiles(hwnd, TRUE);
        refresh_recent(app);
        return 0;
    }

    case WM_SIZE:
        if (app) {
            layout_controls(app, LOWORD(lParam), HIWORD(lParam));
        }
        return 0;

    case WM_DROPFILES: {
        HDROP hDrop = reinterpret_cast<HDROP>(wParam);
        wchar_t path_buf[4096] = {};
        if (DragQueryFileW(hDrop, 0, path_buf, 4096) > 0) {
            SetWindowTextW(app->audio_edit, path_buf);
            append_edit_text(app->tab_edits[4], "[Drag & Drop] " + w_to_u8(path_buf));
        }
        DragFinish(hDrop);
        return 0;
    }

    case WM_NOTIFY: {
        auto* hdr = reinterpret_cast<NMHDR*>(lParam);
        if (app && hdr->hwndFrom == app->tabs && hdr->code == TCN_SELCHANGE) {
            switch_tab(app, TabCtrl_GetCurSel(app->tabs));
        }
        return 0;
    }

    case WM_COMMAND: {
        if (!app) break;
        int id = LOWORD(wParam);
        int code = HIWORD(wParam);

        if (id == ID_RECENT_COMBO && code == CBN_SELCHANGE) {
            LRESULT idx = SendMessageW(app->recent_combo, CB_GETCURSEL, 0, 0);
            if (idx > 0 && static_cast<size_t>(idx - 1) < app->recent_files.size()) {
                const auto& p = app->recent_files[static_cast<size_t>(idx - 1)].path;
                SetWindowTextW(app->audio_edit, u8_to_w(p).c_str());
                append_edit_text(app->tab_edits[4], "[Недавний файл] " + p);
            }
            return 0;
        }

        if (id == ID_BTN_REFRESH) {
            refresh_recent(app);
            return 0;
        }

        if (id == ID_BTN_BROWSE) {
            std::string p = open_file_dialog(
                hwnd,
                L"Аудио и видео (*.wav;*.mp3;*.m4a;*.ogg;*.opus;*.flac;*.mp4)\0*.wav;*.mp3;*.m4a;*.ogg;*.opus;*.aac;*.flac;*.mp4;*.webm\0Все файлы (*.*)\0*.*\0",
                L"Выберите аудиофайл"
            );
            if (!p.empty()) {
                SetWindowTextW(app->audio_edit, u8_to_w(p).c_str());
                append_edit_text(app->tab_edits[4], "[Импорт] " + p);
            }
            return 0;
        }

        if (id == ID_BTN_PASTE) {
            if (OpenClipboard(hwnd)) {
                HANDLE hData = GetClipboardData(CF_UNICODETEXT);
                if (hData) {
                    const wchar_t* wtxt = static_cast<const wchar_t*>(GlobalLock(hData));
                    if (wtxt) {
                        std::string s = utf8::trim(w_to_u8(wtxt));
                        GlobalUnlock(hData);
                        if (!s.empty() && (s.front() == '"' || s.front() == '\'')) s.erase(s.begin());
                        if (!s.empty() && (s.back() == '"' || s.back() == '\'')) s.pop_back();
                        SetWindowTextW(app->audio_edit, u8_to_w(s).c_str());
                        append_edit_text(app->tab_edits[4], "[Из буфера] " + s);
                    }
                }
                CloseClipboard();
            }
            return 0;
        }

        if (id == ID_BTN_CACHE) {
            std::string dir = browse_folder_dialog(hwnd, L"Выберите папку моделей (models_cache)");
            if (!dir.empty()) {
                app->cache_dir = dir;
                append_edit_text(app->tab_edits[4], "[Папка моделей] " + dir);
            }
            return 0;
        }

        if (id == ID_BTN_ASK && !app->running.load()) {
            std::string question = utf8::trim(get_window_text_u8(app->qa_input));
            if (question.empty()) return 0;
            if (app->current_lecture_text.empty()) {
                MessageBoxW(hwnd, u8_to_w("Сначала распознайте аудио или откройте TXT/JSON файл.").c_str(),
                            L"Нет текста лекции", MB_ICONINFORMATION);
                return 0;
            }
            SetWindowTextW(app->qa_input, L"");
            append_edit_text(app->tab_edits[3], "Вы: " + question + "\n");

            BenchmarkConfig cfg = read_cfg(app);
            std::string lecture = app->current_lecture_text;
            join_worker(app);
            app->cancel_requested.store(false);
            app->running.store(true);
            set_busy(app, true);
            SendMessageW(app->progress, PBM_SETPOS, 35, 0);
            SetWindowTextW(app->status_lbl, u8_to_w("Поиск ответа по лекции...").c_str());

            app->worker = std::thread([app, cfg, lecture, question]() {
                auto cb = make_callbacks(app);
                auto* fin = new FinishMsg{};
                try {
                    QwenLectureAnalyzer analyzer(cfg);
                    fin->qa_answer = analyzer.answer_question(lecture, question, &cb);
                    analyzer.unload(&cb);
                } catch (const std::exception& e) {
                    fin->error_msg = e.what();
                }
                PostMessageW(app->hwnd, WM_APP_FINISH, 0, reinterpret_cast<LPARAM>(fin));
            });
            return 0;
        }

        if (id == ID_BTN_DOWNLOAD && !app->running.load()) {
            HMENU menu = CreatePopupMenu();
            const auto& catalog = get_model_catalog();
            for (size_t i = 0; i < catalog.size(); ++i) {
                std::string prefix = is_model_downloaded(catalog[i].id, app->cache_dir) ? "[OK] " : "";
                std::wstring item = u8_to_w(prefix + catalog[i].display_name);
                AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(ID_DL_MENU_BASE + i), item.c_str());
            }
            RECT rc{};
            GetWindowRect(app->btn_download, &rc);
            int picked = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                                        rc.left, rc.bottom, 0, hwnd, nullptr);
            DestroyMenu(menu);

            if (picked >= ID_DL_MENU_BASE &&
                static_cast<size_t>(picked - ID_DL_MENU_BASE) < catalog.size()) {
                std::string model_id = catalog[static_cast<size_t>(picked - ID_DL_MENU_BASE)].id;
                std::string cache_dir = app->cache_dir;
                join_worker(app);
                switch_tab(app, 4);
                app->cancel_requested.store(false);
                app->running.store(true);
                set_busy(app, true);

                app->worker = std::thread([app, model_id, cache_dir]() {
                    auto cb = make_callbacks(app);
                    auto* fin = new FinishMsg{};
                    std::string err;
                    if (!download_model(model_id, cache_dir, cb, err)) {
                        fin->error_msg = err;
                    }
                    PostMessageW(app->hwnd, WM_APP_FINISH, 0, reinterpret_cast<LPARAM>(fin));
                });
            }
            return 0;
        }

        if (id == ID_BTN_STOP) {
            app->cancel_requested.store(true);
            append_edit_text(app->tab_edits[4], "\n[Остановка] Отмена текущей задачи...");
            return 0;
        }

        if (id == ID_BTN_PREPROCESS && !app->running.load()) {
            BenchmarkConfig cfg = read_cfg(app);
            if (cfg.audio_path.empty() || !fs::exists(cfg.audio_path)) {
                MessageBoxW(hwnd, u8_to_w("Выберите существующий аудиофайл.").c_str(), L"Ошибка", MB_ICONERROR);
                return 0;
            }
            join_worker(app);
            clear_outputs(app);
            switch_tab(app, 4);
            app->cancel_requested.store(false);
            app->running.store(true);
            set_busy(app, true);

            app->worker = std::thread([app, cfg]() {
                auto cb = make_callbacks(app);
                auto* fin = new FinishMsg{};
                try {
                    auto vars = run_audio_preprocessing_only(cfg, cb);
                    cb.log("\nГотовые WAV-файлы:");
                    for (const auto& v : vars) {
                        cb.log("  • " + v.label + " -> " + v.file_path);
                    }
                } catch (const std::exception& e) {
                    fin->error_msg = e.what();
                }
                PostMessageW(app->hwnd, WM_APP_FINISH, 0, reinterpret_cast<LPARAM>(fin));
            });
            return 0;
        }

        if (id == ID_BTN_RUN && !app->running.load()) {
            BenchmarkConfig cfg = read_cfg(app);
            if (cfg.audio_path.empty() || !fs::exists(cfg.audio_path)) {
                MessageBoxW(hwnd, u8_to_w("Выберите существующий аудиофайл.").c_str(), L"Ошибка", MB_ICONERROR);
                return 0;
            }
            join_worker(app);
            clear_outputs(app);
            switch_tab(app, 4);
            app->cancel_requested.store(false);
            app->running.store(true);
            set_busy(app, true);

            app->worker = std::thread([app, cfg]() {
                auto cb = make_callbacks(app);
                auto* fin = new FinishMsg{};
                fin->switch_tab = 0;
                try {
                    fin->report = run_full_benchmark(cfg, cb);
                    fin->has_report = true;
                } catch (const std::exception& e) {
                    fin->error_msg = e.what();
                }
                PostMessageW(app->hwnd, WM_APP_FINISH, 0, reinterpret_cast<LPARAM>(fin));
            });
            return 0;
        }

        if (id == ID_BTN_SUMMARIZE && !app->running.load()) {
            std::string file_path = open_file_dialog(
                hwnd,
                L"Текст и отчеты (*.txt;*.json;*.md)\0*.txt;*.json;*.md\0Все файлы (*.*)\0*.*\0",
                L"Выберите TXT или JSON файл для саммари"
            );
            if (file_path.empty()) return 0;

            BenchmarkConfig cfg = read_cfg(app);
            join_worker(app);
            clear_outputs(app);
            app->cancel_requested.store(false);
            app->running.store(true);
            set_busy(app, true);

            app->worker = std::thread([app, cfg, file_path]() {
                auto cb = make_callbacks(app);
                auto* fin = new FinishMsg{};
                fin->switch_tab = 0;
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
                PostMessageW(app->hwnd, WM_APP_FINISH, 0, reinterpret_cast<LPARAM>(fin));
            });
            return 0;
        }
        break;
    }

    case WM_APP_LOG: {
        std::unique_ptr<std::string> line(reinterpret_cast<std::string*>(lParam));
        if (app && line) {
            append_edit_text(app->tab_edits[4], *line);
        }
        return 0;
    }

    case WM_APP_PROGRESS: {
        std::unique_ptr<ProgressMsg> pm(reinterpret_cast<ProgressMsg*>(lParam));
        if (app && pm) {
            int pos = static_cast<int>(std::clamp(pm->fraction, 0.0, 1.0) * 100.0);
            SendMessageW(app->progress, PBM_SETPOS, static_cast<WPARAM>(pos), 0);
            SetWindowTextW(app->status_lbl, u8_to_w(pm->status).c_str());
        }
        return 0;
    }

    case WM_APP_FINISH: {
        std::unique_ptr<FinishMsg> fm(reinterpret_cast<FinishMsg*>(lParam));
        if (app && fm) {
            if (!fm->error_msg.empty()) {
                append_edit_text(app->tab_edits[4], "\n❌ ОШИБКА: " + fm->error_msg);
                SetWindowTextW(app->status_lbl, u8_to_w("Ошибка").c_str());
            } else if (!fm->qa_answer.empty()) {
                append_edit_text(app->tab_edits[3], "Ассистент:\n" + fm->qa_answer + "\n");
                SendMessageW(app->progress, PBM_SETPOS, 100, 0);
                SetWindowTextW(app->status_lbl, u8_to_w("Ответ готов").c_str());
            } else if (fm->has_report) {
                if (fm->report.has_llm_analysis) {
                    app->current_lecture_text = fm->report.llm_analysis.perfect_text;
                    set_edit_text(app->tab_edits[0], fm->report.llm_analysis.full_analysis);
                    set_edit_text(app->tab_edits[1], fm->report.llm_analysis.perfect_text);
                    set_edit_text(app->tab_edits[2], fm->report.llm_analysis.student_essentials);
                } else if (!fm->report.results.empty()) {
                    std::vector<std::pair<std::string, std::string>> cands;
                    for (const auto& r : fm->report.results) cands.emplace_back(r.model + " " + r.preprocessing, r.text);
                    app->current_lecture_text = QwenLectureAnalyzer::select_canonical_transcript(cands);
                    set_edit_text(app->tab_edits[1], app->current_lecture_text);
                }
                if (fm->switch_tab >= 0) {
                    switch_tab(app, fm->switch_tab);
                }
            }
            app->running.store(false);
            set_busy(app, false);
        }
        return 0;
    }

    case WM_DESTROY:
        if (app) {
            app->cancel_requested.store(true);
            join_worker(app);
            if (app->font) DeleteObject(app->font);
            if (app->mono_font) DeleteObject(app->mono_font);
        }
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int run_gui(int, char**, const BenchmarkConfig& initial_cfg) {
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS | ICC_TAB_CLASSES};
    InitCommonControlsEx(&icc);

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    const wchar_t* kClassName = L"SttBenchmarkCppWin32Class";

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    auto app = std::make_unique<WinApp>();
    app->cache_dir = initial_cfg.cache_dir;

    HWND hwnd = CreateWindowExW(
        0, kClassName, L"STT Benchmark C++",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 920, 640,
        nullptr, nullptr, hInst, app.get()
    );
    if (!hwnd) return 1;

    if (!initial_cfg.audio_path.empty()) {
        SetWindowTextW(app->audio_edit, u8_to_w(initial_cfg.audio_path).c_str());
    }

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

} // namespace stt

#endif // _WIN32
