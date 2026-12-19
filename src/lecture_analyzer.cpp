#include "lecture_analyzer.hpp"

#include "transcriber.hpp"
#include "utf8_utils.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace stt {

namespace {

std::string erase_phrase_icase(const std::string& text, const std::string& phrase) {
    auto orig_cps = utf8::decode(text);
    auto low_cps = utf8::decode(utf8::to_lower(text));
    auto pat_cps = utf8::decode(utf8::to_lower(phrase));

    if (orig_cps.size() != low_cps.size() || pat_cps.empty() || pat_cps.size() > low_cps.size()) {
        return text;
    }

    std::vector<uint32_t> out;
    out.reserve(orig_cps.size());

    size_t i = 0;
    while (i < low_cps.size()) {
        bool match = false;
        if (i + pat_cps.size() <= low_cps.size()) {
            match = std::equal(pat_cps.begin(), pat_cps.end(), low_cps.begin() + static_cast<std::ptrdiff_t>(i));
        }
        if (match) {
            i += pat_cps.size();
            while (i < low_cps.size() && (low_cps[i] == '!' || low_cps[i] == ',' || low_cps[i] == '.')) {
                ++i;
            }
        } else {
            out.push_back(orig_cps[i]);
            ++i;
        }
    }
    return utf8::encode(out);
}

std::string erase_subtitles_credit(const std::string& text) {
    auto orig_cps = utf8::decode(text);
    auto low_cps = utf8::decode(utf8::to_lower(text));
    if (orig_cps.size() != low_cps.size()) return text;

    const std::vector<std::vector<uint32_t>> prefixes = {
        utf8::decode("субтитры сделала "),
        utf8::decode("субтитры сделал "),
    };

    std::vector<uint32_t> out;
    out.reserve(orig_cps.size());
    size_t i = 0;
    while (i < low_cps.size()) {
        size_t matched_len = 0;
        for (const auto& pref : prefixes) {
            if (i + pref.size() <= low_cps.size() &&
                std::equal(pref.begin(), pref.end(), low_cps.begin() + static_cast<std::ptrdiff_t>(i))) {
                matched_len = pref.size();
                break;
            }
        }
        if (matched_len > 0) {
            i += matched_len;
            while (i < low_cps.size() && low_cps[i] != ' ' && low_cps[i] != '\n' && low_cps[i] != '\t') {
                ++i;
            }
        } else {
            out.push_back(orig_cps[i]);
            ++i;
        }
    }
    return utf8::encode(out);
}

std::string join_words_slice(const std::vector<std::string>& words, size_t start, size_t count) {
    if (start >= words.size()) return "";
    size_t end = std::min(words.size(), start + count);
    std::ostringstream oss;
    for (size_t i = start; i < end; ++i) {
        if (i > start) oss << ' ';
        oss << words[i];
    }
    return oss.str();
}

// Удаляет таймкоды вида [06:49:20 - 06:49:22] или [00:12.34 - 00:15.67]
std::string strip_timestamps(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] == '[') {
            size_t close = text.find(']', i + 1);
            if (close != std::string::npos && (close - i) <= 32) {
                std::string inside = text.substr(i + 1, close - i - 1);
                bool looks_like_ts = (inside.find(':') != std::string::npos);
                for (unsigned char c : inside) {
                    if (!(std::isdigit(c) || c == ':' || c == '-' || c == '.' || c == ',' || c == ' ')) {
                        looks_like_ts = false;
                        break;
                    }
                }
                if (looks_like_ts) {
                    i = close + 1;
                    continue;
                }
            }
        }
        out.push_back(text[i]);
        ++i;
    }
    return out;
}

// Разбиение текста на предложения по [.!?] с авторазбиением длинных фрагментов без пунктуации (> 35 слов)
std::vector<std::string> split_sentences(const std::string& text) {
    std::vector<std::string> raw;
    std::string current;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        current.push_back(c);
        if ((c == '.' || c == '!' || c == '?') &&
            (i + 1 == text.size() || std::isspace(static_cast<unsigned char>(text[i + 1])))) {
            std::string trimmed = utf8::trim(current);
            if (!trimmed.empty()) {
                raw.push_back(trimmed);
            }
            current.clear();
        }
    }
    std::string tail = utf8::trim(current);
    if (!tail.empty()) {
        raw.push_back(tail);
    }

    // Если в транскрипте нет точек (одно «предложение» > 35 слов), нарезаем на читаемые фразы по ~25 слов
    std::vector<std::string> result;
    for (const auto& s : raw) {
        auto words = utf8::split_words(s);
        if (words.size() <= 38) {
            result.push_back(s);
            continue;
        }
        constexpr size_t kChunkWords = 26;
        for (size_t pos = 0; pos < words.size(); pos += kChunkWords) {
            std::string chunk = join_words_slice(words, pos, kChunkWords);
            if (!chunk.empty()) {
                char last = chunk.back();
                if (last != '.' && last != '!' && last != '?') {
                    chunk.push_back('.');
                }
                result.push_back(std::move(chunk));
            }
        }
    }
    return result;
}

