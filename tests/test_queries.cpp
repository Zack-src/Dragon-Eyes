// Filtres, boucles et transactions des requêtes, et colonnes face au schéma.
#include "generic/generic_parser.hpp"
#include "project/schema.hpp"
#include "scan_helpers.hpp"
#include "test.hpp"
#include "web/web_parser.hpp"

using namespace dragon_eyes;
using test::occurrences;

TEST("requêtes : défauts repérés") {
    const Project project = test::scanWith("queries/defects", findWebSources, parseWebSources);
    CHECK_EQ(occurrences(project, "bug-unfiltered-write"), 2);
    CHECK_EQ(occurrences(project, "perf-query-in-loop"), 2);
    CHECK_EQ(occurrences(project, "bug-missing-transaction"), 2);
}

TEST("requêtes : colonnes face au schéma") {
    const auto parse = [](const auto& files, const Config& config, Project& project,
                          std::vector<std::string>& notes) {
        parseWebSources(files, config, project, notes);
        loadSchema(fromUtf8(project.root), config, project);
    };
    CHECK_EQ(occurrences(test::scanWith("queries/defects", findWebSources, parse),
                         "bug-unknown-column"),
             2);
    const Project clean = test::scanWith("queries/clean", findWebSources, parse);
    test::printIssues(clean);
    CHECK_EQ(occurrences(clean, "bug-unknown-column"), 0);
}

TEST("requêtes : boucle Python") {
    const Project project =
        test::scanWith("queries/defects", findGenericSources, parseGenericSources);
    CHECK_EQ(occurrences(project, "perf-query-in-loop"), 1);
}

TEST("requêtes : code correct sans signalement") {
    const Project project = test::scanWith("queries/clean", findWebSources, parseWebSources);
    test::printIssues(project);
    CHECK_EQ(occurrences(project, "bug-unfiltered-write"), 0);
    CHECK_EQ(occurrences(project, "perf-query-in-loop"), 0);
    CHECK_EQ(occurrences(project, "bug-missing-transaction"), 0);
}
