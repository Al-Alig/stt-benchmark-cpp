#include "utf8_utils.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace stt::utf8 {

std::vector<uint32_t> decode(const std::string& s) {
    std::vector<uint32_t> out;
    out.reserve(s.size());
    const unsigned char* p = reinterpret_cast<const unsigned char*>(s.data());
    size_t i = 0;
    const size_t n = s.size();

    while (i < n) {
        unsigned char c = p[i];
        if (c < 0x80) {
            out.push_back(c);
            i += 1;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < n) {
            uint32_t cp = ((c & 0x1F) << 6) | (p[i + 1] & 0x3F);
            out.push_back(cp);
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < n) {
            uint32_t cp = ((c & 0x0F) << 12) | ((p[i + 1] & 0x3F) << 6) | (p[i + 2] & 0x3F);
            out.push_back(cp);
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < n) {
            uint32_t cp = ((c & 0x07) << 18) | ((p[i + 1] & 0x3F) << 12) |
                          ((p[i + 2] & 0x3F) << 6) | (p[i + 3] & 0x3F);
            out.push_back(cp);
            i += 4;
        } else {
            out.push_back(c);
            i += 1;
        }
    }
    return out;
}

std::string encode(const std::vector<uint32_t>& cps) {
    std::string out;
    out.reserve(cps.size() * 2);
    for (uint32_t cp : cps) {
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

uint32_t to_lower_cp(uint32_t cp) {
    if (cp >= 'A' && cp <= 'Z') {
        return cp + ('a' - 'A');
    }
    if (cp >= 0x0410 && cp <= 0x042F) { // А..Я -> а..я
        return cp + 0x20;
    }
    if (cp == 0x0401) { // Ё -> ё
        return 0x0451;
    }
    return cp;
}

uint32_t to_upper_cp(uint32_t cp) {
    if (cp >= 'a' && cp <= 'z') {
        return cp - ('a' - 'A');
    }
    if (cp >= 0x0430 && cp <= 0x044F) { // а..я -> А..Я
        return cp - 0x20;
    }
    if (cp == 0x0451) { // ё -> Ё
        return 0x0401;
    }
    return cp;
}

std::string to_lower(const std::string& s) {
    auto cps = decode(s);
    for (auto& cp : cps) {
        cp = to_lower_cp(cp);
    }
    return encode(cps);
}

std::string capitalize_first(const std::string& s) {
    auto cps = decode(s);
    if (!cps.empty()) {
        cps[0] = to_upper_cp(cps[0]);
    }
    return encode(cps);
}

std::string strip_cjk(const std::string& s) {
    auto cps = decode(s);
    std::vector<uint32_t> filtered;
    filtered.reserve(cps.size());
    for (uint32_t cp : cps) {
        if (cp >= 0x4E00 && cp <= 0x9FFF) {
            continue;
        }
        filtered.push_back(cp);
    }
    return trim(encode(filtered));
}

std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string collapse_spaces(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    bool in_space = false;
    for (unsigned char c : s) {
        if (std::isspace(c)) {
            if (!in_space && !out.empty()) {
                out.push_back(' ');
                in_space = true;
            }
        } else {
            out.push_back(static_cast<char>(c));
            in_space = false;
        }
    }
    if (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

std::vector<std::string> split_words(const std::string& s) {
    std::istringstream iss(s);
    std::vector<std::string> words;
    std::string w;
    while (iss >> w) {
        words.push_back(std::move(w));
    }
    return words;
}

size_t count_words(const std::string& s) {
    size_t count = 0;
    bool in_word = false;
    for (unsigned char c : s) {
        if (std::isspace(c)) {
            in_word = false;
        } else if (!in_word) {
            in_word = true;
            ++count;
        }
    }
    return count;
}

std::string truncate_codepoints(const std::string& s, size_t max_cps) {
    auto cps = decode(s);
    if (cps.size() <= max_cps) {
        return s;
    }
    cps.resize(max_cps);
    return encode(cps);
}

bool icontains(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) {
        return true;
    }
    std::string lh = to_lower(haystack);
    std::string ln = to_lower(needle);
    return lh.find(ln) != std::string::npos;
}

} // namespace stt::utf8
