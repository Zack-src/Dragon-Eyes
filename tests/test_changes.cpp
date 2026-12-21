#include <filesystem>
#include <stdexcept>

#include "cli/options.hpp"
#include "project/changes.hpp"
#include "test.hpp"
#include "util/files.hpp"
#include "util/process.hpp"

using namespace dragon_eyes;
namespace fs = std::filesystem;

namespace {

bool git(const fs::path& folder, const std::vector<std::string>& arguments) {
    const auto program = findProgram("git");
    if (!program) return false;
    std::vector<std::string> command{toUtf8(*program), "-C", toUtf8(folder),
                                     "-c",             "user.name=t",
                                     "-c",             "user.email=t@t.invalid",
                                     "-c",             "commit.gpgsign=false"};
    command.insert(command.end(), arguments.begin(), arguments.end());
    const auto result = runProcess(command, true);
    return result && result->exitCode == 0;
}

bool fails(const fs::path& folder, const std::string& reference) {
    try {
        resolveReference(folder, reference);
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

bool refused(const std::vector<std::string>& arguments) {
    try {
        parseOptions(arguments);
    } catch (const UsageError&) {
        return true;
    }
    return false;
}

FunctionInfo function(const std::string& file, unsigned first, unsigned last) {
    FunctionInfo info;
    info.location = {file, first, 1};
    info.endLine = last;
    info.isDefinition = true;
    return info;
}

Issue issue(const std::string& file, unsigned line, const std::string& message = "") {
    Issue found;
    found.location = {file, line, 1};
    found.message = message;
    return found;
}

}  // namespace

TEST("option --diff") {
    CHECK_EQ(parseOptions({"scan", "--diff"}).diff.value_or(""), "HEAD");
    CHECK_EQ(parseOptions({"scan", "--diff", "main", "-q"}).diff.value_or(""), "main");
    CHECK_EQ(parseOptions({"scan", "--diff=v1~2"}).diff.value_or(""), "v1~2");
    const auto withPath = parseOptions({"scan", "--diff", FIXTURES});
    CHECK_EQ(withPath.diff.value_or(""), "HEAD");
    CHECK_EQ(withPath.path, FIXTURES);
    CHECK(!parseOptions({"scan"}).diff);
    CHECK(refused({"scan", "--diff=--output=x"}));
    CHECK(refused({"scan", "--diff="}));
    CHECK(refused({"export", "--diff"}));
}

TEST("diff : changements d'un dépôt Git") {
    const fs::path repository = fs::temp_directory_path() / "dragon-eyes-diff-test";
    std::error_code error;
    fs::remove_all(repository, error);
    const fs::path root = repository / "projet";  // Le projet peut être un sous-dossier.
    fs::create_directories(root, error);
    CHECK(git(repository, {"init", "--quiet"}));
    CHECK(fails(root, "HEAD"));  // Aucun commit.
    CHECK(writeFile(root / "a b.js", "un\ndeux\ntrois\nquatre\ncinq\n"));
    CHECK(writeFile(root / "intact.js", "x\n"));
    CHECK(writeFile(repository / "dehors.js", "x\n"));
    CHECK(git(repository, {"add", "."}));
    CHECK(git(repository, {"commit", "--quiet", "-m", "base"}));

    CHECK(writeFile(root / "a b.js", "un\nDEUX\ntrois\ncinq\n"));
    CHECK(writeFile(root / "neuf.js", "x\n"));
    CHECK(writeFile(repository / "dehors.js", "y\n"));
    const std::string commit = resolveReference(root, "HEAD");
    const Changes changes = readChanges(root, commit);
    CHECK_EQ(changes.size(), 2U);
    CHECK(changes.contains("neuf.js") && changes.at("neuf.js").empty());
    CHECK(changes.contains("a b.js") &&
          changes.at("a b.js") == std::vector<LineRange>({{2, 2}, {3, 4}}));

    CHECK(fails(root, "absente"));
    CHECK(fails(root, "--all"));
    fs::remove_all(repository / ".git", error);
    CHECK(fails(root, "HEAD"));
    fs::remove_all(repository, error);
}

TEST("diff : problèmes gardés") {
    Project project;
    project.functions = {function("a.js", 1, 5), function("a.js", 10, 20),
                         function("b.js", 1, 9)};
    project.issues = {issue("a.js", 2),
                      issue("a.js", 12),                              // Fonction intacte.
                      issue("a.js", 30),                              // Hors de toute fonction.
                      issue("b.js", 3),                               // Fichier intact.
                      issue("b.js", 4, "copie de f (a.js:1)"),        // Renvoie au changement.
                      issue("b.js", 5, "copie de g (a.js:10)"),       // Renvoie à l'intact.
                      issue("neuf.js", 7)};
    const Changes changes{{"a.js", {{4, 4}}}, {"neuf.js", {}}};
    CHECK_EQ(keepChanged(project, changes), 3U);
    std::vector<unsigned> lines;
    lines.reserve(project.issues.size());
    for (const Issue& kept : project.issues) lines.push_back(kept.location.line);
    CHECK(lines == std::vector<unsigned>({2, 30, 4, 7}));
}