const std::unordered_set<std::string>& russian_stopwords() {
    static const std::unordered_set<std::string> sw = {
        "и", "в", "во", "на", "с", "со", "что", "это", "как", "для", "по", "не", "но", "а",
        "к", "ко", "от", "до", "за", "из", "у", "о", "об", "при", "или", "если", "то", "же",
        "бы", "вот", "так", "мы", "вы", "он", "она", "оно", "они", "все", "всё", "его", "её",
        "их", "тут", "там", "уже", "еще", "ещё", "только", "можно", "нужно", "очень", "просто",
        "значит", "короче", "вообще", "давайте", "сейчас", "тоже", "также", "будет", "быть",
        "есть", "нет", "да", "ну", "когда", "где", "куда", "потому", "чтобы", "который",
        "которая", "которое", "которые", "этот", "эта", "эти", "этого", "этой", "этих",
        "свой", "своя", "свои", "наш", "наша", "наши", "ваш", "ваша", "ваши", "вам", "вас",
        "нам", "нас", "мне", "меня", "тебя", "тебе", "себя", "себе", "ним", "ней", "них",
        "был", "была", "было", "были", "будут", "может", "могут", "надо", "должен", "должна",
        "должны", "раз", "два", "три", "про", "над", "под", "без", "через", "после", "перед",
        "между", "более", "менее", "около", "почти", "всегда", "никогда", "иногда", "здесь",
        "the", "and", "for", "that", "this", "with", "from", "are", "was", "were", "have"
    };
    return sw;
}

bool is_word_cp(uint32_t cp) {
    if ((cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || (cp >= '0' && cp <= '9')) return true;
    if ((cp >= 0x0410 && cp <= 0x044F) || cp == 0x0401 || cp == 0x0451) return true;
    return false;
}

// Извлекает нормализованные значимые токены из предложения (без стоп-слов и коротких частиц)
std::vector<std::string> extract_content_tokens(const std::string& sentence) {
    auto cps = utf8::decode(utf8::to_lower(sentence));
    const auto& sw = russian_stopwords();
    std::vector<std::string> tokens;
    std::vector<uint32_t> cur;

    auto flush = [&]() {
        if (cur.size() >= 3) {
            std::string w = utf8::encode(cur);
            if (sw.find(w) == sw.end()) {
                tokens.push_back(std::move(w));
            }
        }
        cur.clear();
    };

    for (uint32_t cp : cps) {
        if (is_word_cp(cp)) {
            cur.push_back(cp);
        } else {
            flush();
        }
    }
    flush();
    return tokens;
}

// Простое усечение окончания для грубого стемминга русских слов (для оценки важности)
std::string rough_stem(const std::string& token) {
    auto cps = utf8::decode(token);
    if (cps.size() > 6) {
        cps.resize(cps.size() - 2);
    } else if (cps.size() > 4) {
        cps.resize(cps.size() - 1);
    }
    return utf8::encode(cps);
}

double jaccard_similarity(const std::set<std::string>& a, const std::set<std::string>& b) {
    if (a.empty() || b.empty()) return 0.0;
    size_t inter = 0;
    for (const auto& x : a) {
        if (b.count(x)) ++inter;
    }
    size_t uni = a.size() + b.size() - inter;
    return uni == 0 ? 0.0 : static_cast<double>(inter) / static_cast<double>(uni);
}

bool contains_digit(const std::string& s) {
    for (unsigned char c : s) {
        if (c >= '0' && c <= '9') return true;
    }
    return false;
}

// Убирает markdown-заголовки (§ / ##) из текста перед саммаризацией
std::string strip_section_headers(const std::string& text) {
    std::istringstream iss(text);
    std::ostringstream oss;
    std::string line;
    while (std::getline(iss, line)) {
        std::string tr = utf8::trim(line);
        if (tr.rfind("##", 0) == 0) continue;
        if (!tr.empty()) {
            oss << tr << " ";
        }
    }
    return utf8::collapse_spaces(oss.str());
}

// Поиск разделителя плана в ответе LLM (устойчив к регистру и наличию/отсутствию эмодзи)
size_t find_plan_header_pos(const std::string& text, size_t& header_len) {
    const std::vector<std::string> markers = {
        "### 📋 ТЕЗИСНЫЙ ПЛАН ЛЕКЦИИ:",
        "### ТЕЗИСНЫЙ ПЛАН ЛЕКЦИИ:",
        "### ТЕЗИСНЫЙ ПЛАН:",
        "ТЕЗИСНЫЙ ПЛАН ЛЕКЦИИ:",
        "ТЕЗИСНЫЙ ПЛАН:"
    };
    auto orig_cps = utf8::decode(text);
    auto low_cps = utf8::decode(utf8::to_lower(text));
    if (orig_cps.size() != low_cps.size()) return std::string::npos;

    for (const auto& m : markers) {
        auto m_cps = utf8::decode(utf8::to_lower(m));
        for (size_t i = 0; i + m_cps.size() <= low_cps.size(); ++i) {
            if (std::equal(m_cps.begin(), m_cps.end(), low_cps.begin() + static_cast<std::ptrdiff_t>(i))) {
                std::string prefix = utf8::encode(std::vector<uint32_t>(orig_cps.begin(), orig_cps.begin() + static_cast<std::ptrdiff_t>(i)));
                std::string matched = utf8::encode(std::vector<uint32_t>(orig_cps.begin() + static_cast<std::ptrdiff_t>(i),
                                                                         orig_cps.begin() + static_cast<std::ptrdiff_t>(i + m_cps.size())));
                header_len = matched.size();
                return prefix.size();
            }
        }
    }
    return std::string::npos;
}

} // namespace

std::string clean_stt_artifacts(const std::string& text) {
    std::string out = strip_timestamps(text);
    const std::vector<std::string> phrases = {
        "подписывайтесь на наш канал",
        "подписывайтесь на канал",
        "ставьте лайки",
        "пишите комментарии",
        "продолжение следует",
        "dima torzok",
        "dimatorzok",
        "дима торжок",
    };
    for (const auto& p : phrases) {
        out = erase_phrase_icase(out, p);
    }
    out = erase_subtitles_credit(out);
    return utf8::collapse_spaces(out);
}

