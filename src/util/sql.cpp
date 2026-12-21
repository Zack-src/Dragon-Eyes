#include "util/sql.hpp"

#include <algorithm>
#include <cctype>

#include "util/files.hpp"

namespace dragon_eyes {

namespace {

bool isWordPart(char c) {
    const auto byte = static_cast<unsigned char>(c);
    return std::isalnum(byte) != 0 || c == '_' || c == '$' || byte >= 0x80;
}

/// Position qui suit la fin trouvée, ou la fin du texte.
std::size_t after(std::string_view text, std::string_view end, std::size_t from) {
    const auto at = text.find(end, from);
    return at == std::string_view::npos ? text.size() : at + end.size();
}

}  // namespace

std::vector<SqlWord> splitSql(std::string_view text) {
    std::vector<SqlWord> words;
    unsigned line = 1;
    std::size_t at = 0;
    const auto advance = [&](std::size_t to) {
        line += static_cast<unsigned>(std::count(text.begin() + at, text.begin() + to, '\n'));
        at = to;
    };
    while (at < text.size()) {
        const char c = text[at];
        const std::string_view rest = text.substr(at);
        if (rest.starts_with("--")) {
            advance(std::min(text.find('\n', at), text.size()));
        } else if (rest.starts_with("/*")) {
            advance(after(text, "*/", at + 2));
        } else if (c == '\'') {
            words.push_back({"'", line});
            advance(after(text, "'", at + 1));
        } else if (c == '"' || c == '`') {
            const std::size_t end = after(text, std::string_view(&text[at], 1), at + 1);
            const std::size_t length = end - at >= 2 ? end - at - 2 : 0;
            words.push_back({lowercase(std::string(text.substr(at + 1, length))), line});
            advance(end);
        } else if (isWordPart(c)) {
            std::size_t end = at;
            while (end < text.size() && isWordPart(text[end])) ++end;
            words.push_back({lowercase(std::string(text.substr(at, end - at))), line});
            advance(end);
        } else {
            if (std::isspace(static_cast<unsigned char>(c)) == 0) {
                words.push_back({std::string(1, c), line});
            }
            advance(at + 1);
        }
    }
    return words;
}

void joinBrackets(std::vector<SqlWord>& words) {
    std::size_t kept = 0;
    for (std::size_t i = 0; i < words.size(); ++i) {
        const bool bracketed = i + 2 < words.size() && words[i].text == "[" && words[i + 2].text == "]";
        // Déplacer un mot sur lui-même le viderait.
        if (bracketed) i += 1;
        if (kept != i) words[kept] = std::move(words[i]);
        ++kept;
        if (bracketed) i += 1;
    }
    words.resize(kept);
}

}  // namespace dragon_eyes
