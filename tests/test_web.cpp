// Frontal web : JavaScript, TypeScript et JSX.
#include <algorithm>

#include "scan_helpers.hpp"
#include "test.hpp"
#include "util/files.hpp"
#include "web/web_parser.hpp"

using namespace dragon_eyes;

using test::occurrences;

namespace {

Project scanWeb(const std::string& fixture) {
    return test::scanWith("web/" + fixture, findWebSources, parseWebSources);
}

bool reported(const Project& project, const std::string& rule, const std::string& file) {
    return std::ranges::any_of(project.issues, [&](const Issue& issue) {
        return issue.ruleId == rule && issue.location.file == file;
    });
}

}  // namespace

TEST("web : défauts repérés") {
    const Project project = scanWeb("defects");
    for (const char* rule :
         {"maint-unused-include", "maint-missing-include", "maint-mutable-global",
          "bug-empty-catch", "maint-dead-code", "maint-deep-nesting", "maint-too-many-params",
          "security-hardcoded-secret", "security-disabled-tls", "security-cleartext-url"}) {
        const bool found = reported(project, rule, "src/app.js");
        if (!found) std::cerr << "  règle muette : " << rule << '\n';
        CHECK(found);
    }
    CHECK(reported(project, "maint-include-cycle", "src/a.ts") ||
          reported(project, "maint-include-cycle", "src/b.ts"));
    CHECK_EQ(std::ranges::count(project.issues, std::string("maint-dead-code"), &Issue::ruleId),
             1);
}

TEST("web : failles repérées") {
    const Project project = scanWeb("defects");
    CHECK_EQ(occurrences(project, "security-sql-concat"), 5);
    CHECK_EQ(occurrences(project, "security-shell-command"), 1);
    CHECK_EQ(occurrences(project, "security-dynamic-code"), 1);
    CHECK_EQ(occurrences(project, "security-xss"), 2);
    CHECK_EQ(occurrences(project, "bug-missing-await"), 2);
}

TEST("web : saisies suivies d'une fonction à l'autre") {
    const Project project = scanWeb("defects");
    const auto at = [&](const std::string& rule, unsigned line) {
        return std::ranges::any_of(project.issues, [&](const Issue& issue) {
            return issue.ruleId == rule && issue.location.file == "flow/handlers.js" &&
                   issue.location.line == line;
        });
    };
    CHECK(at("security-sql-injection", 6));
    CHECK(at("security-sql-injection", 10));
    CHECK(at("security-path-traversal", 15));
    CHECK(at("security-sensitive-log", 19));
}

TEST("web : valeurs assainies ou liées, aucune injection établie") {
    const Project project = scanWeb("flow");
    test::printIssues(project);
    // Seul reste le conseil sur les requêtes assemblées, à relire.
    CHECK_EQ(occurrences(project, "security-sql-concat"),
             static_cast<std::ptrdiff_t>(project.issues.size()));
}

TEST("web : gardes, enveloppes et masquages compris") {
    const Project project = scanWeb("guarded");
    test::printIssues(project);
    // Seul reste le conseil sur la requête assemblée.
    CHECK_EQ(occurrences(project, "security-sql-concat"), 1);
    CHECK_EQ(project.issues.size(), std::size_t{1});
    CHECK_EQ(project.files.size(), std::size_t{4});  // Sans le code minifié.
}

TEST("web : suites de tests, copies imbriquées et journal attendu") {
    const Project project = scanWeb("suites");
    test::printIssues(project);
    CHECK_EQ(occurrences(project, "maint-duplicate-code"), 1);
    CHECK_EQ(occurrences(project, "maint-long-function"), 0);
    CHECK_EQ(occurrences(project, "bug-missing-await"), 0);
}

TEST("web : application importée, imports de types et validations reconnues") {
    const Project project = scanWeb("imported");
    test::printIssues(project);
    // Seule reste la suppression sans contrôle d'accès.
    CHECK_EQ(occurrences(project, "security-route-auth"), 1);
    CHECK_EQ(occurrences(project, "maint-include-cycle"), 0);
    CHECK_EQ(occurrences(project, "security-sql-injection"), 0);
    CHECK_EQ(occurrences(project, "security-xss"), 0);
    CHECK_EQ(occurrences(project, "bug-stale-response"), 0);
    CHECK_EQ(occurrences(project, "security-route-limit"), 0);
    CHECK_EQ(occurrences(project, "security-route-input"), 0);
}