std::string format_transcript_with_structure(const std::string& text) {
    std::string cleaned = clean_stt_artifacts(text);
    auto sentences = split_sentences(cleaned);
    if (sentences.empty()) {
        return cleaned;
    }

    // Формируем аккуратные абзацы (4 предложения или до вопросительного предложения)
    // Для длинных записей (> 16 предложений) расставляем аккуратные части (Раздел 1, Раздел 2, ...)
    const bool add_parts = sentences.size() >= 16;
    const size_t part_size = add_parts ? std::max<size_t>(8, sentences.size() / 4) : sentences.size() + 1;

    std::vector<std::string> blocks;
    std::vector<std::string> cur_para;
    int part_num = 1;

    auto flush_para = [&]() {
        if (cur_para.empty()) return;
        std::ostringstream oss;
        for (size_t i = 0; i < cur_para.size(); ++i) {
            if (i > 0) oss << ' ';
            oss << cur_para[i];
        }
        blocks.push_back(oss.str());
        cur_para.clear();
    };

    if (add_parts) {
        blocks.push_back("## § 1. Основная часть");
    }

    for (size_t i = 0; i < sentences.size(); ++i) {
        if (add_parts && i > 0 && (i % part_size == 0) && part_num < 6) {
            flush_para();
            ++part_num;
            blocks.push_back("## § " + std::to_string(part_num) + ". Продолжение");
        }

        std::string sent = utf8::capitalize_first(sentences[i]);
        bool ends_q = (!sent.empty() && sent.back() == '?');
        cur_para.push_back(std::move(sent));
        if (cur_para.size() >= 4 || ends_q) {
            flush_para();
        }
    }
    flush_para();

    std::ostringstream result;
    for (size_t i = 0; i < blocks.size(); ++i) {
        if (i > 0) result << "\n\n";
        result << blocks[i];
    }
    return result.str();
}

// ============================================================================
// Нативный офлайн C++ суммаризатор (исправляет работу саммари без LLM и на планшете)
// ============================================================================

