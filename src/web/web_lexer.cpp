#include "web/web_lexer.hpp"

#include <algorithm>
#include <cctype>
#include <set>

#include "generic/language.hpp"
#include "util/files.hpp"
#include "web/syntax.hpp"

namespace dragon_eyes {

namespace {

TokenKind kindOf(std::string_view type, std::string_view text) {
    if (type == "number" || type == "integer" || type == "float" ||
        type.find("int_literal") != std::string_view::npos ||
        type.find("integer_literal") != std::string_view::npos ||
        type.find("float_literal") != std::string_view::npos) {
        return TokenKind::Number;
    }
    // « name » : les identifiants de PHP.
    if (type.ends_with("identifier") || type == "name") return TokenKind::Identifier;
    const bool word = !text.empty() && std::isalpha(static_cast<unsigned char>(text[0])) != 0;
    return word ? TokenKind::Keyword : TokenKind::Punctuation;
}

class WebLexer {
public:
    WebLexer(std::string_view source, const generic::Language* language)
        : source_(source), language_(language) {}

    LexedFile run(TSNode root) {
        TSTreeCursor cursor = ts_tree_cursor_new(root);
        // Parcours sans récursion : le code analysé peut être imbriqué à l'extrême.
        for (bool more = true; more;) {
            const TSNode node = ts_tree_cursor_current_node(&cursor);
            if (!take(node) && ts_tree_cursor_goto_first_child(&cursor)) continue;
            while (!ts_tree_cursor_goto_next_sibling(&cursor)) {
                if (!ts_tree_cursor_goto_parent(&cursor)) {
                    more = false;
                    break;
                }
            }
        }
        ts_tree_cursor_delete(&cursor);
        finish();
        return std::move(result_);
    }

private:
    bool isComment(std::string_view type) const {
        return language_ ? language_->comments.contains(type) : type == "comment";
    }

    bool isString(std::string_view type) const {
        if (language_) return language_->strings.contains(type);
        return type == "string" || type == "template_string" || type == "regex" ||
               type == "jsx_text";
    }

    /// Vrai si le nœud est pris en entier : ses enfants sont alors ignorés.
    bool take(TSNode node) {
        const std::string_view type = web::typeOf(node);
        const bool comment = isComment(type);
        const bool string = isString(type);
        const bool whole = comment || string;
        if (!whole && ts_node_child_count(node) > 0) return false;
        const std::string_view text = web::textOf(node, source_);
        if (text.find_first_not_of(" \t\r\n") == std::string_view::npos) return true;
        const unsigned first = web::lineOf(node);
        const unsigned last = web::endLineOf(node);
        if (comment) {
            for (unsigned line = first; line <= last; ++line) commentLines_.insert(line);
            result_.comments.push_back({text, first, last});
            return true;
        }
        const TokenKind kind = string ? TokenKind::String : kindOf(type, text);
        result_.tokens.push_back({text, ts_node_start_byte(node), first, kind});
        // Les accolades seules n'ont pas de contenu : « {/* commentaire */} » en JSX.
        if (text == "{" || text == "}") {
            braceLines_.insert(first);
        } else {
            for (unsigned line = first; line <= last; ++line) codeLines_.insert(line);
        }
        return true;
    }

    void finish() {
        const auto breaks = static_cast<unsigned>(std::ranges::count(source_, '\n'));
        result_.lines = breaks + (!source_.empty() && source_.back() != '\n' ? 1 : 0);
        result_.commentLines = static_cast<unsigned>(std::ranges::count_if(
            commentLines_, [&](unsigned line) { return !codeLines_.contains(line); }));
        for (const unsigned line : braceLines_) {
            if (!commentLines_.contains(line)) codeLines_.insert(line);
        }
        result_.codeLines = static_cast<unsigned>(codeLines_.size());
    }

    std::string_view source_;
    const generic::Language* language_;
    std::set<unsigned> codeLines_;
    std::set<unsigned> braceLines_;
    std::set<unsigned> commentLines_;
    LexedFile result_;
};

}  // namespace

LexedFile lexFile(std::string_view path, std::string_view source) {
    const generic::Language* language = generic::languageOf(fromUtf8(path));
    if (!language && !isWebFile(fromUtf8(path))) return lex(source);
    const web::Tree tree =
        language ? web::parseWith(language->grammar, source) : web::parse(path, source);
    if (!tree) return {};
    return WebLexer(source, language).run(ts_tree_root_node(tree.get()));
}

}  // namespace dragon_eyes