TEST("web : balises écrites malgré un composant partagé") {
    const Project project = scanWeb("components");
    test::printIssues(project);
    // Le bouton et le champ de texte ; ni la case à cocher ni la zone sans composant.
    CHECK_EQ(occurrences(project, "maint-raw-element"), 2);
    CHECK_EQ(occurrences(project, "maint-copied-style"), 1);
    CHECK(std::ranges::any_of(project.issues, [](const Issue& issue) {
        return issue.message.find("variant=\"outline\"") != std::string::npos;
    }));
    CHECK(reported(project, "maint-raw-element", "pages/Edit.tsx"));
}

TEST("web : composants de même structure") {
    const Project project = scanWeb("twins");
    test::printIssues(project);
    CHECK_EQ(occurrences(project, "maint-duplicate-component"), 1);
    CHECK(reported(project, "maint-duplicate-component", "Invoices.jsx"));
}

TEST("web : bloc JSX recopié entre deux composants différents") {
    const Project project = scanWeb("blocks");
    test::printIssues(project);
    // Le pied de page entier, et non en plus chacun de ses boutons.
    CHECK_EQ(occurrences(project, "maint-repeated-jsx"), 1);
    CHECK_EQ(occurrences(project, "maint-duplicate-component"), 0);
}

TEST("web : abonnements, erreurs avalées, mutations et attentes en série") {
    const Project project = scanWeb("habits");
    test::printIssues(project);
    CHECK_EQ(occurrences(project, "bug-effect-cleanup"), 3);
    CHECK_EQ(occurrences(project, "bug-swallowed-error"), 3);
    CHECK_EQ(occurrences(project, "bug-state-mutation"), 2);
    CHECK_EQ(occurrences(project, "perf-sequential-await"), 1);
}

TEST("web : requêtes du front face aux routes du serveur") {
    const Project project = scanWeb("api");
    test::printIssues(project);
    // Seul client/broken.js est en faute : le reste est juste, ou impossible à juger.
    CHECK_EQ(occurrences(project, "bug-api-route"), 2);
    CHECK_EQ(occurrences(project, "bug-api-method"), 2);
    CHECK_EQ(occurrences(project, "bug-api-body"), 1);
    CHECK(std::ranges::all_of(project.issues, [](const Issue& issue) {
        return !issue.ruleId.starts_with("bug-api-") || issue.location.file == "client/broken.js";
    }));
    // Sans aucune route dans le projet, rien à dire.
    const Project front = scanWeb("api/client");
    CHECK_EQ(occurrences(front, "bug-api-route"), 0);
}

TEST("web : un fichier qui ferait boucler la grammaire est abandonné") {
    const Project project = scanWeb("broken");
    CHECK_EQ(project.files.size(), std::size_t{1});
    CHECK_EQ(project.incompleteUnits, std::size_t{1});
}

TEST("web : routes Express") {
    const Project open = scanWeb("defects");
    CHECK_EQ(occurrences(open, "security-route-auth"), 1);
    CHECK_EQ(occurrences(open, "security-route-limit"), 1);
    CHECK_EQ(occurrences(open, "security-route-input"), 1);
    CHECK_EQ(occurrences(open, "security-login-account"), 0);
    // Protections héritées d'un routeur parent, d'un préfixe, d'un middleware écrit sur place.
    const Project guarded = scanWeb("routes");
    test::printIssues(guarded);
    CHECK_EQ(guarded.issues.size(), std::size_t{0});
}

TEST("web : règles React") {
    const Project project = scanWeb("defects");
    CHECK_EQ(occurrences(project, "bug-hook-order"), 2);
    CHECK_EQ(occurrences(project, "bug-effect-deps"), 1);
    CHECK_EQ(occurrences(project, "bug-async-effect"), 1);
    CHECK_EQ(occurrences(project, "bug-missing-key"), 1);
    CHECK_EQ(occurrences(project, "bug-index-key"), 1);
    CHECK_EQ(occurrences(project, "perf-nested-component"), 1);
    CHECK_EQ(occurrences(project, "bug-stale-response"), 2);
}

TEST("web : code correct sans signalement") {
    const Project project = scanWeb("clean");
    test::printIssues(project);
    CHECK(project.issues.empty());
    CHECK_EQ(project.files.size(), std::size_t{8});  // Sans dist/.
    CHECK_EQ(project.incompleteUnits, std::size_t{0});
}

TEST("web : alias et extensions résolus") {
    const Project project = scanWeb("clean");
    const auto main = std::ranges::find(project.files, std::string("src/main.tsx"), &FileInfo::path);
    CHECK(main != project.files.end());
    if (main == project.files.end()) return;
    const auto targets = [&](const std::string& target) {
        return std::ranges::any_of(main->includes,
                                   [&](const Include& include) { return include.target == target; });
    };
    CHECK(targets("src/List.tsx"));
    CHECK(targets("src/format.ts"));
    CHECK(targets("src/Panel.tsx"));
}