QwenLectureAnalyzer::SummaryAndPlan QwenLectureAnalyzer::generate_extractive_summary_and_plan(
    const std::string& full_text
) {
    SummaryAndPlan out;
    out.used_extractive = true;

    std::string plain = clean_stt_artifacts(strip_section_headers(full_text));
    auto sentences = split_sentences(plain);

    if (sentences.empty()) {
        out.summary = "Текст для формирования саммари отсутствует (распознавание не вернуло слов).";
        out.plan = "1. Нет данных для построения тезисного плана.";
        out.full_analysis = "### 📌 КРАТКОЕ САММАРИ:\n" + out.summary + "\n\n### 📋 ТЕЗИСНЫЙ ПЛАН:\n" + out.plan;
        return out;
    }

    // 1. Токенизация и подсчет частот стеммов (TF-IDF приближение по предложениям)
    const size_t n_sent = sentences.size();
    std::vector<std::vector<std::string>> sent_tokens(n_sent);
    std::vector<std::set<std::string>> sent_stems(n_sent);
    std::unordered_map<std::string, int> stem_tf;
    std::unordered_map<std::string, int> stem_df;
    std::unordered_map<std::string, std::string> stem_surface; // наиболее показательная форма слова

    for (size_t i = 0; i < n_sent; ++i) {
        sent_tokens[i] = extract_content_tokens(sentences[i]);
        for (const auto& tok : sent_tokens[i]) {
            std::string st = rough_stem(tok);
            stem_tf[st]++;
            if (stem_surface.find(st) == stem_surface.end() || tok.size() < stem_surface[st].size()) {
                stem_surface[st] = tok;
            }
            sent_stems[i].insert(st);
        }
        for (const auto& st : sent_stems[i]) {
            stem_df[st]++;
        }
    }

    // Вес каждого стемма: tf * log((N + 1) / (df + 0.5))
    std::unordered_map<std::string, double> stem_weight;
    for (const auto& [st, tf] : stem_tf) {
        double idf = std::log((static_cast<double>(n_sent) + 1.5) / (static_cast<double>(stem_df[st]) + 0.5)) + 0.5;
        stem_weight[st] = static_cast<double>(tf) * idf;
    }

    // 2. Оценка информативности каждого предложения
    struct ScoredSent {
        size_t idx;
        double score;
    };
    std::vector<ScoredSent> scored;
    scored.reserve(n_sent);

    for (size_t i = 0; i < n_sent; ++i) {
        double sum_w = 0.0;
        for (const auto& st : sent_stems[i]) {
            sum_w += stem_weight[st];
        }
        size_t wc = utf8::count_words(sentences[i]);
        // Штрафуем слишком короткие (<4 слов) и слишком раздутые (>60 слов) предложения
        double len_factor = 1.0;
        if (wc < 4) len_factor = 0.25;
        else if (wc > 60) len_factor = 0.85;

        double norm = std::sqrt(static_cast<double>(std::max<size_t>(1, sent_stems[i].size())));
        double score = (sum_w / norm) * len_factor;

        // Легкий бонус за вводные/итоговые предложения и наличие конкретных цифр
        if (i == 0 || i + 1 == n_sent) score *= 1.15;
        if (contains_digit(sentences[i])) score *= 1.12;

        scored.push_back({i, score});
    }

    std::sort(scored.begin(), scored.end(), [](const ScoredSent& a, const ScoredSent& b) {
        return a.score > b.score;
    });

    // 3. Отбор 3-5 лучших неповторяющихся предложений (MMR-подобная фильтрация дубликатов)
    const size_t target_summary_sents = std::min<size_t>(n_sent, n_sent <= 4 ? n_sent : (n_sent <= 15 ? 4 : 5));
    std::vector<size_t> selected_indices;
    for (const auto& sc : scored) {
        if (selected_indices.size() >= target_summary_sents) break;
        bool too_similar = false;
        for (size_t prev : selected_indices) {
            if (jaccard_similarity(sent_stems[sc.idx], sent_stems[prev]) > 0.45) {
                too_similar = true;
                break;
            }
        }
        if (!too_similar) {
            selected_indices.push_back(sc.idx);
        }
    }
    if (selected_indices.empty() && !scored.empty()) {
        selected_indices.push_back(scored.front().idx);
    }
    std::sort(selected_indices.begin(), selected_indices.end());

    std::ostringstream sum_ss;
    for (size_t k = 0; k < selected_indices.size(); ++k) {
        if (k > 0) sum_ss << ' ';
        sum_ss << utf8::capitalize_first(sentences[selected_indices[k]]);
    }
    out.summary = sum_ss.str();

    // 4. Построение структурированного тезисного плана по логическим блокам
    const size_t num_blocks = (n_sent <= 4) ? 1 : (n_sent <= 10 ? 2 : (n_sent <= 20 ? 3 : 4));
    const size_t block_len = (n_sent + num_blocks - 1) / num_blocks;

    std::ostringstream plan_ss;
    for (size_t b = 0; b < num_blocks; ++b) {
        size_t b_start = b * block_len;
        if (b_start >= n_sent) break;
        size_t b_end = std::min(n_sent, b_start + block_len);

        // Находим топ-3 ключевых слова блока для заголовка раздела
        std::unordered_map<std::string, double> block_terms;
        for (size_t i = b_start; i < b_end; ++i) {
            for (const auto& st : sent_stems[i]) {
                block_terms[st] += stem_weight[st];
            }
        }
        std::vector<std::pair<std::string, double>> top_terms(block_terms.begin(), block_terms.end());
        std::sort(top_terms.begin(), top_terms.end(), [](const auto& a, const auto& b) {
            return a.second > b.second;
        });

        std::string block_title;
        for (size_t t = 0; t < std::min<size_t>(3, top_terms.size()); ++t) {
            if (t > 0) block_title += ", ";
            block_title += utf8::capitalize_first(stem_surface[top_terms[t].first]);
        }
        if (block_title.empty()) {
            block_title = "Раздел " + std::to_string(b + 1);
        }

        plan_ss << (b + 1) << ". " << block_title << "\n";

        // Выбираем 1-2 ключевых тезиса внутри блока
        std::vector<ScoredSent> block_scored;
        for (const auto& sc : scored) {
            if (sc.idx >= b_start && sc.idx < b_end) {
                block_scored.push_back(sc);
            }
        }
        std::vector<size_t> picks;
        for (const auto& sc : block_scored) {
            if (picks.size() >= 2) break;
            picks.push_back(sc.idx);
        }
        std::sort(picks.begin(), picks.end());
        for (size_t p_idx : picks) {
            plan_ss << "   • " << utf8::capitalize_first(sentences[p_idx]) << "\n";
        }
        if (b + 1 < num_blocks) plan_ss << "\n";
    }
    out.plan = utf8::trim(plan_ss.str());

    out.full_analysis =
        "[Режим: Нативный C++ суммаризатор (офлайн, без LLM)]\n\n"
        "### 📌 КРАТКОЕ САММАРИ:\n" + out.summary + "\n\n"
        "### 📋 ТЕЗИСНЫЙ ПЛАН:\n" + out.plan;
    return out;
}

std::string QwenLectureAnalyzer::extract_student_essentials_native(const std::string& full_text) {
    std::string plain = clean_stt_artifacts(strip_section_headers(full_text));
    auto sentences = split_sentences(plain);
    if (sentences.empty()) {
        return "Нет распознанного текста для извлечения практической информации.";
    }

    struct Category {
        std::string title;
        std::vector<std::string> keywords;
        std::vector<std::string> matches;
    };

    std::vector<Category> cats = {
        {"### 🎯 БАЛЛЫ, ОЦЕНКИ И АТТЕСТАЦИЯ:",
         {"балл", "оценк", "допуск", "аттестац", "рейтинг", "брс", "сесси", "экзамен", "зачет", "зачёт", "автомат"}, {}},
        {"### 📝 КОНТРОЛЬНЫЕ, ЛАБОРАТОРНЫЕ И ПОСЕЩАЕМОСТЬ:",
         {"контрольн", "лабораторн", "семинар", "практик", "журнал", "подпис", "посещаемост", "отработк"}, {}},
        {"### ⏰ ДЕДЛАЙНЫ, ПРОПУСКИ И ПРАВИЛА:",
         {"срок", "дедлайн", "четверг", "пятниц", "недел", "месяц", "числ", "пропуск", "болезн", "болел", "старост", "конспект", "телефон", "тетрад", "правил"}, {}},
        {"### 🏆 ИНДИВИДУАЛЬНЫЕ ЗАДАНИЯ, ПРОЕКТЫ И ОЛИМПИАДЫ:",
         {"индивидуальн", "задани", "проект", "олимпиад", "конкурс", "дополнительн", "тема", "темы"}, {}},
    };

    for (const auto& s : sentences) {
        std::string ls = utf8::to_lower(s);
        for (auto& cat : cats) {
            if (cat.matches.size() >= 5) continue;
            for (const auto& kw : cat.keywords) {
                if (ls.find(kw) != std::string::npos) {
                    cat.matches.push_back(utf8::capitalize_first(s));
                    break;
                }
            }
        }
    }

    std::ostringstream oss;
    oss << "[Режим: Нативный C++ экстрактор фактов (офлайн, без LLM)]\n\n";
    bool any_found = false;
    for (const auto& cat : cats) {
        if (cat.matches.empty()) continue;
        any_found = true;
        oss << cat.title << "\n";
        for (const auto& m : cat.matches) {
            oss << "- " << m << "\n";
        }
        oss << "\n";
    }

    if (!any_found) {
        oss << "В записи не обнаружено явных упоминаний баллов, дедлайнов, контрольных или регламента.\n"
            << "Основное содержание см. во вкладках «Саммари и план» и «Идеальный текст».";
    }
    return utf8::trim(oss.str());
}

