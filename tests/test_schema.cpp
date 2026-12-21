// Requêtes comparées aux unicités déclarées par les fichiers .sql.
#include "generic/generic_parser.hpp"
#include "project/schema.hpp"
#include "scan_helpers.hpp"
#include "test.hpp"
#include "web/web_parser.hpp"

using namespace dragon_eyes;
using test::occurrences;

namespace {

/// Un frontal, suivi de la lecture du schéma.
template <typename Parse>
auto withSchema(const Parse& parse) {
    return [parse](const auto& files, const Config& config, Project& project,
                   std::vector<std::string>& notes) {
        parse(files, config, project, notes);
        loadSchema(fromUtf8(project.root), config, project);
    };
}

}  // namespace

TEST("schéma : doublons possibles repérés") {
    const Project project =
        test::scanWith("schema/defects", findWebSources, withSchema(parseWebSources));
    CHECK_EQ(occurrences(project, "bug-case-unique"), 1);
    CHECK_EQ(occurrences(project, "bug-check-then-insert"), 1);
    for (const Issue& issue : project.issues) {
        if (issue.ruleId == "bug-case-unique") CHECK(issue.location.file == "register.js");
    }
}

TEST("schéma : unicités suffisantes, aucun signalement") {
    const Project project =
        test::scanWith("schema/clean", findGenericSources, withSchema(parseGenericSources));
    test::printIssues(project);
    CHECK(project.issues.empty());
}

TEST("schéma : contraintes lues") {
    Project project;
    readSchema("CREATE TABLE IF NOT EXISTS public.\"A\" (x int, y citext UNIQUE, /* z */ "
               "PRIMARY KEY (x, y)); CREATE UNIQUE INDEX i ON a USING btree (lower(x));",
               project);
    CHECK_EQ(project.uniqueKeys.size(), std::size_t{3});
    CHECK(project.uniqueKeys.front().table == "a" && project.uniqueKeys.front().caseless);
}
