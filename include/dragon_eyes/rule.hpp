// Interface commune à toutes les règles, intégrées ou issues d'un plugin.
#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "dragon_eyes/model.hpp"

namespace dragon_eyes {

struct RuleInfo {
    std::string id;
    std::string description;
    Category category = Category::Maintainability;
    Severity severity = Severity::Warning;
    std::vector<std::string> references{};  ///< Normes : "CWE-78", "CERT STR31-C"...
};

/// Ce qu'une règle voit pendant son exécution.
class RuleContext {
public:
    using Sink = std::function<void(Issue)>;
    using NumberLookup = std::function<double(const std::string& key, double fallback)>;
    using SourceLookup = std::function<const std::string&(const std::string& file)>;

    RuleContext(const Project& project, RuleInfo info, Sink sink, NumberLookup numbers,
                SourceLookup sources)
        : project_(project),
          info_(std::move(info)),
          sink_(std::move(sink)),
          numbers_(std::move(numbers)),
          sources_(std::move(sources)) {}

    const Project& project() const { return project_; }

    /// Contenu d'un fichier du projet (chaîne vide s'il est illisible).
    const std::string& source(const std::string& file) const { return sources_(file); }

    /// Seuil numérique surchargeable depuis la configuration (`rules.<id>.<key>`).
    double number(const std::string& key, double fallback) const { return numbers_(key, fallback); }

    void report(const Location& location, std::string message, std::string suggestion = {},
                std::string symbolId = {}) const {
        report(info_.severity, location, std::move(message), std::move(suggestion),
               std::move(symbolId));
    }

    void report(Severity severity, const Location& location, std::string message,
                std::string suggestion = {}, std::string symbolId = {}) const {
        sink_(Issue{info_.id, severity, info_.category, location, std::move(message),
                    std::move(suggestion), std::move(symbolId), info_.references});
    }

private:
    const Project& project_;
    RuleInfo info_;
    Sink sink_;
    NumberLookup numbers_;
    SourceLookup sources_;
};

class Rule {
public:
    virtual ~Rule() = default;
    virtual RuleInfo info() const = 0;
    virtual void run(const RuleContext& context) const = 0;
};

}  // namespace dragon_eyes