// ============================================================================
// QwenLectureAnalyzer
// ============================================================================

QwenLectureAnalyzer::QwenLectureAnalyzer(const BenchmarkConfig& cfg) : cfg_(cfg) {
    fs::create_directories(cfg_.cache_dir);
    std::string req = utf8::to_lower(cfg_.llm_model);
    if (req == "extractive" || req == "offline" || req == "fast") {
        force_extractive_ = true;
        resolved_size_ = "extractive";
    } else if (req == "7b" || req == "1.5b" || req == "3b") {
        resolved_size_ = req;
    } else {
        // На планшете по умолчанию в режиме auto предпочитаем легкую 1.5b/3b
        resolved_size_ = cfg_.tablet_mode ? "1.5b" : "3b";
    }
}

std::string QwenLectureAnalyzer::select_canonical_transcript(
    const std::vector<std::pair<std::string, std::string>>& model_variants
) {
    if (model_variants.empty()) return "";

    auto is_usable = [](const std::string& t) {
        std::string tr = utf8::trim(t);
        return !tr.empty() && tr.rfind("[ОШИБКА", 0) != 0;
    };

    // 1. Сбер GigaAM Normalized (RNNT или CTC)
    for (const auto& [k, text] : model_variants) {
        if ((utf8::icontains(k, "сбер") || utf8::icontains(k, "gigaam")) &&
            utf8::icontains(k, "normalized") && is_usable(text)) {
            return text;
        }
    }
    // 2. Любой Сбер GigaAM
    for (const auto& [k, text] : model_variants) {
        if ((utf8::icontains(k, "сбер") || utf8::icontains(k, "gigaam")) && is_usable(text)) {
            return text;
        }
    }
    // 3. Любой Normalized (Whisper)
    for (const auto& [k, text] : model_variants) {
        if (utf8::icontains(k, "normalized") && is_usable(text)) {
            return text;
        }
    }
    // 4. Первый валидный непустой
    for (const auto& [k, text] : model_variants) {
        if (is_usable(text)) {
            return text;
        }
    }
    return "";
}

bool QwenLectureAnalyzer::load(const PipelineCallbacks* cb) {
    if (force_extractive_) {
        if (cb) {
            cb->log("\n[Анализатор] Выбран быстрый офлайн-режим (нативный C++ суммаризатор без LLM).");
        }
        loaded_ = false;
        return false;
    }
    if (loaded_) return true;

    std::string display = (resolved_size_ == "7b") ? "7B" : (resolved_size_ == "1.5b" ? "1.5B" : "3B");
    if (cb) {
        cb->log("\n[Qwen2.5-" + display + " GGUF] Поиск llama-cli и модели в '" + cfg_.cache_dir + "'...");
    }

    llama_bin_ = find_executable(cfg_.llama_cli_bin, {"llama-cli", "llama-simple", "main-llama"});

    std::vector<std::string> candidates;
    if (resolved_size_ == "7b") {
        candidates = {"qwen2.5-7b-instruct-q4_k_m.gguf", "Qwen2.5-7B-Instruct-Q4_K_M.gguf"};
    } else if (resolved_size_ == "1.5b") {
        candidates = {
            "qwen2.5-1.5b-instruct-q4_k_m.gguf", "Qwen2.5-1.5B-Instruct-Q4_K_M.gguf",
            "qwen2.5-3b-instruct-q4_k_m.gguf", "Qwen2.5-3B-Instruct-Q4_K_M.gguf"
        };
    } else {
        candidates = {
            "qwen2.5-3b-instruct-q4_k_m.gguf", "Qwen2.5-3B-Instruct-Q4_K_M.gguf",
            "qwen2.5-1.5b-instruct-q4_k_m.gguf", "Qwen2.5-1.5B-Instruct-Q4_K_M.gguf"
        };
    }

    model_path_.clear();
    for (const auto& fn : candidates) {
        fs::path p = fs::path(cfg_.cache_dir) / fn;
        if (fs::exists(p)) {
            model_path_ = p.string();
            break;
        }
    }

    if (llama_bin_.empty() || model_path_.empty()) {
        if (cb) {
            cb->log("[Qwen2.5-" + display + "] llama-cli или GGUF не найдены в '" + cfg_.cache_dir +
                    "'. Автоматически включен встроенный нативный C++ суммаризатор и экстрактор.");
        }
        loaded_ = false;
        return false;
    }

    loaded_ = true;
    if (cb) {
        cb->log("[Qwen2.5-" + display + "] Готов: " + llama_bin_ + " (" + model_path_ + ")");
    }
    return true;
}

