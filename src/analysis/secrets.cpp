#include "analysis/secrets.hpp"

#include <algorithm>
#include <array>
#include <cctype>

#include "analysis/rules.hpp"
#include "util/files.hpp"
#include "util/lexer.hpp"
#include "web/web_lexer.hpp"

namespace dragon_eyes {

namespace {

bool isAlnum(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0;
}

/// Valeur manifestement fictive, ou complétée à l'exécution.
bool isPlaceholder(std::string_view text) {
    const std::string value = lowercase(std::string(text));
    return std::ranges::any_of(
        std::array{"example", "xxxx", "changeme", "change_me", "your", "placeholder", "dummy",
                   "****", "....", "1234567890", "<", "{", "$", "%"},
        [&](const char* word) { return value.find(word) != std::string::npos; });
}

/// Jetons reconnaissables à leur préfixe, suivi d'au moins `length` caractères.
struct TokenShape {
    std::string_view prefix;
    std::size_t length;
    const char* kind;
};

constexpr std::array kShapes{
    TokenShape{"AKIA", 16, "clé d'accès AWS"},
    TokenShape{"ASIA", 16, "clé d'accès AWS"},
    TokenShape{"AIza", 35, "clé d'API Google"},
    TokenShape{"ghp_", 36, "jeton GitHub"},
    TokenShape{"gho_", 36, "jeton GitHub"},
    TokenShape{"ghs_", 36, "jeton GitHub"},
    TokenShape{"ghu_", 36, "jeton GitHub"},
    TokenShape{"github_pat_", 40, "jeton GitHub"},
    TokenShape{"glpat-", 20, "jeton GitLab"},
    TokenShape{"xoxb-", 20, "jeton Slack"},
    TokenShape{"xoxp-", 20, "jeton Slack"},
    TokenShape{"sk_live_", 20, "clé secrète Stripe"},
    TokenShape{"rk_live_", 20, "clé secrète Stripe"},
    TokenShape{"sk-ant-", 30, "clé d'API Anthropic"},
    TokenShape{"sk-proj-", 30, "clé d'API OpenAI"},
    TokenShape{"npm_", 36, "jeton npm"},
};

bool hasShape(std::string_view text, const TokenShape& shape) {
    const auto at = text.find(shape.prefix);
    // Au milieu d'un mot, le préfixe est une coïncidence.
    if (at == std::string_view::npos || (at > 0 && isAlnum(text[at - 1]))) return false;
    const std::string_view tail = text.substr(at + shape.prefix.size());
    const auto end =
        std::ranges::find_if_not(tail, [](char c) { return isAlnum(c) || c == '_' || c == '-'; });
    return static_cast<std::size_t>(end - tail.begin()) >= shape.length;
}

/// protocole://utilisateur:motdepasse@hôte
bool hasUrlPassword(std::string_view text) {
    const auto scheme = text.find("://");
    if (scheme == std::string_view::npos) return false;
    const std::string_view rest = text.substr(scheme + 3);
    const std::string_view authority = rest.substr(0, rest.find('/'));
    const auto at = authority.find('@');
    const auto colon = authority.find(':');
    return at != std::string_view::npos && colon != std::string_view::npos && colon + 1 < at;
}

/// « Server=...;Password=... » : chaîne de connexion à une base de données.
bool hasConnectionPassword(std::string_view text) {
    const std::string lower = lowercase(std::string(text));
    if (lower.find(';') == std::string::npos) return false;
    constexpr std::array<std::string_view, 2> keys{"password=", "pwd="};
    return std::ranges::any_of(keys, [&](std::string_view key) {
        const auto at = lower.find(key);
        if (at == std::string::npos) return false;
        const auto start = at + key.size();
        constexpr std::size_t kShortest = 3;
        return std::min(lower.find(';', start), lower.size()) - start >= kShortest;
    });
}

std::string_view contentOf(std::string_view literal) {
    const auto first = literal.find_first_of("\"'`");
    if (first == std::string_view::npos) return {};
    const auto last = literal.rfind(literal[first]);
    if (last <= first) return {};
    return literal.substr(first + 1, last - first - 1);
}

/// Vrai si `tokens[name]` suit un type : `std::string nom(` déclare, `nom(` appelle.
bool isDeclared(const std::vector<Token>& tokens, std::size_t name) {
    if (name == 0) return false;
    const Token& before = tokens[name - 1];
    if (before.text == "return") return false;
    return before.kind == TokenKind::Identifier || before.kind == TokenKind::Keyword ||
           before.text == ">" || before.text == "*" || before.text == "&";
}

/// Signe qui peut séparer un nom de sa valeur sans rien dire de plus.
bool isNeutral(const Token& token) {
    return token.text == "[" || token.text == "]" || token.kind == TokenKind::Number;
}

bool isAssignment(const Token& token) {
    // « := » en Go, « => » dans un tableau PHP.
    return token.text == "=" || token.text == "{" || token.text == ":=" || token.text == "=>";
}

/// Variable qui reçoit le littéral, ou lui est comparée : `nom = "..."`, `nom[] = "..."`,
/// `nom{"..."}`, `type nom("...")`, `nom == "..."`. Hors C et C++, aussi `nom: "..."` et
/// `nom: type = "..."`.
std::string_view receiverOf(const std::vector<Token>& tokens, std::size_t literal, bool web) {
    bool assigned = false;
    bool called = false;
    // « nom: "..." » ne se lit ainsi qu'en web.
    const std::string_view colon = web ? ":" : "";
    for (std::size_t i = literal; i-- > 0;) {
        const Token& token = tokens[i];
        if (assigned && i > 1 && tokens[i - 1].text == colon) {
            --i;  // Annotation de type : le nom précède les deux-points.
            continue;
        }
        if (token.text == colon && !assigned) {
            assigned = true;
            continue;
        }
        if (token.kind == TokenKind::Identifier) {
            return assigned || (called && isDeclared(tokens, i)) ? token.text : std::string_view{};
        }
        if (isAssignment(token)) {
            assigned = true;
        } else if (token.text == "(") {
            called = true;
        } else if (!isNeutral(token)) {
            return {};
        }
    }
    return {};
}

void secretRule(const RuleContext& context) {
    for (const auto& file : context.project().files) {
        const LexedFile lexed = lexFile(file.path, context.source(file.path));
        const bool web = !isNativeFile(fromUtf8(file.path));
        // Les tests utilisent volontiers de faux secrets.
        const Severity severity = isAuxiliary(file.path) ? Severity::Info : Severity::Error;
        for (std::size_t i = 0; i < lexed.tokens.size(); ++i) {
            if (lexed.tokens[i].kind != TokenKind::String) continue;
            const std::string_view value = contentOf(lexed.tokens[i].text);
            std::string found = secretKind(value);
            if (found.empty() && looksSecret(value)) {
                const std::string_view name = receiverOf(lexed.tokens, i, web);
                if (namesSecret(name)) found = "valeur de « " + std::string(name) + " »";
            }
            if (found.empty()) continue;
            // La valeur n'est jamais recopiée : un rapport se partage.
            context.report(severity, {file.path, lexed.tokens[i].line, 1},
                           "Secret écrit en clair dans le code : " + found,
                           "Le révoquer, puis le lire depuis l'environnement ou un coffre : "
                           "l'effacer ne suffit pas, l'historique Git le garde");
        }
    }
}

}  // namespace

std::string secretKind(std::string_view text) {
    if (text.find("-----BEGIN") != std::string_view::npos &&
        text.find("PRIVATE KEY-----") != std::string_view::npos) {
        return "clé privée";
    }
    if (isPlaceholder(text)) return {};
    for (const TokenShape& shape : kShapes) {
        if (hasShape(text, shape)) return shape.kind;
    }
    constexpr std::size_t kShortestJwt = 60;
    if (text.starts_with("eyJ") && text.size() >= kShortestJwt &&
        std::ranges::count(text, '.') == 2) {
        return "jeton JWT";
    }
    if (hasUrlPassword(text)) return "mot de passe dans une URL";
    if (hasConnectionPassword(text)) return "mot de passe d'une chaîne de connexion";
    return {};
}

bool looksSecret(std::string_view value) {
    constexpr std::size_t kShortest = 5;
    if (value.size() < kShortest || isPlaceholder(value)) return false;
    bool letter = false;
    bool other = false;
    for (const char c : value) {
        const auto byte = static_cast<unsigned char>(c);
        if (std::isspace(byte) != 0) return false;
        if (std::isalpha(byte) != 0) {
            letter = true;
        } else if (std::string_view("_-./:").find(c) == std::string_view::npos) {
            other = true;
        }
    }
    // `accessToken` ou `user_password` sont des noms ; un secret contient chiffres ou symboles.
    return letter && other;
}

void addSecretRule(RuleSet& rules) {
    addRule(rules,
            {"security-hardcoded-secret", "Mot de passe, clé ou jeton écrit dans le code",
             Category::Security, Severity::Error},
            secretRule);
}

}  // namespace dragon_eyes
