#include "util/lexer.hpp"

#include <algorithm>
#include <cctype>
#include <string>
#include <unordered_set>

namespace dragon_eyes {

namespace {

const std::unordered_set<std::string_view>& keywords() {
    static const std::unordered_set<std::string_view> set{
        "auto",      "bool",     "break",   "case",     "catch",   "char",     "class",  "const",
        "continue",  "default",  "delete",  "do",       "double",  "else",     "enum",   "extern",
        "false",     "float",    "for",     "goto",     "if",      "inline",   "int",    "long",
        "namespace", "new",      "nullptr", "operator", "private", "public",   "return", "short",
        "signed",    "sizeof",   "static",  "struct",   "switch",  "template", "this",   "throw",
        "true",      "try",      "typedef", "typename", "union",   "unsigned", "using",  "virtual",
        "void",      "volatile", "while"};
    return set;
}

bool isIdentifierStart(char c) {
    return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_' || (c & 0x80) != 0;
}

bool isIdentifierPart(char c) {
    return isIdentifierStart(c) || std::isdigit(static_cast<unsigned char>(c)) != 0;
}

class Lexer {
public:
    explicit Lexer(std::string_view source) : source_(source) {}

    LexedFile run() {
        if (source_.starts_with("\xEF\xBB\xBF")) position_ = 3;
        while (position_ < source_.size()) step();
        finish();
        return std::move(result_);
    }

private:
    char peek(std::size_t ahead = 0) const {
        return position_ + ahead < source_.size() ? source_[position_ + ahead] : '\0';
    }

    void step() {
        const char c = peek();
        if (c == '\n') {
            ++line_;
            ++position_;
        } else if (std::isspace(static_cast<unsigned char>(c)) != 0) {
            ++position_;
        } else if (c == '/' && peek(1) == '/') {
            comment(lineCommentEnd());
        } else if (c == '/' && peek(1) == '*') {
            const auto end = source_.find("*/", position_ + 2);
            comment(end == std::string_view::npos ? source_.size() : end + 2);
        } else if (isIdentifierStart(c)) {
            identifier();
        } else if (std::isdigit(static_cast<unsigned char>(c)) != 0) {
            number();
        } else if (c == '"' || c == '\'') {
            emit(TokenKind::String, quotedEnd(position_));
        } else {
            emit(TokenKind::Punctuation, position_ + 1);
        }
    }

    std::size_t lineCommentEnd() const {
        std::size_t end = position_;
        while (true) {
            end = source_.find('\n', end);
            if (end == std::string_view::npos) return source_.size();
            std::size_t last = end;
            if (last > 0 && source_[last - 1] == '\r') --last;
            if (last == 0 || source_[last - 1] != '\\') return end;
            ++end;  // Commentaire prolongé par '\'.
        }
    }

    std::size_t quotedEnd(std::size_t start) const {
        const char quote = source_[start];
        std::size_t i = start + 1;
        while (i < source_.size() && source_[i] != quote && source_[i] != '\n') {
            i += source_[i] == '\\' ? 2 : 1;
        }
        if (i < source_.size() && source_[i] == quote) ++i;
        return std::min(i, source_.size());
    }

    void identifier() {
        std::size_t end = position_;
        while (end < source_.size() && isIdentifierPart(source_[end])) ++end;
        const auto text = source_.substr(position_, end - position_);
        if (end < source_.size() && source_[end] == '"') {
            if (text == "R" || text == "LR" || text == "uR" || text == "UR" || text == "u8R") {
                emit(TokenKind::String, rawStringEnd(end));
                return;
            }
            if (text == "L" || text == "u" || text == "U" || text == "u8") {
                emit(TokenKind::String, quotedEnd(end));
                return;
            }
        }
        emit(keywords().contains(text) ? TokenKind::Keyword : TokenKind::Identifier, end);
    }

    std::size_t rawStringEnd(std::size_t quote) const {
        const auto open = source_.find('(', quote);
        if (open == std::string_view::npos) return source_.size();
        const std::string closing =
            ")" + std::string(source_.substr(quote + 1, open - quote - 1)) + "\"";
        const auto end = source_.find(closing, open);
        return end == std::string_view::npos ? source_.size() : end + closing.size();
    }

    void number() {
        std::size_t end = position_;
        while (end < source_.size() && (isIdentifierPart(source_[end]) || source_[end] == '.' ||
                                        (source_[end] == '\'' && end + 1 < source_.size() &&
                                         isIdentifierPart(source_[end + 1])))) {
            ++end;
        }
        emit(TokenKind::Number, end);
    }

    void emit(TokenKind kind, std::size_t end) {
        const auto text = source_.substr(position_, end - position_);
        result_.tokens.push_back({text, position_, line_, kind});
        markLines(codeLines_, text);
        position_ = end;
    }

    void comment(std::size_t end) {
        const auto text = source_.substr(position_, end - position_);
        const unsigned first = line_;
        markLines(commentLines_, text);
        result_.comments.push_back({text, first, line_});
        position_ = end;
    }

    void markLines(std::unordered_set<unsigned>& lines, std::string_view text) {
        lines.insert(line_);
        for (const char c : text) {
            if (c == '\n') lines.insert(++line_);
        }
    }

    void finish() {
        const bool openLine = !source_.empty() && source_.back() != '\n';
        result_.lines = line_ - 1 + (openLine ? 1 : 0);
        result_.codeLines = static_cast<unsigned>(codeLines_.size());
        result_.commentLines = static_cast<unsigned>(std::ranges::count_if(
            commentLines_, [&](unsigned line) { return !codeLines_.contains(line); }));
        result_.hasIncludeGuard = detectGuard();
    }

    bool detectGuard() const {
        const auto& t = result_.tokens;
        for (std::size_t i = 0; i + 2 < t.size(); ++i) {
            if (t[i].text == "#" && t[i + 1].text == "pragma" && t[i + 2].text == "once") {
                return true;
            }
        }
        return t.size() > 5 && t[0].text == "#" && (t[1].text == "ifndef" || t[1].text == "if") &&
               std::any_of(
                   t.begin() + 2,
                   t.begin() + std::min<std::ptrdiff_t>(12, static_cast<std::ptrdiff_t>(t.size())),
                   [](const Token& token) { return token.text == "define"; });
    }

    std::string_view source_;
    std::size_t position_ = 0;
    unsigned line_ = 1;
    std::unordered_set<unsigned> codeLines_;
    std::unordered_set<unsigned> commentLines_;
    LexedFile result_;
};

}  // namespace

LexedFile lex(std::string_view source) {
    return Lexer(source).run();
}

}  // namespace dragon_eyes