void QwenLectureAnalyzer::unload(const PipelineCallbacks* cb) {
    if (loaded_) {
        if (cb) cb->log("[Qwen2.5] Выгрузка LLM и освобождение памяти...");
        loaded_ = false;
    }
}

std::string QwenLectureAnalyzer::generate_response(
    const std::string& system_prompt,
    const std::string& user_prompt,
    int max_new_tokens,
    bool& ok_out
) const {
    ok_out = false;
    if (!loaded_) {
        return "";
    }

    std::ostringstream chatml;
    chatml << "<|im_start|>system\n" << system_prompt << "<|im_end|>\n"
           << "<|im_start|>user\n" << user_prompt << "<|im_end|>\n"
           << "<|im_start|>assistant\n";

#ifdef _WIN32
    int pid = _getpid();
    const char* null_redir = " 2>NUL";
#else
    int pid = static_cast<int>(getpid());
    const char* null_redir = " 2>/dev/null";
#endif
    fs::path prompt_file = fs::temp_directory_path() / ("stt_qwen_prompt_" + std::to_string(pid) + ".txt");
    {
        std::ofstream pf(prompt_file);
        pf << chatml.str();
    }

    std::ostringstream cmd;
    cmd << shell_escape(llama_bin_)
        << " -m " << shell_escape(model_path_)
        << " -f " << shell_escape(prompt_file.string())
        << " -n " << max_new_tokens
        << " --temp 0.0"
        << " --repeat-penalty 1.1"
        << " -t " << std::max(1, cfg_.threads)
        << " --no-display-prompt"
        << " -r " << shell_escape("<|im_end|>")
        << null_redir;

    ProcessOutput out = run_command_capture(cmd.str());
    std::error_code ec;
    fs::remove(prompt_file, ec);

    if (out.exit_code != 0) {
        return "";
    }

    std::string cleaned = utf8::strip_cjk(out.stdout_text);
    if (cleaned.empty()) {
        return "";
    }
    ok_out = true;
    return cleaned;
}

std::string QwenLectureAnalyzer::synthesize_perfect_text(
    const std::vector<std::pair<std::string, std::string>>& model_variants,
    const PipelineCallbacks* cb
) const {
    std::string base_transcript = select_canonical_transcript(model_variants);
    size_t word_count = utf8::count_words(base_transcript);
    if (cb) {
        cb->log("  -> Формирование структурированного текста (" + std::to_string(word_count) + " слов)...");
    }
    if (base_transcript.empty()) {
        return "[Нет валидной транскрипции для структуризации — проверьте наличие STT-моделей]";
    }
    return format_transcript_with_structure(base_transcript);
}

std::string QwenLectureAnalyzer::extract_student_essentials(
    const std::string& full_text,
    const PipelineCallbacks* cb
) {
    if (cb) {
        cb->log("\n[Анализ Шаг 2/3] Выделение ключевой практической информации (баллы, дедлайны, задания)...");
    }
    if (!loaded_ && !force_extractive_) {
        load(cb);
    }

    if (loaded_) {
        auto words = utf8::split_words(full_text);
        std::string org_text = (words.size() > 2000) ? join_words_slice(words, 0, 1800) : full_text;

        const std::string system_prompt =
            "Ты — внимательный учебный ассистент.\n"
            "Перед тобой расшифровка аудиозаписи (лекции, семинара или встречи).\n"
            "Извлеки только конкретную практическую информацию: баллы, оценки, контрольные, дедлайны, задания, правила.\n"
            "Не придумывай факты, которых нет в тексте. Если по разделу нет информации, пропусти его.\n\n"
            "Формат:\n"
            "### 🎯 БАЛЛЫ И АТТЕСТАЦИЯ:\n- ...\n\n"
            "### 📝 КОНТРОЛЬНЫЕ РАБОТЫ И ЗАЧЕТ:\n- ...\n\n"
            "### ⏰ ДЕДЛАЙНЫ И ПРАВИЛА:\n- ...\n\n"
            "### 🏆 ПРОЕКТЫ И ДОПОЛНИТЕЛЬНЫЕ ЗАДАНИЯ:\n- ...";

        const std::string user_prompt =
            "Вот расшифровка записи:\n\n" + org_text + "\n\nИзвлеки практическую информацию:";

        bool ok = false;
        std::string llm_res = generate_response(system_prompt, user_prompt, 900, ok);
        if (ok) {
            return llm_res;
        }
        if (cb) {
            cb->log("  -> LLM не вернула ответ, переключение на нативный C++ экстрактор...");
        }
    }

    return extract_student_essentials_native(full_text);
}

