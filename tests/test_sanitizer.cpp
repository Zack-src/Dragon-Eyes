// Lecture des rapports de sanitizers, et exécution du programme de tests/sanitized.
#include <algorithm>

#include "analysis/engine.hpp"
#include "parser/parser.hpp"
#include "profile/sanitizer.hpp"
#include "profile/sanitizer_log.hpp"
#include "project/loader.hpp"
#include "report/serialization.hpp"
#include "test.hpp"
#include "util/files.hpp"

using namespace dragon_eyes;

TEST("rapport AddressSanitizer") {
    const SanitizerLog log = parseSanitizerLog(R"(
=================================================================
==42==ERROR: AddressSanitizer: heap-use-after-free on address 0x602000000014 at pc 0x55d bp 0x7ff sp 0x7fe
READ of size 4 at 0x602000000014 thread T0
    #0 0x55d1 in (anonymous namespace)::read(int const*) /src/my project/a.cpp:20:12
    #1 0x55d2 in main /src/my project/a.cpp:50
    #2 0x7f03 in __libc_start_main (/lib/libc.so.6+0x29d8f) (BuildId: 12ab)

0x602000000014 is located 4 bytes inside of 16-byte region [0x602000000010,0x602000000020)
freed by thread T0 here:
    #0 0x7f04 in operator delete[](void*) (/lib/libasan.so.8+0xdd)
    #1 0x55d5 in release(int const*) /src/my project/a.cpp:14

previously allocated by thread T0 here:
    #0 0x7f06 in operator new[](unsigned long) (/lib/libasan.so.8+0xdc)

SUMMARY: AddressSanitizer: heap-use-after-free /src/my project/a.cpp:20 in read
Shadow bytes around the buggy address:
  0x0c047fff7fb0: 00 00 00 00
==42==ABORTING
)");
    CHECK_EQ(log.findings.size(), 1U);
    if (log.findings.empty()) return;
    const SanitizerFinding& finding = log.findings[0];
    CHECK_EQ(finding.tool, "AddressSanitizer");
    CHECK_EQ(finding.kind, "heap-use-after-free");
    CHECK_EQ(finding.detail, "lecture de 4 octet(s)");
    CHECK_EQ(finding.stacks.size(), 3U);
    if (finding.stacks.size() != 3) return;
    CHECK_EQ(finding.stacks[0].frames.size(), 3U);
    CHECK_EQ(finding.stacks[0].frames[0].file, "/src/my project/a.cpp");
    CHECK_EQ(finding.stacks[0].frames[0].line, 20U);
    CHECK_EQ(finding.stacks[0].frames[0].function, "(anonymous namespace)::read(int const*)");
    CHECK_EQ(finding.stacks[0].frames[2].module, "libc.so.6");
    CHECK_EQ(finding.stacks[1].title, "Libérée ici");
    CHECK_EQ(finding.stacks[1].frames[0].function, "operator delete[](void*)");
    CHECK_EQ(finding.stacks[2].title, "Allouée ici");
}

TEST("rapport AddressSanitizer de Visual Studio") {
    const SanitizerLog log = parseSanitizerLog(
        "==7==ERROR: AddressSanitizer: access-violation on unknown address 0x000000000000\r\n"
        "==7==The signal is caused by a WRITE memory access.\r\n"
        "==7==Hint: address points to the zero page.\r\n"
        "    #0 0x7ff6 in `anonymous namespace'::write C:\\my src\\a.cpp:9\r\n"
        "    #1 0x7ff7 in BaseThreadInitThunk+0x1c (C:\\WINDOWS\\KERNEL32.DLL+0x18001259c)\r\n"
        "SUMMARY: AddressSanitizer: access-violation C:\\my src\\a.cpp:9 in write\r\n");
    CHECK_EQ(log.findings.size(), 1U);
    if (log.findings.empty() || log.findings[0].stacks.empty()) return;
    CHECK_EQ(log.findings[0].detail, "pointeur nul");
    const auto& frames = log.findings[0].stacks[0].frames;
    CHECK_EQ(frames.size(), 2U);
    CHECK_EQ(frames[0].line, 9U);
    CHECK(frames[0].file.ends_with("a.cpp"));
    CHECK_EQ(frames[0].function, "`anonymous namespace'::write");
    CHECK_EQ(frames[1].module, "KERNEL32.DLL");
}

