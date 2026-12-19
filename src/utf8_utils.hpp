#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace stt::utf8 {

// Декодирует UTF-8 строку в вектор Unicode codepoints (UTF-32)
std::vector<uint32_t> decode(const std::string& s);

// Кодирует вектор Unicode codepoints обратно в UTF-8
std::string encode(const std::vector<uint32_t>& cps);

// Приводит Unicode codepoint (включая кириллицу А-Я, Ё) к нижнему регистру
uint32_t to_lower_cp(uint32_t cp);

// Приводит Unicode codepoint (включая кириллицу а-я, ё) к верхнему регистру
uint32_t to_upper_cp(uint32_t cp);

// Приводит UTF-8 строку к нижнему регистру (ASCII + кириллица)
std::string to_lower(const std::string& s);

// Делает первую букву UTF-8 строки заглавной (ASCII + кириллица)
std::string capitalize_first(const std::string& s);

// Удаляет случайные CJK иероглифы (U+4E00..U+9FFF) из ответа LLM
std::string strip_cjk(const std::string& s);

// Удаляет пробелы по краям и схлопывает повторяющиеся пробелы/переносы
std::string trim(const std::string& s);
std::string collapse_spaces(const std::string& s);

// Разбиение на слова и подсчёт слов
std::vector<std::string> split_words(const std::string& s);
size_t count_words(const std::string& s);

// Безопасная обрезка UTF-8 строки до N codepoints (не режет многобайтовый символ пополам)
std::string truncate_codepoints(const std::string& s, size_t max_cps);

// Регистронезависимый поиск подстроки (ASCII + кириллица)
bool icontains(const std::string& haystack, const std::string& needle);

} // namespace stt::utf8