QwenLectureAnalyzer::SummaryAndPlan QwenLectureAnalyzer::generate_summary_and_plan(
    const std::string& full_text,
    const PipelineCallbacks* cb
) {
    if (cb) {
        cb->log("\n[Анализ Шаг 3/3] Создание краткого саммари и структурированного тезисного плана...");
    }
    if (!loaded_ && !force_extractive_) {
        load(cb);
    }

    if (loaded_) {
        auto words = utf8::split_words(full_text);
        std::string sampled_text;
        if (words.size() > 2400) {
            size_t step = words.size() / 4;
            sampled_text =
                "[ЧАСТЬ 1]\n" + join_words_slice(words, 0, 500) + "\n\n" +
                "[ЧАСТЬ 2]\n" + join_words_slice(words, step, 500) + "\n\n" +
                "[ЧАСТЬ 3]\n" + join_words_slice(words, 2 * step, 500) + "\n\n" +
                "[ЧАСТЬ 4]\n" + join_words_slice(words, 3 * step, 500);
        } else {
            sampled_text = full_text;
        }

        const std::string system_prompt =
            "Ты — опытный методист и редактор.\n"
            "Перед тобой расшифровка аудиозаписи на русском языке. Не выдумывай факты, опирайся только на текст.\n\n"
            "Составь:\n"
            "1. КРАТКОЕ САММАРИ (3-5 связных предложений о главной сути записи).\n"
            "2. ТЕЗИСНЫЙ ПЛАН (нумерованные разделы с ключевыми пунктами).\n\n"
            "СТРОГО СЛЕДУЙ ФОРМАТУ:\n\n"
            "### 📌 КРАТКОЕ САММАРИ:\n"
            "<текст саммари>\n\n"
            "### 📋 ТЕЗИСНЫЙ ПЛАН ЛЕКЦИИ:\n"
            "<нумерованный план>";

        const std::string user_prompt =
            "Расшифровка:\n\n" + sampled_text + "\n\nСформируй краткое саммари и тезисный план:";

        bool ok = false;
        std::string result = generate_response(system_prompt, user_prompt, 1200, ok);
        if (ok) {
            SummaryAndPlan out;
            out.full_analysis = result;
            out.used_extractive = false;

            size_t hdr_len = 0;
            size_t pos = find_plan_header_pos(result, hdr_len);
            if (pos != std::string::npos) {
                std::string part0 = result.substr(0, pos);
                part0 = erase_phrase_icase(part0, "### 📌 краткое саммари:");
                part0 = erase_phrase_icase(part0, "### краткое саммари:");
                part0 = erase_phrase_icase(part0, "краткое саммари:");
                out.summary = utf8::trim(part0);
                out.plan = utf8::trim(result.substr(pos + hdr_len));
            } else {
                out.summary = result;
                // Достраиваем структурированный план нативно, чтобы вкладка плана не была пустой
                auto fallback = generate_extractive_summary_and_plan(full_text);
                out.plan = fallback.plan;
                out.full_analysis = "### 📌 КРАТКОЕ САММАРИ:\n" + out.summary + "\n\n### 📋 ТЕЗИСНЫЙ ПЛАН:\n" + out.plan;
            }
            return out;
        }
        if (cb) {
            cb->log("  -> LLM не вернула ответ, переключение на нативный C++ суммаризатор...");
        }
    }

    return generate_extractive_summary_and_plan(full_text);
}

std::string QwenLectureAnalyzer::answer_question_native(
    const std::string& lecture_text,
    const std::string& question
) {
    std::string q_clean = utf8::trim(question);
    if (q_clean.empty()) {
        return "Введите вопрос по лекции.";
    }

    std::string plain = clean_stt_artifacts(strip_section_headers(lecture_text));
    auto sentences = split_sentences(plain);
    if (sentences.empty()) {
        return "Нет распознанного текста лекции. Сначала распознайте аудио или откройте TXT/JSON файл.";
    }

    auto q_tokens = extract_content_tokens(q_clean);
    std::set<std::string> q_stems;
    for (const auto& t : q_tokens) {
        q_stems.insert(rough_stem(t));
    }
    if (q_stems.empty()) {
        // Если вопрос слишком короткий (только стоп-слова), берем сырые слова
        for (const auto& w : utf8::split_words(utf8::to_lower(q_clean))) {
            if (w.size() >= 2) q_stems.insert(w);
        }
    }

    // Подсчет документной частоты стеммов по предложениям (IDF)
    const size_t n_sent = sentences.size();
    std::vector<std::set<std::string>> sent_stems(n_sent);
    std::unordered_map<std::string, int> df;
    for (size_t i = 0; i < n_sent; ++i) {
        for (const auto& tok : extract_content_tokens(sentences[i])) {
            sent_stems[i].insert(rough_stem(tok));
        }
        for (const auto& st : sent_stems[i]) {
            df[st]++;
        }
    }

    struct Hit {
        size_t idx;
        double score;
        int matched_terms;
    };
    std::vector<Hit> hits;
    for (size_t i = 0; i < n_sent; ++i) {
        double score = 0.0;
        int matched = 0;
        for (const auto& qs : q_stems) {
            if (sent_stems[i].count(qs)) {
                double idf = std::log((static_cast<double>(n_sent) + 1.5) / (static_cast<double>(df[qs]) + 0.5)) + 0.5;
                score += idf;
                ++matched;
            }
        }
        if (matched > 0) {
            if (contains_digit(sentences[i])) score *= 1.15;
            hits.push_back({i, score, matched});
        }
    }

    if (hits.empty()) {
        return "[Офлайн C++ поиск] В распознанном тексте лекции не найдено упоминаний по вашему вопросу.";
    }

    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) {
        if (a.matched_terms != b.matched_terms) return a.matched_terms > b.matched_terms;
        return a.score > b.score;
    });

    // Отбираем до 3 лучших фрагментов (с захватом 1 соседнего предложения для контекста)
    std::set<size_t> picked;
    for (const auto& h : hits) {
        if (picked.size() >= 4) break;
        picked.insert(h.idx);
        if (h.idx + 1 < n_sent && picked.size() < 4) {
            picked.insert(h.idx + 1);
        }
    }

    std::ostringstream oss;
    oss << "[Офлайн C++ ответ по тексту лекции]\n";
    for (size_t idx : picked) {
        oss << "• " << utf8::capitalize_first(sentences[idx]) << "\n";
    }
    return utf8::trim(oss.str());
}