TEST("rapport de fuites") {
    const SanitizerLog log = parseSanitizerLog(R"(
==9==ERROR: LeakSanitizer: detected memory leaks

Direct leak of 40 byte(s) in 2 object(s) allocated from:
    #0 0x7f in malloc (/lib/libasan.so.8+0xfb)
    #1 0x55 in leak() /src/a.cpp:30

Indirect leak of 8 byte(s) in 1 object(s) allocated from:
    #0 0x7f in malloc (/lib/libasan.so.8+0xfb)

SUMMARY: AddressSanitizer: 48 byte(s) leaked in 3 allocation(s).
)");
    CHECK_EQ(log.findings.size(), 1U);
    if (log.findings.empty()) return;
    CHECK_EQ(log.findings[0].kind, "leak");
    CHECK_EQ(log.findings[0].detail, "2 bloc(s), 40 octets");
    CHECK_EQ(log.findings[0].stacks.size(), 1U);
}

TEST("rapport ThreadSanitizer") {
    const SanitizerLog log = parseSanitizerLog(R"(
==================
WARNING: ThreadSanitizer: data race (pid=12)
  Write of size 4 at 0x5561 by thread T2:
    #0 increment() /src/a.cpp:40 (app+0x1234) (BuildId: ab)
    #1 <null> <null> (libstdc++.so.6+0xdc252)

  Previous write of size 4 at 0x5561 by thread T1:
    #0 increment() /src/a.cpp:40 (app+0x1234)

  Location is global 'shared' of size 4 at 0x5561 (app+0x4014)

  Thread T2 (tid=14, running) created by main thread at:
    #0 pthread_create <null> (libtsan.so.2+0x63)
    #1 main /src/a.cpp:60 (app+0x1300)

SUMMARY: ThreadSanitizer: data race /src/a.cpp:40 in increment()
==================
FATAL: ThreadSanitizer: unexpected memory mapping 0x62
)");
    CHECK_EQ(log.findings.size(), 1U);
    CHECK_EQ(log.failures.size(), 1U);
    if (log.findings.empty()) return;
    const SanitizerFinding& finding = log.findings[0];
    CHECK_EQ(finding.kind, "data race");
    CHECK_EQ(finding.detail, "écriture de 4 octet(s), variable « shared »");
    CHECK_EQ(finding.stacks.size(), 3U);
    if (finding.stacks.size() != 3) return;
    CHECK_EQ(finding.stacks[0].frames[0].line, 40U);
    CHECK_EQ(finding.stacks[0].frames[0].function, "increment()");
    CHECK_EQ(finding.stacks[0].frames[1].function, "");
    CHECK_EQ(finding.stacks[1].title, "Accès précédent");
    CHECK_EQ(finding.stacks[2].title, "Fil créé ici");
    CHECK_EQ(finding.stacks[2].frames[0].function, "pthread_create");
}

