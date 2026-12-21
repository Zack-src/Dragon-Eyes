// Mauvaises pratiques reconnaissables au nom de l'API employée.
//
// Sauf pour les résultats ignorés, ces règles lisent le texte plutôt que l'AST : elles fonctionnent
// même si les en-têtes d'OpenSSL, de curl ou de Windows manquent, et dans le code réservé à un
// autre système.
#include <algorithm>
#include <array>
#include <map>
#include <set>

#include "analysis/rules.hpp"
#include "util/files.hpp"
#include "util/lexer.hpp"
#include "web/web_lexer.hpp"

namespace dragon_eyes {

namespace {

using Tokens = std::vector<Token>;

bool follows(const Tokens& tokens, std::size_t index, std::string_view text) {
    return index + 1 < tokens.size() && tokens[index + 1].text == text;
}

// --- Cryptographie --------------------------------------------------------------------

constexpr const char* kBrokenHash = "empreinte cassée, des collisions se fabriquent";
constexpr const char* kBrokenCipher = "chiffrement cassé";
constexpr const char* kEcb = "le mode ECB laisse voir les motifs du message";

/// Ce qui est reproché à cette fonction ou constante. Nul si elle est sûre ou inconnue.
const char* weaknessOf(std::string_view name) {
    static const std::set<std::string_view> hashes{"MD2",
                                                   "MD4",
                                                   "MD5",
                                                   "SHA1",
                                                   "MD4_Init",
                                                   "MD5_Init",
                                                   "SHA1_Init",
                                                   "EVP_md4",
                                                   "EVP_md5",
                                                   "EVP_sha1",
                                                   "CC_MD5",
                                                   "CC_SHA1",
                                                   "mbedtls_md5",
                                                   "mbedtls_sha1",
                                                   "BCRYPT_MD2_ALGORITHM",
                                                   "BCRYPT_MD4_ALGORITHM",
                                                   "BCRYPT_MD5_ALGORITHM",
                                                   "BCRYPT_SHA1_ALGORITHM",
                                                   "CALG_MD2",
                                                   "CALG_MD4",
                                                   "CALG_MD5",
                                                   "CALG_SHA1"};
    static const std::set<std::string_view> ciphers{
        "RC4",      "RC4_set_key", "EVP_rc4", "BCRYPT_DES_ALGORITHM", "BCRYPT_RC4_ALGORITHM",
        "CALG_DES", "CALG_RC2",    "CALG_RC4"};
    static const std::set<std::string_view> ecb{"AES_ecb_encrypt", "BCRYPT_CHAIN_MODE_ECB"};
    if (hashes.contains(name)) return kBrokenHash;
    if (ciphers.contains(name) || name.starts_with("EVP_des_") || name.starts_with("DES_")) {
        return kBrokenCipher;
    }
    const bool isEcb = ecb.contains(name) || (name.starts_with("EVP_") && name.ends_with("_ecb"));
    if (isEcb) return kEcb;
    return name == "RAND_pseudo_bytes" ? "aléa prévisible" : nullptr;
}

/// Une constante compte dès qu'elle est citée, une fonction seulement si elle est appelée.
bool isConstant(std::string_view name) {
    return name.starts_with("BCRYPT_") || name.starts_with("CALG_");
}

void weakCryptoRule(const RuleContext& context) {
    std::set<std::string_view> own;  // Le projet peut avoir sa fonction DES_... à lui.
    std::set<std::pair<std::string_view, unsigned>> declarations;
    for (const auto& function : context.project().functions) {
        if (function.isDefinition)
            own.insert(function.name);
        else
            declarations.emplace(function.location.file, function.location.line);
    }
    for (const auto& file : context.project().files) {
        const LexedFile lexed = lexFile(file.path, context.source(file.path));
        for (std::size_t i = 0; i < lexed.tokens.size(); ++i) {
            const Token& token = lexed.tokens[i];
            if (token.kind != TokenKind::Identifier) continue;
            const char* weakness = weaknessOf(token.text);
            if (weakness == nullptr) continue;
            const bool called = follows(lexed.tokens, i, "(") && !own.contains(token.text) &&
                                !declarations.contains({file.path, token.line});
            if (!called && !isConstant(token.text)) continue;
            context.report({file.path, token.line, 1}, std::string(token.text) + " : " + weakness,
                           "SHA-256 ou mieux pour une empreinte, AES-GCM ou ChaCha20-Poly1305 pour "
                           "chiffrer, Argon2 ou bcrypt pour un mot de passe");
        }
    }
}

// --- Aléa -----------------------------------------------------------------------------

/// Mots d'un identifiant : « makeSessionToken » et « make_session_token » en ont trois.
std::set<std::string> wordsOf(const std::string& identifier) {
    std::set<std::string> words;
    std::string word;
    const auto isUpper = [](char c) { return c >= 'A' && c <= 'Z'; };
    const auto flush = [&] {
        if (!word.empty()) words.insert(lowercase(word));
        word.clear();
    };
    for (const char c : identifier) {
        const bool startsWord = isUpper(c) && !word.empty() && !isUpper(word.back());
        if (c == '_' || startsWord) flush();
        if (c != '_') word += c;
    }
    flush();
    return words;
}

bool makesSecret(const FunctionInfo& function) {
    static const std::set<std::string> secrets{"token",  "password", "salt", "nonce",
                                               "secret", "session",  "otp",  "iv"};
    return std::ranges::any_of(wordsOf(function.name),
                               [](const std::string& word) { return secrets.contains(word); });
}

void predictableRandomRule(const RuleContext& context) {
    static const std::set<std::string_view> generators{
        "rand",        "drand48",      "mt19937",  "mt19937_64",
        "minstd_rand", "minstd_rand0", "ranlux24", "default_random_engine"};
    for (const auto& function : context.project().functions) {
        if (!function.isDefinition || !makesSecret(function)) continue;
        const std::string_view source = context.source(function.location.file);
        if (function.endOffset > source.size() || function.startOffset > function.endOffset) {
            continue;
        }
        const LexedFile body =
            lexFile(function.location.file,
                    source.substr(function.startOffset, function.endOffset - function.startOffset));
        const auto generator = std::ranges::find_if(body.tokens, [](const Token& token) {
            return token.kind == TokenKind::Identifier && generators.contains(token.text);
        });
        if (generator == body.tokens.end()) continue;
        context.report(
            function.location,
            function.name + "() tire une valeur secrète de " + std::string(generator->text) +
                ", dont la suite se devine",
            "Utiliser l'aléa du système : BCryptGenRandom(), getrandom() ou RAND_bytes()",
            function.id);
    }
}

// --- TLS ------------------------------------------------------------------------------

/// Réglage dangereux seulement avec cette valeur : `NOM, 0` ou `nom(false`.
struct UnsafeSetting {
    std::string_view name;
    std::string_view separator;
    std::set<std::string_view> values;
};

bool disablesCheck(const Tokens& tokens, std::size_t i) {
    static const std::array settings{
        UnsafeSetting{"CURLOPT_SSL_VERIFYPEER", ",", {"0", "0L", "false", "FALSE"}},
        UnsafeSetting{"CURLOPT_SSL_VERIFYHOST", ",", {"0", "0L", "false", "FALSE"}},
        UnsafeSetting{"enable_server_certificate_verification", "(", {"false"}},
        UnsafeSetting{"ignoreSslErrors", "(", {")"}},
        UnsafeSetting{"rejectUnauthorized", ":", {"false"}},
    };
    static const std::set<std::string_view> always{"SSL_VERIFY_NONE",
                                                   "verify_none",
                                                   "VerifyNone",
                                                   "MBEDTLS_SSL_VERIFY_NONE",
                                                   "SECURITY_FLAG_IGNORE_UNKNOWN_CA",
                                                   "SECURITY_FLAG_IGNORE_CERT_CN_INVALID",
                                                   "SECURITY_FLAG_IGNORE_CERT_DATE_INVALID",
                                                   "SECURITY_FLAG_IGNORE_ALL_CERT_ERRORS"};
    if (always.contains(tokens[i].text)) return true;
    return std::ranges::any_of(settings, [&](const UnsafeSetting& setting) {
        return tokens[i].text == setting.name && follows(tokens, i, setting.separator) &&
               i + 2 < tokens.size() && setting.values.contains(tokens[i + 2].text);
    });
}

void disabledTlsRule(const RuleContext& context) {
    static const std::set<std::string_view> obsolete{
        "SSLv2_method",           "SSLv3_method",          "TLSv1_method",
        "TLSv1_1_method",         "TLSv1_client_method",   "TLSv1_1_client_method",
        "CURL_SSLVERSION_SSLv2",  "CURL_SSLVERSION_SSLv3", "CURL_SSLVERSION_TLSv1_0",
        "CURL_SSLVERSION_TLSv1_1"};
    for (const auto& file : context.project().files) {
        const LexedFile lexed = lexFile(file.path, context.source(file.path));
        for (std::size_t i = 0; i < lexed.tokens.size(); ++i) {
            const Token& token = lexed.tokens[i];
            if (token.kind != TokenKind::Identifier) continue;
            const Location location{file.path, token.line, 1};
            if (disablesCheck(lexed.tokens, i)) {
                context.report(location,
                               std::string(token.text) +
                                   " : certificat non vérifié, n'importe qui peut se faire passer "
                                   "pour le serveur",
                               "Garder la vérification, et fournir le certificat racine au besoin");
            } else if (obsolete.contains(token.text)) {
                context.report(Severity::Warning, location,
                               std::string(token.text) + " : version de TLS obsolète et attaquable",
                               "Exiger TLS 1.2 au minimum");
            }
        }
    }
}

/// Hôte d'une adresse http:// réellement jointe par le réseau, ou vide.
std::string cleartextHost(std::string_view literal) {
    constexpr std::string_view kScheme = "http://";
    const auto at = literal.find(kScheme);
    // L'adresse doit ouvrir la chaîne, quel que soit son guillemet.
    if (at == std::string_view::npos || at == 0 ||
        std::string_view("\"'`").find(literal[at - 1]) == std::string_view::npos) {
        return {};
    }
    const std::string_view rest = literal.substr(at + kScheme.size());
    const std::string host = lowercase(std::string(rest.substr(0, rest.find_first_of("/:?\"'`"))));
    if (host.find('.') == std::string::npos) return {};  // localhost, nom calculé...
    // Une liste d'origines qui admet aussi la version chiffrée, comme dans une règle CSP.
    const std::string_view address = rest.substr(0, rest.find_first_of(" \"'`"));
    if (literal.find("https://" + std::string(address)) != std::string_view::npos) return {};
    // Adresses locales, exemples, et identifiants XML qui ne sont jamais téléchargés.
    const bool harmless =
        std::ranges::any_of(std::array{"127.", "0.0.0.0", "10.", "192.168.", "schemas.", "ns."},
                            [&](const char* prefix) { return host.starts_with(prefix); }) ||
        std::ranges::any_of(std::array{".local", ".internal", ".test", ".example", "example.com", "example.org",
                                       "w3.org", "purl.org", "json-schema.org", "xmlsoap.org"},
                            [&](const char* suffix) { return host.ends_with(suffix); });
    return harmless ? std::string{} : host;
}

void cleartextUrlRule(const RuleContext& context) {
    for (const auto& file : context.project().files) {
        if (isAuxiliary(file.path)) continue;
        const LexedFile lexed = lexFile(file.path, context.source(file.path));
        for (const Token& token : lexed.tokens) {
            if (token.kind != TokenKind::String) continue;
            const std::string host = cleartextHost(token.text);
            if (host.empty()) continue;
            context.report({file.path, token.line, 1},
                           "Échange en clair avec " + host + " : lisible et modifiable en chemin",
                           "Utiliser https://");
        }
    }
}

// --- Résultats ignorés ----------------------------------------------------------------

struct CheckedFunction {
    Severity severity;
    const char* consequence;
};

const std::map<std::string, CheckedFunction>& checkedFunctions() {
    using enum Severity;
    constexpr const char* kPrivileges = "en cas d'échec, le programme garde ses privilèges";
    constexpr const char* kPartial = "une lecture ou écriture partielle passe inaperçue";
    constexpr const char* kUnset = "les variables peuvent rester non remplies";
    constexpr const char* kProtection = "la protection demandée peut ne pas être en place";
    static const std::map<std::string, CheckedFunction> table{
        {"setuid", {Error, kPrivileges}},
        {"setgid", {Error, kPrivileges}},
        {"seteuid", {Error, kPrivileges}},
        {"setegid", {Error, kPrivileges}},
        {"setreuid", {Error, kPrivileges}},
        {"setregid", {Error, kPrivileges}},
        {"setresuid", {Error, kPrivileges}},
        {"setresgid", {Error, kPrivileges}},
        {"setgroups", {Error, kPrivileges}},
        {"RevertToSelf", {Error, kPrivileges}},
        {"ImpersonateLoggedOnUser", {Error, "en cas d'échec, l'identité ne change pas"}},
        {"chroot", {Error, "en cas d'échec, le programme n'est pas isolé"}},
        {"realloc", {Error, "le nouveau bloc est perdu, l'ancien n'est plus valable"}},
        {"mprotect", {Warning, kProtection}},
        {"VirtualProtect", {Warning, kProtection}},
        {"read", {Warning, kPartial}},
        {"write", {Warning, kPartial}},
        {"fread", {Warning, kPartial}},
        {"ReadFile", {Warning, kPartial}},
        {"WriteFile", {Warning, kPartial}},
        {"scanf", {Warning, kUnset}},
        {"fscanf", {Warning, kUnset}},
        {"sscanf", {Warning, kUnset}},
        {"fgets", {Warning, "en fin de fichier, le tampon garde son ancien contenu"}},
        {"pipe", {Warning, "les descripteurs peuvent être invalides"}},
        {"ftruncate", {Warning, "le fichier peut garder son ancienne taille"}},
        {"async", {Warning, "détruit aussitôt, le std::future attend la fin de la tâche"}},
    };
    return table;
}

void ignoredResultRule(const RuleContext& context) {
    std::set<std::pair<std::string, unsigned>> reported;
    for (const auto& function : context.project().functions) {
        for (const auto& call : function.calls) {
            if (!call.external || !call.discarded) continue;
            std::string name = call.calleeName;
            if (name.starts_with("std::")) name.erase(0, 5);
            const auto entry = checkedFunctions().find(name);
            if (entry == checkedFunctions().end()) continue;
            reported.emplace(call.location.file, call.location.line);
            context.report(entry->second.severity, call.location,
                           "Résultat de " + name + "() ignoré : " + entry->second.consequence,
                           "Tester la valeur de retour", function.id);
        }
    }
    // Les autres fonctions marquées [[nodiscard]] par leur auteur, vues par clang.
    for (const auto& diagnostic : context.project().diagnostics) {
        if (diagnostic.flag != kUnusedResultFlag) continue;
        if (!reported.emplace(diagnostic.location.file, diagnostic.location.line).second) continue;
        context.report(diagnostic.location, diagnostic.message, "Tester la valeur de retour");
    }
}

}  // namespace

void addPracticeRules(RuleSet& rules) {
    using enum Category;
    using enum Severity;
    addRule(rules,
            {"security-weak-crypto", "Algorithme cryptographique dépassé", Security, Warning},
            weakCryptoRule);
    addRule(rules,
            {"security-predictable-random", "Valeur secrète tirée d'un générateur prévisible",
             Security, Error},
            predictableRandomRule);
    addRule(rules,
            {"security-disabled-tls", "Vérification TLS désactivée ou version obsolète", Security,
             Error},
            disabledTlsRule);
    addRule(rules, {"security-cleartext-url", "Adresse http:// non chiffrée", Security, Info},
            cleartextUrlRule);
    addRule(rules, {"bug-ignored-result", "Échec possible jamais testé", Bug, Warning},
            ignoredResultRule);
}

}  // namespace dragon_eyes
