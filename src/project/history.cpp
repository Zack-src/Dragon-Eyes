#include "project/history.hpp"

#include "util/files.hpp"
#include "util/process.hpp"

namespace dragon_eyes {

namespace {

/// Première ligne : champs séparés par 0x1F. Lignes suivantes : fichiers modifiés.
Commit parseCommit(std::string_view record) {
    const auto lines = split(record, '\n');
    const auto fields = split(lines.front(), '\x1f');
    Commit commit;
    if (fields.size() >= 4) {
        commit.hash = fields[0];
        commit.date = fields[1];
        commit.author = fields[2];
        commit.subject = trim(fields[3]);
    }
    for (std::size_t i = 1; i < lines.size(); ++i) {
        std::string file = trim(lines[i]);
        if (!file.empty()) commit.files.push_back(std::move(file));
    }
    return commit;
}

}  // namespace

std::vector<Commit> readHistory(const std::filesystem::path& root, unsigned maxCommits) {
    const auto git = findProgram("git");
    if (!git || maxCommits == 0) return {};
    const auto result =
        runProcess({toUtf8(*git), "-C", toUtf8(root), "-c", "core.quotePath=false", "-c",
                    "log.showSignature=false", "log", "--max-count=" + std::to_string(maxCommits),
                    "--no-ext-diff", "--no-textconv", "--name-only", "--relative", "--date=short",
                    "--format=%x1e%h%x1f%ad%x1f%an%x1f%s", "--", "."});
    if (!result || result->exitCode != 0) return {};

    std::vector<Commit> commits;
    const auto records = split(result->output, '\x1e');
    commits.reserve(records.size());
    for (std::size_t i = 1; i < records.size(); ++i) {  // Vide avant le premier commit.
        commits.push_back(parseCommit(records[i]));
    }
    return commits;
}

}  // namespace dragon_eyes
