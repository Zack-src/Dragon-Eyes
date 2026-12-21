// Frontal web : JavaScript, TypeScript et JSX.
#include <algorithm>

#include "analysis/engine.hpp"
#include "test.hpp"
#include "util/files.hpp"
#include "web/web_parser.hpp"

using namespace dragon_eyes;

namespace {

Project scanWeb(const std::string& fixture) {
    const Config config;
    Project project;
    project.name = fixture;
    project.root = toUtf8(fromUtf8(std::string(FIXTURES "/web/") + fixture));
    std::vector<std::string> notes;
    parseWebSources(findWebSources(fromUtf8(project.root), config), config, project, notes);
    analyze(project, builtinRules(), config);
    return project;
}

bool reported(const Project& project, const std::string& rule, const std::string& file) {
    return std::ranges::any_of(project.issues, [&](const Issue& issue) {
        return issue.ruleId == rule && issue.location.file == file;
    });
}

auto count(const Project& project, const std::string& rule) {
    return std::ranges::count(project.issues, rule, &Issue::ruleId);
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
    CHECK_EQ(count(project, "security-sql-concat"), 3);
    CHECK_EQ(count(project, "security-shell-command"), 1);
    CHECK_EQ(count(project, "security-dynamic-code"), 1);
    CHECK_EQ(count(project, "security-xss"), 2);
    CHECK_EQ(count(project, "bug-missing-await"), 1);
}

TEST("web : règles React") {
    const Project project = scanWeb("defects");
    CHECK_EQ(count(project, "bug-hook-order"), 2);
    CHECK_EQ(count(project, "bug-effect-deps"), 1);
    CHECK_EQ(count(project, "bug-async-effect"), 1);
    CHECK_EQ(count(project, "bug-missing-key"), 1);
    CHECK_EQ(count(project, "bug-index-key"), 1);
    CHECK_EQ(count(project, "perf-nested-component"), 1);
}

TEST("web : code correct sans signalement") {
    const Project project = scanWeb("clean");
    for (const Issue& issue : project.issues) {
        std::cerr << "  " << issue.location.file << ':' << issue.location.line << ' '
                  << issue.ruleId << ' ' << issue.message << '\n';
    }
    CHECK(project.issues.empty());
    CHECK_EQ(project.files.size(), std::size_t{7});  // Sans dist/.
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
