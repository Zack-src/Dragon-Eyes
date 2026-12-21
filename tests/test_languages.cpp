// Les fiches de Go, Java, Rust, C# et PHP : mêmes défauts, mêmes attentes.
#include <algorithm>

#include "generic/generic_parser.hpp"
#include "scan_helpers.hpp"
#include "test.hpp"

using namespace dragon_eyes;
using test::occurrences;

namespace {

Project scan(const std::string& fixture) {
    return test::scanWith(fixture, findGenericSources, parseGenericSources);
}

struct Expected {
    const char* rule;
    int count;
};

void expect(const std::string& language, std::initializer_list<Expected> expected) {
    const Project project = scan(language + "/defects");
    for (const auto& [rule, count] : expected) {
        const auto found = occurrences(project, rule);
        if (found != count) {
            std::cerr << "  " << language << ' ' << rule << " : " << found << " au lieu de "
                      << count << '\n';
        }
        CHECK(found == count);
    }
    const Project clean = scan(language + "/clean");
    test::printIssues(clean);
    CHECK(clean.issues.empty());
    CHECK_EQ(clean.incompleteUnits, std::size_t{0});
}

}  // namespace

TEST("go : défauts et code sain") {
    expect("go", {{"security-sql-concat", 2},
                  {"security-hardcoded-secret", 1},
                  {"maint-dead-code", 1},
                  {"maint-deep-nesting", 1},
                  {"maint-too-many-params", 1}});
}

TEST("java : défauts et code sain") {
    expect("java", {{"security-sql-concat", 1},
                    {"security-shell-command", 1},
                    {"security-hardcoded-secret", 1},
                    {"bug-empty-catch", 1},
                    {"maint-dead-code", 1},
                    {"maint-deep-nesting", 1},
                    {"maint-too-many-params", 1},
                    {"maint-unused-include", 1}});
}

TEST("rust : défauts et code sain") {
    expect("rust", {{"security-sql-concat", 1},
                    {"security-hardcoded-secret", 1},
                    {"maint-dead-code", 1},
                    {"maint-deep-nesting", 1},
                    {"maint-too-many-params", 1}});
}

TEST("c# : défauts et code sain") {
    expect("csharp", {{"security-sql-concat", 1},
                      {"security-shell-command", 1},
                      {"security-hardcoded-secret", 1},
                      {"bug-empty-catch", 1},
                      {"maint-dead-code", 1},
                      {"maint-deep-nesting", 1},
                      {"maint-too-many-params", 1}});
}

TEST("php : défauts et code sain") {
    expect("php", {{"security-sql-concat", 2},
                   {"security-shell-command", 1},
                   {"security-dynamic-code", 1},
                   {"security-hardcoded-secret", 1},
                   {"bug-empty-catch", 1},
                   {"maint-dead-code", 1},
                   {"maint-deep-nesting", 1},
                   {"maint-too-many-params", 1}});
}
