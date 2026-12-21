// Moteur générique, avec la fiche de Python.
#include "generic/generic_parser.hpp"
#include "scan_helpers.hpp"
#include "test.hpp"

using namespace dragon_eyes;

using test::occurrences;

namespace {

Project scanPython(const std::string& fixture) {
    return test::scanWith("python/" + fixture, findGenericSources, parseGenericSources);
}

}  // namespace

TEST("python : défauts repérés") {
    const Project project = scanPython("defects");
    CHECK_EQ(occurrences(project, "security-sql-concat"), 2);
    CHECK_EQ(occurrences(project, "security-shell-command"), 2);
    CHECK_EQ(occurrences(project, "security-dynamic-code"), 1);
    CHECK_EQ(occurrences(project, "security-hardcoded-secret"), 1);
    CHECK_EQ(occurrences(project, "bug-empty-catch"), 1);
    CHECK_EQ(occurrences(project, "maint-dead-code"), 1);
    CHECK_EQ(occurrences(project, "maint-deep-nesting"), 1);
    CHECK_EQ(occurrences(project, "maint-too-many-params"), 1);
    CHECK_EQ(occurrences(project, "maint-missing-include"), 1);
    CHECK_EQ(occurrences(project, "maint-unused-include"), 1);
}

TEST("python : code correct sans signalement") {
    const Project project = scanPython("clean");
    test::printIssues(project);
    CHECK(project.issues.empty());
    CHECK_EQ(project.files.size(), std::size_t{4});  // Sans venv/.
    CHECK_EQ(project.incompleteUnits, std::size_t{0});
}
