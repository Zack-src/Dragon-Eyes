// Mauvaises pratiques, secrets, et référence de départ.
#include <algorithm>
#include <filesystem>
#include <set>
#include <sstream>

#include "analysis/engine.hpp"
#include "analysis/secrets.hpp"
#include "parser/parser.hpp"
#include "project/loader.hpp"
#include "report/baseline.hpp"
#include "report/exporters.hpp"
#include "test.hpp"
#include "util/files.hpp"

using namespace dragon_eyes;
namespace fs = std::filesystem;

namespace {

Project scan(const fs::path& folder) {
    const Config config;
    std::vector<std::string> notes;
    Project project = parseProject(loadProject(folder, config), config, notes);
    for (const auto& note : notes) std::cerr << "  note : " << note << '\n';
    analyze(project, builtinRules(), config);
    return project;
}

const Project& practices() {
    static const Project project = scan(fromUtf8(FIXTURES "/practices"));
    return project;
}

/// Noms des fonctions et classes où la règle se déclenche.
std::set<std::string> placesOf(const std::string& rule) {
    std::set<std::string> places;
    const auto add = [&](const auto& symbol) {
        const bool hit = std::ranges::any_of(practices().issues, [&](const Issue& issue) {
            return issue.ruleId == rule && issue.location.file == symbol.location.file &&
                   issue.location.line >= symbol.location.line &&
                   issue.location.line <= symbol.endLine;
        });
        if (hit) places.insert(symbol.name);
    };
    for (const auto& function : practices().functions) {
        if (function.classId.empty()) add(function);
    }
    for (const auto& info : practices().classes) add(info);
    return places;
}

void expectPlaces(const std::string& rule, const std::set<std::string>& expected) {
    std::string found;
    for (const auto& place : placesOf(rule)) found += " " + place;
    test::check(placesOf(rule) == expected, rule + " trouvé dans :" + found, __FILE__, __LINE__);
}

}  // namespace

TEST("pratiques de sécurité") {
    expectPlaces("security-hardcoded-secret",
                 {"secretAssigned", "secretCompared", "secretInUrl", "secretPrivateKey"});
    expectPlaces("security-weak-crypto", {"weakHash", "weakMode"});
    expectPlaces("security-disabled-tls", {"tlsDisabled"});
    expectPlaces("security-cleartext-url", {"cleartext"});
    expectPlaces("security-predictable-random", {"makeSessionToken"});
}

TEST("résultats ignorés") {
    expectPlaces("bug-ignored-result", {"ignoredRead", "ignoredInBranch", "ignoredNodiscard"});
}

TEST("mémoire et déplacements") {
    expectPlaces("perf-missing-reserve", {"growsInRange", "growsInCounted"});
    expectPlaces("perf-throwing-move", {"ThrowingMove"});
    expectPlaces("perf-struct-padding", {"Padded"});
    const auto padded = std::ranges::find(practices().classes, "Padded", &ClassInfo::name);
    CHECK(padded != practices().classes.end());
    if (padded == practices().classes.end()) return;
    CHECK_EQ(padded->size, 40U);
    CHECK_EQ(padded->packedSize, 24U);
}

TEST("secrets affichés ou journalisés") {
    expectPlaces("security-sensitive-log",
                 {"leakStream", "leakPrintf", "leakField", "leakThroughFunction",
                  "leakThroughStream", "leakStderr"});
}

TEST("injections") {
    expectPlaces("security-sql-injection",
                 {"sqlConcatenated", "sqlInCondition", "sqlThroughFunction"});
    expectPlaces("security-path-traversal", {"pathFromInput", "pathInC"});
    expectPlaces("security-unvalidated-input", {"commandInCondition"});
}

TEST("objets relus après std::move") {
    expectPlaces("bug-use-after-move",
                 {"movedThenRead", "movedTwice", "movedInLoop", "movedPointer", "movedInBranch"});
}