TEST("rapport UndefinedBehaviorSanitizer") {
    const SanitizerLog log = parseSanitizerLog(
        "../src/a.cpp:12:9: runtime error: signed integer overflow: 1 + 2147483647 cannot be "
        "represented in type 'int'\n"
        "C:\\src\\b.cpp:3:4: runtime error: division by zero\n"
        "    #0 0x1 in divide(int) C:\\src\\b.cpp:3:4\n"
        "    #1 0x2 in main C:\\src\\b.cpp:8:1\n"
        "/src/c.cpp:5:6: runtime error: load of null pointer of type 'int'\n"
        "    #0 0x3 in operator new[](unsigned long) ??:?\n");
    CHECK_EQ(log.findings.size(), 3U);
    if (log.findings.size() != 3) return;
    // Sans ligne dans la pile, celle du message reste.
    CHECK_EQ(log.findings[2].stacks[0].frames[0].line, 5U);
    CHECK_EQ(log.findings[0].kind, "signed integer overflow");
    CHECK_EQ(log.findings[0].stacks[0].frames[0].line, 12U);
    CHECK_EQ(log.findings[0].stacks[0].frames[0].file, "../src/a.cpp");
    CHECK_EQ(log.findings[1].stacks.size(), 1U);
    CHECK_EQ(log.findings[1].stacks[0].frames.size(), 2U);
}

#ifdef SANITIZED_PROGRAM

namespace {

Project sanitized(const std::string& program, const std::string& mode) {
    static const Project scanned = [] {
        const Config config;
        std::vector<std::string> notes;
        return parseProject(loadProject(fromUtf8(SANITIZED_SOURCES), config), config, notes);
    }();
    Project project = scanned;
    project.sanitizer = runSanitized({program, mode}, 0, project);
    for (const auto& note : project.sanitizer.notes) std::cerr << "  note : " << note << '\n';
    analyze(project, builtinRules(), Config{});
    return project;
}

/// Vrai si la règle signale un problème dans cette fonction.
bool reportedIn(const Project& project, const std::string& rule, const std::string& name) {
    return std::ranges::any_of(project.issues, [&](const Issue& issue) {
        const auto function =
            std::ranges::find(project.functions, issue.symbolId, &FunctionInfo::id);
        return issue.ruleId == rule && function != project.functions.end() &&
               function->name == name;
    });
}

}  // namespace

TEST("sanitize : erreurs mémoire") {
    const Project freed = sanitized(SANITIZED_PROGRAM, "free");
    CHECK_EQ(freed.sanitizer.findings.size(), 1U);
    CHECK(reportedIn(freed, "bug-runtime-memory", "readAfterRelease"));
    CHECK(freed.sanitizer.exitCode != 0);
    CHECK(reportedIn(sanitized(SANITIZED_PROGRAM, "overrun"), "bug-runtime-memory", "readPastEnd"));

    const Project copy = projectFromJson(nlohmann::json::parse(projectToJson(freed).dump()));
    CHECK_EQ(copy.sanitizer.findings.size(), 1U);
}

TEST("sanitize : programme sain") {
    const Project clean = sanitized(SANITIZED_PROGRAM, "clean");
    CHECK(clean.sanitizer.findings.empty());
    CHECK(clean.sanitizer.notes.empty());
    CHECK(!clean.sanitizer.tools.empty());
    CHECK_EQ(clean.sanitizer.exitCode, 0);
}

TEST("sanitize : programme sans sanitizer") {
    const SanitizerRun run = sanitized(PROFILED_PROGRAM, "echo").sanitizer;
    CHECK(run.tools.empty());
    CHECK_EQ(run.notes.size(), 1U);
    CHECK_EQ(run.exitCode, 7);
}

#ifdef __linux__
TEST("sanitize : fuites et comportements indéfinis") {
    CHECK(reportedIn(sanitized(SANITIZED_PROGRAM, "leak"), "bug-runtime-leak", "allocate"));
    CHECK(
        reportedIn(sanitized(SANITIZED_PROGRAM, "undefined"), "bug-runtime-undefined", "overflow"));
}

TEST("sanitize : accès concurrents") {
    const Project project = sanitized(SANITIZED_THREADS, "race");
    // Selon le noyau, ThreadSanitizer peut refuser de démarrer : il faut alors le dire.
    if (project.sanitizer.findings.empty()) {
        CHECK(!project.sanitizer.notes.empty());
        return;
    }
    CHECK(reportedIn(project, "bug-runtime-race", "increment"));
}
#endif

#endif
