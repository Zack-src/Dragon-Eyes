// Analyse d'un dossier de fixtures par un frontal donné.
#pragma once

#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

#include "analysis/engine.hpp"
#include "util/files.hpp"

namespace test {

/// `find` et `parse` sont les deux fonctions d'un frontal.
template <typename Find, typename Parse>
dragon_eyes::Project scanWith(const std::string& folder, const Find& find, const Parse& parse) {
    const dragon_eyes::Config config;
    dragon_eyes::Project project;
    project.name = folder;
    project.root = dragon_eyes::toUtf8(dragon_eyes::fromUtf8(std::string(FIXTURES "/") + folder));
    std::vector<std::string> notes;
    parse(find(dragon_eyes::fromUtf8(project.root), config), config, project, notes);
    dragon_eyes::analyze(project, dragon_eyes::builtinRules(), config);
    return project;
}

inline auto occurrences(const dragon_eyes::Project& project, const std::string& rule) {
    return std::ranges::count(project.issues, rule, &dragon_eyes::Issue::ruleId);
}

/// Les signalements d'un code censé n'en avoir aucun.
inline void printIssues(const dragon_eyes::Project& project) {
    for (const auto& issue : project.issues) {
        std::cerr << "  " << issue.location.file << ':' << issue.location.line << ' '
                  << issue.ruleId << ' ' << issue.message << '\n';
    }
}

}  // namespace test
