// Tests de bout en bout sur les projets de tests/fixtures.
#include <algorithm>

#include "analysis/engine.hpp"
#include "parser/parser.hpp"
#include "project/loader.hpp"
#include "test.hpp"
#include "util/files.hpp"

using namespace dragon_eyes;

namespace {

Project scan(const std::string& fixture, const Config& config = {}) {
    const auto sources = loadProject(fromUtf8(std::string(FIXTURES "/") + fixture), config);
    std::vector<std::string> notes;
    Project project = parseProject(sources, config, notes);
    for (const auto& note : notes) std::cerr << "  note : " << note << '\n';
    analyze(project, builtinRules(), config);
    return project;
}

const Project& defects() {
    static const Project project = scan("defects");
    return project;
}

const FunctionInfo* function(const Project& project, const std::string& name) {
    const auto it = std::ranges::find_if(project.functions, [&](const FunctionInfo& candidate) {
        return candidate.qualifiedName == name;
    });
    return it == project.functions.end() ? nullptr : &*it;
}

/// Vrai si la règle se déclenche dans les lignes de la fonction.
bool flagged(const std::string& rule, const std::string& name) {
    const FunctionInfo* where = function(defects(), name);
    if (where == nullptr) {
        std::cerr << "  fonction absente : " << name << '\n';
        return false;
    }
    return std::ranges::any_of(defects().issues, [&](const Issue& issue) {
        return issue.ruleId == rule && issue.location.file == where->location.file &&
               issue.location.line >= where->location.line && issue.location.line <= where->endLine;
    });
}

bool flaggedIn(const std::string& rule, const std::string& file) {
    return std::ranges::any_of(defects().issues, [&](const Issue& issue) {
        return issue.ruleId == rule && issue.location.file == file;
    });
}

}  // namespace

TEST("chaque défaut est détecté dans sa fonction") {
    const std::vector<std::pair<std::string, std::string>> expected{
        {"bug-memory-leak", "leak"},
        {"bug-uninitialized-variable", "uninitialized"},
        {"security-dangerous-function", "dangerousCopy"},
        {"security-format-string", "formatString"},
        {"security-unbounded-scanf", "unboundedScanf"},
        {"security-unvalidated-input", "taintedCommand"},
        {"security-unvalidated-input", "taintedIndex"},
        {"security-unvalidated-input", "main"},
        {"perf-pass-by-value", "passByValue"},
        {"perf-range-copy", "rangeCopy"},
        {"perf-construct-in-loop", "regexInLoop"},
        {"perf-loop-condition", "strlenInLoop"},
        {"perf-double-lookup", "doubleLookup"},
        {"perf-string-append", "appendInLoop"},
        {"perf-endl-in-loop", "appendInLoop"},
        {"perf-column-major", "columnMajor"},
        {"bug-catch-by-value", "exceptions"},
        {"bug-empty-catch", "exceptions"},
        {"security-const-cast", "casts"},
        {"security-pointer-cast", "casts"},
        {"security-reinterpret-cast", "casts"},
        {"style-c-cast", "casts"},
        {"style-null-macro", "main"},
        {"maint-duplicate-code", "cloneTwo"},
    };
    for (const auto& [rule, name] : expected) {
        test::check(flagged(rule, name), rule + " attendu dans " + name, __FILE__, __LINE__);
    }
}

TEST("pas de faux positif sur les variantes correctes") {
    const std::vector<std::pair<std::string, std::string>> unexpected{
        {"bug-memory-leak", "noLeakReturned"},
        {"bug-memory-leak", "noLeakFreed"},
        {"security-unvalidated-input", "validatedIndex"},
        {"perf-pass-by-value", "passByValueModified"},
        {"perf-column-major", "rowMajor"},
        {"style-c-cast", "suppressed"},
        {"security-reinterpret-cast", "byteView"},
    };
    for (const auto& [rule, name] : unexpected) {
        test::check(!flagged(rule, name), rule + " inattendu dans " + name, __FILE__, __LINE__);
    }
}

