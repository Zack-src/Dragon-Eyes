// Analyse dynamique, sur le programme de tests/profiled.
#include <algorithm>

#include "analysis/engine.hpp"
#include "parser/parser.hpp"
#include "profile/builder.hpp"
#include "project/loader.hpp"
#include "report/serialization.hpp"
#include "test.hpp"
#include "util/files.hpp"

using namespace dragon_eyes;

#ifndef __APPLE__

namespace {

Project profiled(const std::vector<std::string>& arguments, unsigned duration = 0) {
    static const Project scanned = [] {
        const Config config;
        const auto sources = loadProject(fromUtf8(PROFILED_SOURCES), config);
        std::vector<std::string> notes;
        return parseProject(sources, config, notes);
    }();
    CaptureOptions options;
    options.command = {PROFILED_PROGRAM};
    options.command.insert(options.command.end(), arguments.begin(), arguments.end());
    options.durationSeconds = duration;
    Project project = scanned;
    project.profile = buildProfile(captureProgram(options), options, project);
    for (const auto& note : project.profile.notes) std::cerr << "  note : " << note << '\n';
    analyze(project, builtinRules(), Config{});
    return project;
}

const ProfiledFunction* named(const Profile& profile, const std::string& name) {
    const auto it = std::ranges::find_if(
        profile.functions, [&](const auto& function) { return function.name == name; });
    return it == profile.functions.end() ? nullptr : &*it;
}

bool reported(const Project& project, const std::string& rule) {
    return std::ranges::any_of(project.issues,
                               [&](const Issue& issue) { return issue.ruleId == rule; });
}

}  // namespace

TEST("profil : temps par fonction et graphe d'appels") {
    const Project project = profiled({"busy"});
    const Profile& profile = project.profile;
    CHECK(!profile.functions.empty());
    if (profile.functions.empty()) return;
    const ProfiledFunction& hottest = profile.functions.front();
    CHECK_EQ(hottest.name, "hotLoop");
    CHECK(!hottest.functionId.empty());
    // En part du total, et non en millisecondes attendues : hotLoop tourne un temps d'horloge, et
    // une machine chargée ne lui laisse qu'une partie du processeur.
    CHECK(hottest.selfMs > profile.cpuMs * 0.6);
    CHECK(hottest.selfMs > 30);
    CHECK(hottest.selfMs < 700);
    const ProfiledFunction* busy = named(profile, "busy");
    const ProfiledFunction* cold = named(profile, "coldWork");
    CHECK(busy != nullptr && cold != nullptr);
    if (busy == nullptr || cold == nullptr) return;
    CHECK(busy->totalMs >= hottest.selfMs * 0.9);
    CHECK(busy->selfMs < hottest.selfMs * 0.2);
    CHECK(cold->totalMs < hottest.totalMs * 0.4);
    CHECK(std::ranges::any_of(profile.edges, [&](const ProfileEdge& edge) {
        return profile.functions[edge.from].name == "busy" &&
               profile.functions[edge.to].name == "hotLoop";
    }));
    CHECK(std::ranges::any_of(profile.lines, [&](const ProfileLine& line) {
        return line.selfMs > 0 && line.line >= hottest.line && line.line <= hottest.endLine;
    }));
    CHECK(reported(project, "perf-hot-function"));
    CHECK(profile.crashes.empty());
}

TEST("profil : allocations et fuites") {
    const Project project = profiled({"memory"});
    const Profile& profile = project.profile;
    const ProfiledFunction* leaky = named(profile, "leakBlocks");
    const ProfiledFunction* balanced = named(profile, "balancedBlocks");
    CHECK(leaky != nullptr && balanced != nullptr);
    if (leaky == nullptr || balanced == nullptr) return;
    CHECK_EQ(leaky->allocations, 10U);
    CHECK_EQ(leaky->allocatedBytes, 10000U);
    CHECK(balanced->allocations >= 100);
    CHECK(profile.peakBytes >= 10000);
    for (const AllocationSite& site : profile.allocationSites) {
        if (site.stack.front().function == "leakBlocks") CHECK_EQ(site.liveCount, 10U);
        if (site.stack.front().function == "balancedBlocks") CHECK_EQ(site.liveCount, 0U);
    }
    const auto leaks = std::ranges::count(project.issues, "bug-runtime-leak", &Issue::ruleId);
    CHECK_EQ(leaks, 1);
}

TEST("profil : fils et attentes") {
    const Profile profile = profiled({"threads"}).profile;
    CHECK(profile.threads.size() >= 3);
    const auto busiest = std::ranges::max_element(profile.threads, {}, &ThreadProfile::cpuMs);
    CHECK(busiest != profile.threads.end());
    if (busiest == profile.threads.end()) return;
    CHECK(busiest->cpuMs > 30);
    CHECK(std::ranges::any_of(busiest->activity, [](double share) { return share > 0.5; }));
    CHECK(std::ranges::any_of(profile.threads,
                              [](const ThreadProfile& thread) { return thread.name == "worker"; }));
    CHECK(std::ranges::any_of(
        profile.threads, [](const ThreadProfile& thread) { return thread.name == "waitForLock"; }));
    for (const AllocationSite& site : profile.allocationSites) CHECK_EQ(site.liveCount, 0U);
    const ProfiledFunction* blocked = named(profile, "waitForLock");
    CHECK(blocked != nullptr && blocked->waitMs > 70);
}

TEST("profil : plantage") {
    const Project project = profiled({"crash"});
    const Profile& profile = project.profile;
    CHECK_EQ(profile.crashes.size(), 1U);
    if (profile.crashes.empty()) return;
    CHECK_EQ(profile.crashes[0].kind, "pointeur nul déréférencé");
    CHECK(profile.crashes[0].stack.size() >= 3);
    if (profile.crashes[0].stack.empty()) return;
    CHECK_EQ(profile.crashes[0].stack.front().function, "writeThrough");
    CHECK(std::ranges::any_of(profile.crashes[0].stack, [](const StackFrame& frame) {
        return frame.function == "crashNull" && !frame.functionId.empty();
    }));
    CHECK(profile.exitCode != 0);
    CHECK(reported(project, "bug-runtime-crash"));
}

TEST("profil : exception non attrapée") {
    const Profile profile = profiled({"throw"}).profile;
    CHECK_EQ(profile.crashes.size(), 1U);
    if (profile.crashes.empty()) return;
    CHECK(std::ranges::any_of(profile.crashes[0].stack,
                              [](const StackFrame& frame) { return frame.function == "main"; }));
}

TEST("profil : durée limitée, code de sortie et arguments") {
    const Profile stopped = profiled({"forever"}, 1).profile;
    CHECK(stopped.stopped);
    CHECK(stopped.durationMs < 5000);
    CHECK(!stopped.functions.empty());
    const Profile echo = profiled({"echo", "a b\"c\\"}).profile;
    CHECK_EQ(echo.exitCode, 7);
    CHECK_EQ(echo.arguments.size(), 2U);
}

TEST("profil : aller-retour JSON") {
    const Project project = profiled({"memory"});
    const Project copy = projectFromJson(nlohmann::json::parse(projectToJson(project).dump()));
    CHECK_EQ(copy.profile.program, project.profile.program);
    CHECK_EQ(copy.profile.functions.size(), project.profile.functions.size());
    CHECK_EQ(copy.profile.allocationSites.size(), project.profile.allocationSites.size());
}

#endif
