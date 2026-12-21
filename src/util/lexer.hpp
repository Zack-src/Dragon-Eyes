// Découpage lexical léger du C/C++ : comptage de lignes, garde d'inclusion et détection
// de duplications. Il ne remplace pas l'AST, fourni par libclang.
#pragma once

#include <cstddef>
#include <string_view>
#include <vector>

namespace dragon_eyes {

enum class TokenKind { Identifier, Keyword, Number, String, Punctuation };

struct Token {
    std::string_view text;  ///< Vue sur la source passée à lex().
    std::size_t offset = 0;
    unsigned line = 0;
    TokenKind kind = TokenKind::Punctuation;
};

struct Comment {
    std::string_view text;
    unsigned line = 0;
    unsigned endLine = 0;
};

struct LexedFile {
    std::vector<Token> tokens;
    std::vector<Comment> comments;
    unsigned lines = 0;
    unsigned codeLines = 0;
    unsigned commentLines = 0;  ///< Lignes portant un commentaire sans code.
    bool hasIncludeGuard = false;
};

LexedFile lex(std::string_view source);

}  // namespace dragon_eyes
