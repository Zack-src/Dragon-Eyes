// Analyses qui relient plusieurs fonctions ou fichiers : flux, concurrence, code mort, inclusions.
#include <algorithm>
#include <filesystem>

#include "analysis/engine.hpp"
#include "parser/parser.hpp"
#include "project/loader.hpp"
#include "project/packages.hpp"
#include "test.hpp"
#include "util/files.hpp"

using namespace dragon_eyes;
namespace fs = std::filesystem;

namespace {

Project scan(const std::string& fixture) {
    const fs::path folder = fromUtf8(std::string(FIXTURES "/") + fixture);
    Config config;
    if (fs::exists(folder / "dragon-eyes.json"))
        loadConfigFile(folder / "dragon-eyes.json", config);
    const auto sources = loadProject(folder, config);
    std::vector<std::string> notes;
    Project project = parseProject(sources, config, notes);
    for (const auto& note : notes) std::cerr << "  note : " << note << '\n';
    analyze(project, builtinRules(), config);
    return project;
}

const Project& flow() {
    static const Project project = scan("flow");
    return project;
}

const Project& concurrency() {
    static const Project project = scan("concurrency");
    return project;
}

/// Nombre de signalements de la règle dans les lignes de la fonction.
std::ptrdiff_t count(const Project& project, const std::string& rule, const std::string& name) {
    const auto function = std::ranges::find_if(
        project.functions, [&](const FunctionInfo& f) { return f.name == name && f.isDefinition; });
    if (function == project.functions.end()) {
        test::check(false, "fonction absente : " + name, __FILE__, __LINE__);
        return 0;
    }
    return std::ranges::count_if(project.issues, [&](const Issue& issue) {
        return issue.ruleId == rule && issue.location.file == function->location.file &&
               issue.location.line >= function->location.line &&
               issue.location.line <= function->endLine;
    });
}

void expect(const Project& project, const std::string& rule, const std::string& name, bool wanted) {
    test::check((count(project, rule, name) > 0) == wanted,
                rule + (wanted ? " attendu dans " : " inattendu dans ") + name, __FILE__, __LINE__);
}

bool unusedIncludeAt(const Project& project, const std::string& file, const std::string& header) {
    return std::ranges::any_of(project.issues, [&](const Issue& issue) {
        return issue.ruleId == "maint-unused-include" && issue.location.file == file &&
               issue.message.starts_with(header + " ");
    });
}

}  // namespace

TEST("entrées extérieures suivies entre fonctions") {
    for (const char* name : {"taintedThroughRelay", "taintedResult", "taintedIdentity",
                             "taintedOutput", "taintedOtherFile"}) {
        expect(flow(), "security-unvalidated-flow", name, true);
    }
    for (const char* name : {"safeLiteral", "safeIdentity", "safeChecked", "safeValidated", "run",
                             "relay", "cell", "readIndex"}) {
        expect(flow(), "security-unvalidated-flow", name, false);
        expect(flow(), "security-unvalidated-input", name, false);
    }
}

TEST("code mort") {
    for (const char* name : {"neverCalled", "onlyCalledByDead", "deadCaller"}) {
        expect(flow(), "maint-dead-code", name, true);
    }
    for (const char* name :
         {"usedAsPointer", "usedInTable", "sides", "exportedToC", "run", "main", "execute"}) {
        expect(flow(), "maint-dead-code", name, false);
    }
}

TEST("accès concurrents") {
    expect(concurrency(), "bug-data-race", "badRace", true);
    expect(concurrency(), "bug-data-race", "badLambda", true);
    expect(concurrency(), "bug-data-race", "badStop", true);
    for (const char* name : {"goodWorker", "goodRace", "goodLambda", "sequentialWorker", "deposit",
                             "goodBalance", "start"}) {
        expect(concurrency(), "bug-data-race", name, false);
        expect(concurrency(), "bug-missing-lock", name, false);
    }
}

