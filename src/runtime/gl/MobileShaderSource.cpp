#include "MobileShaderSource.hpp"
#include <algorithm>
#include <cctype>
#include <vector>

namespace Hydrogen::Runtime::Shader {
std::string matchUniformPrecision(std::string source, const std::string& name, const std::string& wanted) {
    if (name.empty()) return source;
    const auto word = [](unsigned char c) { return std::isalnum(c) || c == '_'; };
    size_t pos = 0;
    while ((pos = source.find("uniform", pos)) != std::string::npos) {
        const auto start = pos;
        pos += 7;
        if ((start && word(source[start - 1])) || word(source[pos])) continue;
        auto next = [&]() {
            while (pos < source.size() && std::isspace(static_cast<unsigned char>(source[pos]))) ++pos;
            const auto begin = pos;
            while (pos < source.size() && word(source[pos])) ++pos;
            return source.substr(begin, pos - begin);
        };
        auto type = next();
        const auto precision = pos - type.size();
        const bool qualified = type == "highp" || type == "lowp" || type == "mediump";
        const size_t length = qualified ? type.size() : 0;
        if (qualified) type = next();
        if (type.empty() || next() != name) continue;
        const std::string replacement = qualified ? wanted : wanted + " ";
        source.replace(precision, length, replacement);
        pos += replacement.size() - length;
    }
    return source;
}

namespace {
// Apple's GLSL ES compiler only warned about tokens after #endif / #else; Mesa and desktop
// drivers reject the shader (N.O.V.A. 2 ships "#endif]"). Blank them, keeping the line.
std::string dropDirectiveTrailers(std::string source) {
    for (size_t begin = 0; begin < source.size();) {
        size_t end = source.find('\n', begin);
        if (end == std::string::npos) end = source.size();
        size_t p = source.find_first_not_of(" \t", begin);
        if (p < end && source[p] == '#') {
            p = source.find_first_not_of(" \t", p + 1);
            for (const char* word : {"endif", "else"}) {
                const size_t n = std::char_traits<char>::length(word);
                if (p < end && source.compare(p, n, word) == 0 && (p + n == end || !std::isalnum(static_cast<unsigned char>(source[p + n])))) {
                    for (size_t i = p + n; i < end; ++i) {
                        if (source[i] == '/' && i + 1 < end && (source[i + 1] == '/' || source[i + 1] == '*')) break;   // a comment stays
                        if (source[i] != '\r') source[i] = ' ';
                    }
                    break;
                }
            }
        }
        begin = end + 1;
    }
    return source;
}
std::string normalizeExtensions(const std::string& source);
}

std::string normalizeMobileSource(const std::string& source) { return normalizeExtensions(dropDirectiveTrailers(source)); }

namespace {
std::string normalizeExtensions(const std::string& source) {
    // Mobile engines prepend precision/uniform declarations to shader bodies
    // whose extension directives were originally at the beginning. Translate
    // only unconditional directives, before any function or struct body.
    if (source.find("\\\n") != std::string::npos || source.find("\\\r\n") != std::string::npos) return source;
    struct Line { size_t begin, end; std::string text; };
    std::vector<Line> extensions;
    bool blockComment = false, code = false, late = false, body = false;
    int conditional = 0;
    size_t insertion = 0;
    for (size_t begin = 0; begin < source.size();) {
        size_t end = source.find('\n', begin);
        if (end == std::string::npos) end = source.size();
        const bool beganInComment = blockComment;
        std::string clean;
        for (size_t i = begin; i < end; ++i) {
            if (blockComment) {
                if (source[i] == '*' && i + 1 < end && source[i + 1] == '/') { blockComment = false; ++i; clean += ' '; }
            } else if (source[i] == '/' && i + 1 < end && source[i + 1] == '/') break;
            else if (source[i] == '/' && i + 1 < end && source[i + 1] == '*') { blockComment = true; ++i; clean += ' '; }
            else clean += source[i];
        }
        size_t p = clean.find_first_not_of(" \t\r");
        const size_t next = end < source.size() ? end + 1 : end;
        if (p != std::string::npos && clean[p] == '#') {
            p = clean.find_first_not_of(" \t", p + 1);
            const size_t start = p;
            while (p != std::string::npos && p < clean.size() && std::isalpha(static_cast<unsigned char>(clean[p]))) ++p;
            const std::string directive = start == std::string::npos ? "" : clean.substr(start, p - start);
            if (directive == "if" || directive == "ifdef" || directive == "ifndef") ++conditional;
            else if (directive == "endif") --conditional;
            else if (directive == "line") return source;
            else if (directive == "version") {
                if (code || conditional || blockComment) return source;
                insertion = next;
            } else if (directive == "extension") {
                if (conditional || beganInComment || blockComment || body) return source;
                late |= code;
                extensions.push_back({begin, next, clean});
            }
        } else if (p != std::string::npos) {
            code = true;
            body |= clean.find('{') != std::string::npos;
        }
        begin = next;
    }
    if (!late || blockComment || conditional) return source;
    std::string result = source, header;
    for (const auto& line : extensions) {
        header += line.text + '\n';
        for (size_t i = line.begin; i < line.end; ++i) if (result[i] != '\n') result[i] = ' ';
    }
    const auto originalLine = 1 + std::count(source.begin(), source.begin() + insertion, '\n');
    header += "#line " + std::to_string(originalLine) + "\n";
    result.insert(insertion, header);
    return result;
}
}
}