TEST("champs inutiles") {
    std::set<std::string> fields;
    for (const Issue& issue : practices().issues) {
        if (issue.ruleId != "maint-unused-field") continue;
        fields.insert(issue.message.substr(0, issue.message.find(' ')));
    }
    const std::set<std::string> expected{"NeverUsed::forgotten_", "NeverRead::touched_",
                                         "NeverRead::last_"};
    CHECK(fields == expected);
    for (const auto& field : fields) {
        if (!expected.contains(field)) std::cerr << "  en trop : " << field << '\n';
    }
}

TEST("un secret n'est jamais recopié dans un message") {
    for (const Issue& issue : practices().issues) {
        for (const char* secret : {"hunter2", "S3same", "s3cr3t"}) {
            CHECK(issue.message.find(secret) == std::string::npos);
        }
    }
}

TEST("rapport HTML : aucun extrait ne montre un secret") {
    Project project = practices();
    const auto secret =
        std::ranges::find(project.issues, "security-hardcoded-secret", &Issue::ruleId);
    CHECK(secret != project.issues.end());
    if (secret == project.issues.end()) return;
    Issue other = *secret;  // Une autre règle, sur la même ligne.
    other.ruleId = "style-c-array";
    project.issues.push_back(other);
    const RuleSet rules = builtinRules();
    std::ostringstream page;
    for (const auto& exporter : builtinExporters(rules)) {
        if (exporter->name() != "json") exporter->write(project, page);
    }
    for (const char* text : {"hunter2", "S3same", "s3cr3t"}) {
        CHECK(page.str().find(text) == std::string::npos);
    }
}

TEST("forme des secrets") {
    // Faux secrets, assemblés ici : écrits d'un bloc, ils déclencheraient les détecteurs des
    // hébergeurs Git.
    const std::string body = "aB3dE5fG7hI9jK1lM3nO5pQ7rS9tU1vW3xY5";
    CHECK_EQ(secretKind("ghp_" + body), "jeton GitHub");
    CHECK_EQ(secretKind("Bearer ghp_" + body), "jeton GitHub");
    CHECK_EQ(secretKind("AKI"
                        "AQ7RS9TU1VW3XY5ZA"),
             "clé d'accès AWS");
    // dragon-eyes-ignore: faux secret.
    CHECK_EQ(secretKind("Server=db;User=a;Password=Azerty12;"),
             "mot de passe d'une chaîne de connexion");
    // dragon-eyes-ignore: faux secret.
    CHECK_EQ(secretKind("Server=db;Password=Azerty12"), "mot de passe d'une chaîne de connexion");
    CHECK_EQ(secretKind("Server=db;Password={0};"), "");
    CHECK_EQ(secretKind("AKIAIOSFODNN7EXAMPLE"), "");
    CHECK_EQ(secretKind("https://example.org/a:b@c"), "");
    CHECK_EQ(secretKind("https://site.org/a:b@c"), "");
    CHECK_EQ(secretKind("ghp_court"), "");
    CHECK(namesSecret("kDbPassword"));
    CHECK(namesSecret("auth_token"));
    CHECK(!namesSecret("passwordField"));
    CHECK(!namesSecret("tokenizer"));
    CHECK(!looksSecret("Mot de passe 1"));
    CHECK(!looksSecret("user_password"));
}

TEST("référence de départ") {
    const fs::path folder = fs::temp_directory_path() / "dragon-eyes-baseline-test";
    fs::remove_all(folder);
    const fs::path file = folder / "a.cpp";
    CHECK(writeFile(file, "int f(double v) { return (int)v; }\n"));
    const Project before = scan(folder);
    CHECK_EQ(before.issues.size(), 1U);
    CHECK(writeBaseline(before));

    // Le même problème déplacé et réindenté reste connu ; son double est nouveau.
    CHECK(writeFile(file,
                    "int g();\n\n  int f(double v) { return (int)v; }\n"
                    "int h(double v) { return (int)v; }\n"));
    Project after = scan(folder);
    applyBaseline(after);
    CHECK_EQ(after.issues.size(), 2U);
    for (const Issue& issue : after.issues) CHECK_EQ(issue.known, issue.location.line == 3);

    CHECK(writeFile(baselinePath(after), "{}"));
    bool refused = false;
    try {
        applyBaseline(after);
    } catch (const std::exception&) {
        refused = true;
    }
    CHECK(refused);
    fs::remove_all(folder);
}
