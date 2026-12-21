// Jetons de réinitialisation, codes à saisir et champs masqués, d'après les requêtes.
#include "scan_helpers.hpp"
#include "test.hpp"
#include "web/web_parser.hpp"

using namespace dragon_eyes;
using test::occurrences;

TEST("comptes : défauts repérés") {
    const Project project =
        test::scanWith("accounts/defects", findWebSources, parseWebSources);
    CHECK_EQ(occurrences(project, "security-reset-token"), 2);
    CHECK_EQ(occurrences(project, "bug-case-code"), 1);
    CHECK_EQ(occurrences(project, "bug-unguarded-field"), 1);
}

TEST("comptes : code correct sans signalement") {
    const Project project = test::scanWith("accounts/clean", findWebSources, parseWebSources);
    test::printIssues(project);
    CHECK_EQ(occurrences(project, "security-reset-token"), 0);
    CHECK_EQ(occurrences(project, "bug-case-code"), 0);
    CHECK_EQ(occurrences(project, "bug-unguarded-field"), 0);
}
