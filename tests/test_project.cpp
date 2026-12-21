#include <algorithm>
#include <filesystem>

#include "cli/options.hpp"
#include "project/loader.hpp"
#include "project/xml.hpp"
#include "test.hpp"
#include "util/files.hpp"

using namespace dragon_eyes;
namespace fs = std::filesystem;

namespace {

bool has(const std::vector<std::string>& list, const std::string& value) {
    return std::ranges::find(list, value) != list.end();
}

const TranslationUnit* unitNamed(const ProjectSources& sources, const std::string& name) {
    const auto it = std::ranges::find_if(sources.units, [&](const TranslationUnit& unit) {
        return toUtf8(unit.file.filename()) == name;
    });
    return it == sources.units.end() ? nullptr : &*it;
}

}  // namespace

TEST("ligne de commande") {
    const auto words = splitCommandLine(R"(cc "-DNAME=a b" -DX=\"y\" 'q r' C:\src\a.c "")");
    CHECK_EQ(words.size(), 6U);
    CHECK_EQ(words[1], "-DNAME=a b");
    CHECK_EQ(words[2], "-DX=\"y\"");
    CHECK_EQ(words[3], "q r");
    CHECK_EQ(words[4], "C:\\src\\a.c");
    CHECK_EQ(words[5], "");
}

TEST("options dangereuses écartées") {
    const auto kept = sanitizeArguments({"clang++", "-fplugin=evil.so", "-Xclang", "-load",
                                         "-Xclang", "evil.so", "-DOK", "-std=c++17", "-c", "a.cpp"},
                                        fs::current_path());
    CHECK_EQ(kept.size(), 2U);
    CHECK(has(kept, "-DOK"));
    CHECK(has(kept, "-std=c++17"));
}

TEST("chemin absolu Unix distinct d'une option MSVC") {
    const auto kept = sanitizeArguments({"/usr/bin/c++", "-DA", "/Users/me/main.cpp"}, "/");
    CHECK_EQ(kept.size(), 1U);
}

TEST("options MSVC traduites") {
    const auto kept = sanitizeArguments(
        {"cl.exe", "/DWIN32", "/D", "A=1", "/std:c++latest", "/W4", "/Iinc"}, fs::current_path());
    CHECK(has(kept, "-DWIN32"));
    CHECK(has(kept, "-DA=1"));
    CHECK(has(kept, "-std=c++23"));
    CHECK(has(kept, "-I" + toUtf8(normalized(fs::current_path() / "inc"))));
    CHECK_EQ(kept.size(), 4U);
}

TEST("xml") {
    const auto root =
        xml::parse("<?xml version='1.0'?><!-- c --><a x=\"1 &lt; 2\"><b/>t&amp;u<c>v</c></a>");
    CHECK_EQ(root.name, "a");
    CHECK_EQ(root.attribute("x"), "1 < 2");
    CHECK_EQ(root.text, "t&u");
    CHECK_EQ(root.children.size(), 2U);
    CHECK_EQ(root.children[1].text, "v");
    for (const char* broken : {"", "<", "<a", "<a b", "<a b=", "<a b='", "</a>", "<a><b></a>"}) {
        xml::parse(broken);
    }
}

TEST("solution Visual Studio") {
    Config config;
    const auto sources = loadProject(fromUtf8(FIXTURES "/msbuild"), config);
    CHECK_EQ(sources.name, "Demo");
    CHECK_EQ(sources.units.size(), 3U);
    const auto* unit = unitNamed(sources, "app.cpp");
    CHECK(unit != nullptr);
    if (unit == nullptr) return;
    CHECK(has(unit->arguments, "-std=c++17"));
    CHECK(has(unit->arguments, "-DDEBUG_BUILD"));
    CHECK(!has(unit->arguments, "-DRELEASE_BUILD"));
    CHECK(has(unit->arguments, "-DFROM_PROPS=7"));
    CHECK(has(unit->arguments, "-DUNICODE"));
    const std::string include = toUtf8(normalized(fromUtf8(FIXTURES "/msbuild/shared")));
    CHECK(has(unit->arguments, "-I" + include));
    CHECK(unitNamed(sources, "ignored.cpp") == nullptr);
    CHECK(has(unitNamed(sources, "legacy.c")->arguments, "-std=c11"));
}

TEST("configuration Release") {
    Config config;
    config.configuration = "Release";
    const auto sources = loadProject(fromUtf8(FIXTURES "/msbuild/Demo.sln"), config);
    CHECK(has(unitNamed(sources, "app.cpp")->arguments, "-DRELEASE_BUILD"));
    CHECK(unitNamed(sources, "ignored.cpp") != nullptr);
}

TEST("projet Linux de Visual Studio : sa norme") {
    const auto sources = loadProject(fromUtf8(FIXTURES "/linux/App.vcxproj"), Config{});
    const auto* unit = unitNamed(sources, "app.cpp");
    CHECK(unit != nullptr);
    if (unit == nullptr) return;
    CHECK(has(unit->arguments, "-std=gnu++20"));
}

TEST("Makefile") {
    const auto sources = loadProject(fromUtf8(FIXTURES "/makefile"), Config{});
    const auto* unit = unitNamed(sources, "tool.c");
    CHECK(unit != nullptr);
    if (unit == nullptr) return;
    CHECK(has(unit->arguments, "-DLEVEL=3"));
    CHECK(has(unit->arguments, "-std=c99"));
    CHECK(has(unit->arguments, "-I" + toUtf8(normalized(fromUtf8(FIXTURES "/makefile/inc")))));
}

TEST("sous-dossier : build décrit par un dossier parent") {
    const auto sources = loadProject(fromUtf8(FIXTURES "/msbuild/nested"), Config{});
    CHECK_EQ(sources.name, "nested");
    CHECK_EQ(sources.units.size(), 1U);
    if (sources.units.empty()) return;
    CHECK(has(sources.units[0].arguments, "-DFROM_PROPS=7"));
}

TEST("chemin inexistant") {
    bool thrown = false;
    try {
        loadProject(fromUtf8(FIXTURES "/absent"), Config{});
    } catch (const std::runtime_error&) {
        thrown = true;
    }
    CHECK(thrown);
}

TEST("options de la CLI") {
    const auto options = parseOptions({"graph", "./src", "--include-only", "--format=json", "-j4",
                                       "-I", "inc", "--fail-on=error"});
    CHECK_EQ(options.command, "graph");
    CHECK_EQ(options.path, "./src");
    CHECK_EQ(options.format, "json");
    CHECK_EQ(options.jobs.value_or(0), 4U);
    CHECK_EQ(options.includes.size(), 1U);
    CHECK(options.graph.kinds == std::set<EdgeKind>{EdgeKind::Include});
    for (const std::vector<std::string>& bad : std::vector<std::vector<std::string>>{
             {"scan", "--nope"}, {"scan", "--format"}, {"scan", "a", "b"}, {"scan", "-jx"}}) {
        bool thrown = false;
        try {
            parseOptions(bad);
        } catch (const UsageError&) {
            thrown = true;
        }
        CHECK(thrown);
    }
}
