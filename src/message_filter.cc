// qalcBot — a Discord calculator bot powered by libqalculate.
// Copyright (C) 2026 Kreato
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "message_filter.h"

#include <cctype>
#include <regex>

namespace qalcbot {
namespace {

constexpr uint32_t MUL = 0x00D7; // ×
constexpr uint32_t DIV = 0x00F7; // ÷
constexpr size_t npos = static_cast<size_t>(-1);

bool is_ws(uint32_t cp) {
    return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == '\v' || cp == '\f';
}

bool is_digit_cp(uint32_t cp) { return cp >= '0' && cp <= '9'; }

// Arithmetic operators: + - * / ^ × ÷ ("%" is a percentage, not one).
bool is_operator(uint32_t cp) {
    return cp == '+' || cp == '-' || cp == '*' || cp == '/' || cp == '^' || cp == MUL || cp == DIV;
}

size_t skip_ws(const std::vector<uint32_t> &s, size_t i) {
    while (i < s.size() && is_ws(s[i])) ++i;
    return i;
}

void append_utf8(std::string &out, uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

// ---- Messages that look like math but are not ----------------------------

// "12:30", "9:05:59": a clock time.
bool is_clock_time(const std::string &s) {
    static const std::regex re(R"(^\s*\d{1,2}:\d{2}(?::\d{2})?\s*$)", std::regex::ECMAScript);
    return std::regex_match(s, re);
}

// "29/10/2025", "29-10-25", "1.5.2026": a date.
bool is_date(const std::string &s) {
    static const std::regex re(R"(^\s*\d{1,2}([./-])\d{1,2}\1\d{2,4}\s*$)", std::regex::ECMAScript);
    return std::regex_match(s, re);
}

// Chat idioms that happen to be valid arithmetic: "50/50", "10/10", "1-1",
// "3-0" (scores), "7/24" and "24/7" (around the clock).
bool is_chat_idiom(const std::string &s) {
    static const std::regex re(R"(^\s*(\d+)\s*([-/])\s*(\d+)\s*$)", std::regex::ECMAScript);
    std::smatch m;
    if (!std::regex_match(s, m, re)) return false;
    const std::string a = m.str(1), op = m.str(2), b = m.str(3);
    if (a == b) return true;
    if (op == "-" && b == "0") return true;
    return op == "/" && ((a == "7" && b == "24") || (a == "24" && b == "7"));
}

// ---- Intent: operation, function call or conversion ----------------------

// An operator with an operand on both sides ("1+1", "2 * -3"). A leading
// sign ("+1") or a trailing operator ("322-") does not count.
bool has_binary_operator(const std::vector<uint32_t> &s) {
    for (size_t k = 0; k < s.size(); ++k) {
        if (!is_operator(s[k])) continue;
        size_t p = k;
        while (p > 0 && is_ws(s[p - 1])) --p;
        if (p == 0 || is_operator(s[p - 1]) || s[p - 1] == '(') continue;
        const size_t q = skip_ws(s, k + 1);
        if (q == s.size()) continue;
        const uint32_t next = s[q];
        if (next == '*' || next == '/' || next == '^' || next == MUL || next == DIV || next == ')') continue;
        return true;
    }
    return false;
}

// "1+1-": the expression is incomplete.
bool ends_with_operator(const std::vector<uint32_t> &s) {
    size_t last = s.size();
    while (last > 0 && is_ws(s[last - 1])) --last;
    return last > 0 && is_operator(s[last - 1]);
}

// "sqrt(2)+1": an identifier followed by '(' as the first token.
bool starts_with_function_call(const std::vector<uint32_t> &s) {
    size_t i = skip_ws(s, 0);
    if (i >= s.size() || !is_letter_cp(s[i])) return false;
    ++i;
    while (i < s.size() && (is_letter_cp(s[i]) || is_digit_cp(s[i]) || s[i] == '_')) ++i;
    i = skip_ws(s, i);
    return i < s.size() && s[i] == '(';
}

bool starts_with_letter(const std::vector<uint32_t> &s) {
    const size_t i = skip_ws(s, 0);
    return i < s.size() && is_letter_cp(s[i]);
}

// An operation followed by words: "1+1 that was easy", "(2+3) sonuç bu".
// The leading run of digits, operators, parentheses and spaces contains an
// operation, and a word starts after a space.
bool operation_then_words(const std::vector<uint32_t> &s) {
    size_t i = 0;
    while (i < s.size() && (is_digit_cp(s[i]) || is_operator(s[i]) || is_ws(s[i]) ||
                            s[i] == '(' || s[i] == ')' || s[i] == '.' || s[i] == ',' || s[i] == '%')) {
        ++i;
    }
    if (i == 0 || i == s.size() || !is_letter_cp(s[i]) || !is_ws(s[i - 1])) return false;
    return has_binary_operator(std::vector<uint32_t>(s.begin(), s.begin() + i));
}

// Case-insensitive two-letter keyword at i, surrounded by whitespace.
bool is_keyword_at(const std::vector<uint32_t> &s, size_t i, char a, char b) {
    auto lower = [](uint32_t c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; };
    return i > 0 && i + 2 < s.size() && is_ws(s[i - 1]) &&
           lower(s[i]) == static_cast<uint32_t>(a) && lower(s[i + 1]) == static_cast<uint32_t>(b) &&
           is_ws(s[i + 2]);
}

// "<quantity> to <unit>": the quantity starts with a number and the target
// is a single token, e.g. "1 usd to try", "100 km/h to m/s",
// "30 °C to °F", "2 hours + 30 min to min". The last " to " (or, failing
// that, " in ") is the separator, so "5 in to cm" converts inches.
// Anything after the target ("1 usd to try pahali") makes it a sentence.
// Returns the index of the separator, or npos when s is not a conversion.
size_t conversion_separator(const std::vector<uint32_t> &s) {
    const size_t n = s.size();
    size_t sep = npos;
    for (size_t i = 0; i < n; ++i) if (is_keyword_at(s, i, 't', 'o')) sep = i;
    if (sep == npos) {
        for (size_t i = 0; i < n; ++i) if (is_keyword_at(s, i, 'i', 'n')) sep = i;
    }
    if (sep == npos) return npos;

    size_t i = skip_ws(s, 0);
    if (i < sep && (s[i] == '+' || s[i] == '-')) ++i;
    if (i >= sep || !(is_digit_cp(s[i]) || s[i] == '(')) return npos;

    // The target is a unit, not a number: "5 to 10" is a range.
    size_t j = skip_ws(s, sep + 2);
    if (j == n) return npos;
    bool unit_like = false;
    for (; j < n && !is_ws(s[j]); ++j) {
        if (!is_digit_cp(s[j]) && s[j] != '.' && s[j] != ',') unit_like = true;
    }
    return unit_like && skip_ws(s, j) == n ? sep : npos;
}

// ---- Normalization ---------------------------------------------------------

// Chat spellings libqalculate does not know or reads differently:
// lowercase data sizes ("mb" is millibarn, "gb" is gram*barn) and "tl"
// for the Turkish lira.
std::string normalize_unit_spellings(const std::string &s) {
    static const std::regex re(R"((^|[^A-Za-z_])(kb|mb|gb|tb|pb|tl|TL)(?![A-Za-z0-9_]))",
                               std::regex::ECMAScript);
    static const std::pair<const char *, const char *> map[] = {
        {"kb", "kB"}, {"mb", "MB"}, {"gb", "GB"}, {"tb", "TB"}, {"pb", "PB"},
        {"tl", "TRY"}, {"TL", "TRY"},
    };
    std::string out;
    auto last = s.cbegin();
    for (auto it = std::sregex_iterator(s.begin(), s.end(), re); it != std::sregex_iterator(); ++it) {
        const std::smatch &m = *it;
        out.append(last, m[2].first);
        for (const auto &[from, to] : map) {
            if (m.str(2) == from) { out += to; break; }
        }
        last = m[2].second;
    }
    out.append(last, s.cend());
    return out;
}

} // namespace

std::string trim_copy(const std::string &s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string clean_message(const std::string &content) {
    // ECMAScript std::regex has no \Z anchor (libstdc++ parses it as a literal
    // 'Z'); '$' matches end of input because ECMAScript_MULTILINE is off.
    static const std::regex fenced(R"(```[\s\S]*?(?:```|$))", std::regex::ECMAScript);
    static const std::regex inline_code(R"(`[^`\n]*`)", std::regex::ECMAScript);
    static const std::regex custom_emoji(R"(<a?:[A-Za-z0-9_]+:[0-9]+>)", std::regex::ECMAScript);
    // Replace with a space so that adjacent tokens cannot merge into a new number.
    std::string s = std::regex_replace(content, fenced, " ");
    s = std::regex_replace(s, inline_code, " ");
    s = std::regex_replace(s, custom_emoji, " ");
    return s;
}

Verdict should_calculate(const std::string &cleaned) {
    if (trim_copy(cleaned).empty()) return Verdict::Skip;
    if (is_clock_time(cleaned) || is_date(cleaned) || is_chat_idiom(cleaned)) return Verdict::Skip;

    const std::vector<uint32_t> cps = utf8_to_codepoints(cleaned);

    // An explicit conversion ("1 usd to try") is a request on its own.
    if (conversion_separator(cps) != npos) return Verdict::Calculate;

    // Otherwise it must be an operation ("1+1") or a function call
    // ("sqrt(2)"). Words before or after the operation make it prose
    // ("selam 1+1", "x+1", "1+1 that was easy"), and a trailing operator
    // means it is incomplete.
    const bool function_call = starts_with_function_call(cps);
    if (starts_with_letter(cps) && !function_call) return Verdict::Skip;
    if (operation_then_words(cps)) return Verdict::Skip;
    if (!has_binary_operator(cps) && !function_call) return Verdict::Skip;
    if (ends_with_operator(cps)) return Verdict::Skip;
    return Verdict::Calculate;
}

std::string normalize_expression(const std::string &cleaned) {
    const std::string s = normalize_unit_spellings(cleaned);
    // "in" as a separator: only when there is no " to " already ("5 in to
    // cm" converts inches), and only the last " in " before a single
    // target token.
    static const std::regex has_to(R"(\sto\s)", std::regex::icase | std::regex::ECMAScript);
    static const std::regex re(R"(^(\s*[-+]?[\d(].*\S\s+)in(\s+\S+\s*)$)",
                               std::regex::icase | std::regex::ECMAScript);
    if (std::regex_search(s, has_to)) return s;
    return std::regex_replace(s, re, "$1to$2");
}

bool split_conversion(const std::string &expr, std::string &quantity, std::string &target) {
    const std::vector<uint32_t> s = utf8_to_codepoints(expr);
    const size_t sep = conversion_separator(s);
    if (sep == npos) return false;
    quantity.clear();
    target.clear();
    for (size_t i = 0; i < sep; ++i) append_utf8(quantity, s[i]);
    for (size_t i = sep + 2; i < s.size(); ++i) append_utf8(target, s[i]);
    quantity = trim_copy(quantity);
    target = trim_copy(target);
    return true;
}

std::vector<std::string> extract_words(const std::string &expr) {
    const std::vector<uint32_t> s = utf8_to_codepoints(expr);
    std::vector<std::string> words;
    size_t i = 0, n = s.size();
    while (i < n) {
        if (!is_letter_cp(s[i])) { ++i; continue; }
        const size_t start = i;
        while (i < n && (is_letter_cp(s[i]) || is_digit_cp(s[i]) || s[i] == '_')) ++i;

        // Scientific notation: a digit, then e/E, then digits or a signed
        // exponent ("1e3", "1E+3", "2.5e-4").
        if (start > 0 && (is_digit_cp(s[start - 1]) || s[start - 1] == '.') &&
            (s[start] == 'e' || s[start] == 'E')) {
            size_t k = start + 1;
            while (k < i && is_digit_cp(s[k])) ++k;
            const bool digits_only = k == i && i > start + 1;
            const bool signed_exp = i == start + 1 && i + 1 < n &&
                                    (s[i] == '+' || s[i] == '-') && is_digit_cp(s[i + 1]);
            if (digits_only || signed_exp) continue;
        }

        std::string word;
        for (size_t k = start; k < i; ++k) append_utf8(word, s[k]);
        words.push_back(std::move(word));
    }
    return words;
}

} // namespace qalcbot