TEST("règles de conception") {
    CHECK(flaggedIn("bug-virtual-destructor", "shapes.hpp"));
    CHECK(flaggedIn("bug-rule-of-five", "shapes.hpp"));
    CHECK(flaggedIn("maint-multiple-inheritance", "shapes.hpp"));
    CHECK(flaggedIn("style-using-namespace-header", "registry.hpp"));
    CHECK(flaggedIn("maint-include-guard", "unguarded.h"));
    CHECK(flaggedIn("maint-mutable-global", "defects.cpp"));
    CHECK(std::ranges::any_of(defects().issues, [](const Issue& issue) {
        return issue.ruleId == "maint-include-cycle";
    }));
}

TEST("métriques") {
    const FunctionInfo* measured = function(defects(), "measured");
    CHECK(measured != nullptr);
    if (measured == nullptr) return;
    CHECK_EQ(measured->metrics.cyclomatic, 7U);
    CHECK_EQ(measured->metrics.cognitive, 13U);
    CHECK_EQ(measured->metrics.maxNesting, 3U);
    CHECK_EQ(measured->metrics.lines, 14U);
}

TEST("index : appels, globales, héritage, composition") {
    const FunctionInfo* main = function(defects(), "main");
    const FunctionInfo* area = function(defects(), "geo::Square::area");
    CHECK(main != nullptr && area != nullptr);
    if (main == nullptr || area == nullptr) return;
    CHECK(std::ranges::any_of(main->calls,
                              [&](const Call& call) { return call.calleeId == area->id; }));
    const FunctionInfo* measured = function(defects(), "measured");
    CHECK(std::ranges::any_of(measured->globals, &GlobalUse::write));
    const auto square =
        std::ranges::find(defects().classes, "geo::Square", &ClassInfo::qualifiedName);
    CHECK(square != defects().classes.end());
    if (square == defects().classes.end()) return;
    CHECK_EQ(square->bases.size(), 2U);
    CHECK(!square->bases[0].id.empty());
    CHECK_EQ(square->fields.size(), 1U);
    CHECK(!square->fields[0].classId.empty());
}

TEST("code idiomatique : aucun problème") {
    const Project project = scan("clean");
    for (const Issue& issue : project.issues) {
        test::check(false, issue.ruleId + " : " + issue.message, issue.location.file.c_str(),
                    static_cast<int>(issue.location.line));
    }
    CHECK_EQ(project.score, 100.0);
}

TEST("configuration des règles") {
    Config config;
    config.rules["bug-memory-leak"].enabled = false;
    config.rules["style-c-cast"].severity = Severity::Error;
    config.rules["maint-complexity"].numbers["threshold"] = 6;
    const Project project = scan("defects", config);
    const auto count = [&](const std::string& rule) {
        return std::ranges::count(project.issues, rule, &Issue::ruleId);
    };
    CHECK_EQ(count("bug-memory-leak"), 0);
    CHECK(count("maint-complexity") >= 1);
    CHECK(std::ranges::all_of(project.issues, [](const Issue& issue) {
        return issue.ruleId != "style-c-cast" || issue.severity == Severity::Error;
    }));
}

TEST("analyse approfondie") {
    const Config config;
    const auto sources = loadProject(fromUtf8(FIXTURES "/defects"), config);
    std::vector<std::string> notes;
    Project project;
    project.root = toUtf8(sources.root);
    runDeepAnalysis(sources, config, project, notes);
    const auto found = [&](const std::string& flag) {
        return std::ranges::any_of(project.diagnostics, [&](const CompilerDiagnostic& d) {
            return d.flag.starts_with(flag);
        });
    };
    for (const auto& note : notes) std::cerr << "  note : " << note << '\n';
    CHECK(found("core.NullDereference"));
    CHECK(found("cplusplus.NewDeleteLeaks"));
}

TEST("norme trop ancienne pour le code : relu en C++20") {
    const Project project = scan("stale");
    CHECK_EQ(project.incompleteUnits, std::size_t{0});
}
