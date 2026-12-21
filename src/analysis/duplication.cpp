// Détection de duplications entre corps de fonctions.
//
// Identifiants et littéraux sont normalisés : une copie dont on a renommé les variables
// reste détectée. Une empreinte glissante trouve les candidats, étendus ensuite au maximum.
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <set>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "analysis/rules.hpp"
#include "util/lexer.hpp"
#include "web/web_lexer.hpp"

namespace dragon_eyes {

namespace {

struct NormalToken {
    std::uint64_t value = 0;
    unsigned line = 0;
    std::size_t offset = 0;  ///< Dans le fichier.
};

struct Body {
    const FunctionInfo* function = nullptr;
    std::vector<NormalToken> tokens;
};

std::uint64_t normalize(const Token& token) {
    switch (token.kind) {
        case TokenKind::Identifier: return 1;
        case TokenKind::Number: return 2;
        case TokenKind::String: return 3;
        default: return std::hash<std::string_view>{}(token.text) | 4U;
    }
}

bool isTestScaffold(const std::string& name) {
    return std::ranges::any_of(
        std::array{"describe(", "beforeEach(", "afterEach(", "beforeAll(", "afterAll("},
        [&](const char* prefix) { return name.starts_with(prefix); });
}

std::vector<Body> collectBodies(const RuleContext& context, std::size_t window) {
    std::unordered_map<std::string, LexedFile> files;
    std::vector<Body> bodies;
    for (const auto& function : context.project().functions) {
        // Suites et préparations de tests se ressemblent par nature ; chaque test reste comparé.
        if (!function.isDefinition || isTestScaffold(function.name)) continue;
        const auto [file, inserted] = files.try_emplace(function.location.file);
        if (inserted) file->second = lexFile(function.location.file, context.source(function.location.file));
        const auto& tokens = file->second.tokens;
        Body body{&function, {}};
        for (auto it = std::ranges::lower_bound(tokens, function.startOffset, {}, &Token::offset);
             it != tokens.end() && it->offset < function.endOffset; ++it) {
            body.tokens.push_back({normalize(*it), it->line, it->offset});
        }
        if (body.tokens.size() >= window) bodies.push_back(std::move(body));
    }
    return bodies;
}

struct Position {
    std::size_t body = 0;
    std::size_t offset = 0;
};

/// Une suite monotone (longue liste d'initialisation) n'est pas de la logique dupliquée.
bool isVaried(const Body& body, std::size_t offset, std::size_t length) {
    constexpr std::size_t kMinimumDistinct = 12;
    std::set<std::uint64_t> distinct;
    for (std::size_t i = offset; i < offset + length; ++i) distinct.insert(body.tokens[i].value);
    return distinct.size() >= kMinimumDistinct;
}

class CloneFinder {
public:
    CloneFinder(const RuleContext& context, std::vector<Body> bodies, std::size_t window)
        : context_(context),
          bodies_(std::move(bodies)),
          window_(window),
          minimumLines_(context.number("lines", 8)) {}

    void run() {
        for (std::size_t body = 0; body < bodies_.size(); ++body) scan(body);
    }

private:
    void scan(std::size_t index) {
        constexpr std::uint64_t kBase = 1099511628211ULL;
        const auto& tokens = bodies_[index].tokens;
        std::uint64_t leading = 1;
        for (std::size_t i = 1; i < window_; ++i) leading *= kBase;

        std::uint64_t hash = 0;
        std::size_t reportedUntil = 0;
        for (std::size_t end = 0; end < tokens.size(); ++end) {
            if (end >= window_) hash -= tokens[end - window_].value * leading;
            hash = hash * kBase + tokens[end].value;
            if (end + 1 < window_) continue;
            const Position here{index, end + 1 - window_};
            const auto [slot, inserted] = seen_.try_emplace(hash, here);
            if (inserted || here.offset < reportedUntil) continue;
            const std::size_t length = matchLength(slot->second, here);
            if (length < window_ || !isVaried(bodies_[index], here.offset, length)) continue;
            // Une table tient en peu de lignes denses : la factoriser n'apporterait rien.
            const unsigned lines = tokens[here.offset + length - 1].line - tokens[here.offset].line;
            if (lines + 1 < minimumLines_) continue;
            report(slot->second, here, length);
            reportedUntil = here.offset + length;
        }
    }

    std::size_t matchLength(Position a, Position b) const {
        const auto& left = bodies_[a.body].tokens;
        const auto& right = bodies_[b.body].tokens;
        // Les extraits ne doivent pas se chevaucher : même fonction, ou fonction d'une classe
        // locale, contenue dans celle qui l'entoure.
        const bool sameFile =
            bodies_[a.body].function->location.file == bodies_[b.body].function->location.file;
        const std::size_t startA = left[a.offset].offset;
        const std::size_t startB = right[b.offset].offset;
        const auto overlaps = [&](std::size_t length) {
            return sameFile && (startA <= startB ? left[a.offset + length].offset >= startB
                                                 : right[b.offset + length].offset >= startA);
        };
        std::size_t length = 0;
        while (a.offset + length < left.size() && b.offset + length < right.size() &&
               !overlaps(length) &&
               left[a.offset + length].value == right[b.offset + length].value) {
            ++length;
        }
        return length;
    }

    /// Une fonction et celle qui la contient voient la même copie : une fois suffit.
    bool alreadyReported(const Body& body, std::size_t first, std::size_t last) {
        const std::size_t from = body.tokens[first].offset;
        const std::size_t to = body.tokens[last].offset;
        auto& ranges = reported_[body.function->location.file];
        const bool covered = std::ranges::any_of(ranges, [&](const auto& range) {
            return range.first <= from && to <= range.second;
        });
        if (!covered) ranges.emplace_back(from, to);
        return covered;
    }

    void report(Position original, Position copy, std::size_t length) {
        const Body& first = bodies_[original.body];
        const Body& second = bodies_[copy.body];
        if (alreadyReported(second, copy.offset, copy.offset + length - 1)) return;
        const unsigned start = second.tokens[copy.offset].line;
        const unsigned end = second.tokens[copy.offset + length - 1].line;
        context_.report({second.function->location.file, start, 1},
                        std::to_string(end - start + 1) + " lignes de " +
                            second.function->qualifiedName + " dupliquent " +
                            first.function->qualifiedName + " (" + first.function->location.file +
                            ":" + std::to_string(first.tokens[original.offset].line) + ")",
                        "Factoriser la logique commune dans une fonction", second.function->id);
    }

    const RuleContext& context_;
    std::vector<Body> bodies_;
    std::size_t window_;
    double minimumLines_;
    std::unordered_map<std::uint64_t, Position> seen_;
    std::map<std::string, std::vector<std::pair<std::size_t, std::size_t>>> reported_;
};

}  // namespace

void addDuplicationRule(RuleSet& rules) {
    addRule(
        rules,
        {"maint-duplicate-code", "Logique dupliquée", Category::Maintainability, Severity::Warning},
        [](const RuleContext& context) {
            const auto window =
                static_cast<std::size_t>(std::max(10.0, context.number("tokens", 80)));
            CloneFinder(context, collectBodies(context, window), window).run();
        });
}

}  // namespace dragon_eyes