std::string QwenLectureAnalyzer::answer_question(
    const std::string& lecture_text,
    const std::string& question,
    const PipelineCallbacks* cb
) {
    std::string q_clean = utf8::trim(question);
    if (q_clean.empty()) {
        return "Введите вопрос по лекции.";
    }

    std::string plain = clean_stt_artifacts(strip_section_headers(lecture_text));
    if (plain.empty() || plain.rfind("[Нет валидной транскрипции", 0) == 0) {
        return "Нет распознанного текста лекции. Сначала распознайте аудио или откройте TXT/JSON файл.";
    }

    if (cb) {
        cb->log("\n[Вопрос по лекции] " + q_clean);
    }

    if (!loaded_ && !force_extractive_) {
        load(cb);
    }

    if (loaded_) {
        // RAG-lite отбор контекста до ~1600 слов, если лекция длинная
        auto words = utf8::split_words(plain);
        std::string context_text;
        if (words.size() <= 1600) {
            context_text = plain;
        } else {
            // Собираем самые релевантные окна вокруг совпадений с вопросом
            auto sentences = split_sentences(plain);
            auto q_tokens = extract_content_tokens(q_clean);
            std::set<std::string> q_stems;
            for (const auto& t : q_tokens) q_stems.insert(rough_stem(t));

            struct ScoredIdx { size_t idx; int hits; };
            std::vector<ScoredIdx> scored;
            for (size_t i = 0; i < sentences.size(); ++i) {
                int h = 0;
                for (const auto& tok : extract_content_tokens(sentences[i])) {
                    if (q_stems.count(rough_stem(tok))) ++h;
                }
                if (h > 0) scored.push_back({i, h});
            }
            std::sort(scored.begin(), scored.end(), [](const ScoredIdx& a, const ScoredIdx& b) {
                return a.hits > b.hits;
            });

            std::set<size_t> ctx_indices;
            for (const auto& s : scored) {
                size_t from = (s.idx > 2) ? (s.idx - 2) : 0;
                size_t to = std::min(sentences.size(), s.idx + 3);
                for (size_t k = from; k < to; ++k) {
                    ctx_indices.insert(k);
                }
                if (ctx_indices.size() >= 45) break;
            }

            if (ctx_indices.empty()) {
                context_text = join_words_slice(words, 0, 1500);
            } else {
                std::ostringstream ctx_ss;
                for (size_t idx : ctx_indices) {
                    ctx_ss << sentences[idx] << " ";
                }
                context_text = ctx_ss.str();
            }
        }

        const std::string system_prompt =
            "Ты — точный учебный ассистент.\n"
            "Ответь на вопрос пользователя на русском языке СТРОГО на основе приведённого текста лекции.\n"
            "Не придумывай факты, которых нет в тексте. Если в лекции нет ответа на этот вопрос, честно напиши об этом.\n"
            "Отвечай кратко, структурированно и по делу.";

        const std::string user_prompt =
            "Фрагмент распознанной лекции:\n\n" + context_text +
            "\n\nВопрос пользователя: " + q_clean + "\n\nОтвет:";

        bool ok = false;
        std::string ans = generate_response(system_prompt, user_prompt, 700, ok);
        if (ok) {
            return ans;
        }
        if (cb) {
            cb->log("  -> LLM не вернула ответ, переключение на офлайн C++ поиск...");
        }
    }

    return answer_question_native(lecture_text, q_clean);
}

LlmAnalysisResult QwenLectureAnalyzer::process_all(
    const std::vector<std::pair<std::string, std::string>>& model_variants,
    const PipelineCallbacks* cb
) {
    if (cb) {
        cb->log("\n================================================================================");
        cb->log("ЭТАП АНАЛИЗА: СТРУКТУРИЗАЦИЯ, ВАЖНОЕ ДЛЯ СТУДЕНТА, САММАРИ И ПЛАН");
        cb->log("================================================================================");
        cb->log("\n[Шаг 1/3] Формирование структурированного текста...");
    }

    LlmAnalysisResult res;
    res.perfect_text = synthesize_perfect_text(model_variants, cb);

    // Если нет ни одного валидного распознанного текста, честно сообщаем об этом
    if (res.perfect_text.rfind("[Нет валидной транскрипции", 0) == 0) {
        res.model_used = resolved_size_;
        res.student_essentials = "Невозможно извлечь факты: ни одна STT-модель не вернула текст.";
        res.summary = "Саммари не сформировано: отсутствует распознанный текст.";
        res.plan = "Тезисный план не сформирован: отсутствует распознанный текст.";
        res.full_analysis = res.summary;
        return res;
    }

    if (cb) cb->log("  [OK] Связный текст успешно структурирован.");

    res.llm_backend_available = load(cb);
    res.student_essentials = extract_student_essentials(res.perfect_text, cb);
    if (cb) cb->log("  [OK] Блок важной информации сформирован.");

    auto sp = generate_summary_and_plan(res.perfect_text, cb);
    res.summary = sp.summary;
    res.plan = sp.plan;
    res.full_analysis = sp.full_analysis;
    res.used_extractive_fallback = sp.used_extractive;
    res.model_used = sp.used_extractive ? "extractive-cpp" : resolved_size_;

    if (cb) cb->log("  [OK] Саммари и тезисный план сформированы (" + res.model_used + ").");
    return res;
}

} // namespace stt