TEST("verrous oubliés ou non libérés") {
    expect(concurrency(), "bug-missing-lock", "badBalance", true);
    expect(concurrency(), "bug-missing-lock", "apply", false);
    expect(concurrency(), "bug-unreleased-lock", "badEarlyExit", true);
    expect(concurrency(), "bug-unreleased-lock", "goodEarlyExit", false);
}

TEST("interblocages") {
    const auto& project = concurrency();
    CHECK(count(project, "bug-deadlock", "badForward") +
              count(project, "bug-deadlock", "backward") >
          0);
    expect(project, "bug-deadlock", "badReenter", true);
    for (const char* name : {"goodTogether", "goodReenter", "goodRelease", "refresh"}) {
        expect(project, "bug-deadlock", name, false);
    }
}

TEST("inclusions inutiles") {
    const Project project = scan("layers");
    CHECK(unusedIncludeAt(project, "core/engine.hpp", "regex"));
    CHECK(unusedIncludeAt(project, "core/engine.hpp", "map"));
    CHECK(unusedIncludeAt(project, "core/engine.hpp", "core/unused.hpp"));
    for (const char* needed :
         {"vector", "ui/window.hpp", "config.hpp", "set", "core/platform.hpp"}) {
        test::check(!unusedIncludeAt(project, "core/engine.hpp", needed),
                    std::string(needed) + " est utile", __FILE__, __LINE__);
    }
    CHECK(!unusedIncludeAt(project, "main.cpp", "core/engine.hpp"));
}

TEST("architecture") {
    const Project project = scan("layers");
    const auto broken = [&](const std::string& file) {
        return std::ranges::count_if(project.issues, [&](const Issue& issue) {
            return issue.ruleId == "maint-architecture" && issue.location.file == file;
        });
    };
    CHECK_EQ(broken("core/engine.hpp"), 1);
    CHECK_EQ(broken("main.cpp"), 0);
}

TEST("coût des en-têtes") {
    const Config config;
    const auto sources = loadProject(fromUtf8(FIXTURES "/layers"), config);
    std::vector<std::string> notes;
    Project project = parseProject(sources, config, notes);
    measureHeaders(sources, config, project, notes);
    for (const auto& note : notes) std::cerr << "  note : " << note << '\n';
    const auto regex = std::ranges::find(project.headerCosts, "regex", &HeaderCost::name);
    CHECK(regex != project.headerCosts.end());
    if (regex == project.headerCosts.end()) return;
    CHECK(regex->totalMs > 0);
    CHECK(!regex->inProject);
    CHECK_EQ(regex->units, 1U);
}

TEST("références CWE") {
    for (const Issue& issue : flow().issues) {
        if (issue.ruleId != "security-unvalidated-flow") continue;
        CHECK(std::ranges::find(issue.references, "CWE-78") != issue.references.end());
    }
}

TEST("paquets NuGet et vcpkg") {
    const fs::path root = fs::temp_directory_path() / "dragon-eyes-packages-test";
    fs::remove_all(root);
    writeFile(root / "App/App.vcxproj",
              "<Project><ItemGroup><PackageReference Include=\"Absent\" Version=\"1.0\"/>"
              "</ItemGroup></Project>");
    writeFile(root / "App/packages.config",
              "<packages><package id=\"Some.Lib\" version=\"2.1.0\"/></packages>");
    writeFile(root / "packages/Some.Lib.2.1.0/build/native/include/some.h", "");
    const auto nuget = nugetIncludes(root / "App/App.vcxproj", root);
    CHECK_EQ(nuget.folders.size(), 1U);
    CHECK_EQ(nuget.notes.size(), 1U);

    writeFile(root / "vcpkg.json", "{}");
    CHECK_EQ(vcpkgIncludes(root / "App", "x64").notes.size(), 1U);
#ifdef _WIN32
    const std::string triplet = "x64-windows";
#else
    const std::string triplet = "x64-linux";
#endif
    writeFile(root / "vcpkg_installed" / triplet / "include/lib.h", "");
    const auto vcpkg = vcpkgIncludes(root / "App", "x64");
    CHECK(vcpkg.notes.empty());
    CHECK_EQ(vcpkg.folders.size(), 1U);
    fs::remove_all(root);
}
