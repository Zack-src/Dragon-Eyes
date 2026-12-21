#include <algorithm>
#include <sstream>

#include "report/exporters.hpp"
#include "report/serialization.hpp"
#include "test.hpp"

using namespace dragon_eyes;

namespace {

Project sample() {
    Project project;
    project.name = "démo";
    project.root = "/tmp/demo";
    FileInfo file;
    file.path = "dossier é/a b.cpp";
    file.codeLines = 10;
    project.files.push_back(file);
    Issue issue;
    issue.ruleId = "bug-logic";
    issue.severity = Severity::Error;
    issue.category = Category::Bug;
    issue.location = {file.path, 3, 0};
    issue.message = "</script><script>alert(1)</script>";
    issue.suggestion = "octet invalide : \xFF";
    project.issues.push_back(issue);
    FunctionInfo function;
    function.id = "f";
    function.qualifiedName = "f\"g";
    function.location = issue.location;
    function.isDefinition = true;
    function.facts.push_back({FactKind::UsingNamespaceInHeader, issue.location, "x", 2});
    project.functions.push_back(function);
    return project;
}

std::string exportAs(const std::string& format) {
    const RuleSet rules = builtinRules();
    const auto exporters = builtinExporters(rules);
    const auto it = std::ranges::find_if(
        exporters, [&](const auto& exporter) { return exporter->name() == format; });
    std::ostringstream out;
    (*it)->write(sample(), out);
    return out.str();
}

}  // namespace

TEST("aller-retour JSON") {
    Project original = sample();
    original.issues[0].suggestion = "ok";
    const Project copy = projectFromJson(nlohmann::json::parse(projectToJson(original).dump()));
    CHECK_EQ(copy.name, original.name);
    CHECK_EQ(copy.issues.size(), 1U);
    CHECK(copy.issues[0].severity == Severity::Error);
    CHECK(copy.functions[0].facts[0].kind == FactKind::UsingNamespaceInHeader);
    CHECK_EQ(copy.functions[0].facts[0].loopDepth, 2U);
}

TEST("SARIF valide") {
    const auto document = nlohmann::json::parse(exportAs("sarif"));
    const auto& run = document["runs"][0];
    CHECK(run["tool"]["driver"]["rules"].size() > 40);
    const auto& place = run["results"][0]["locations"][0]["physicalLocation"];
    CHECK_EQ(place["artifactLocation"]["uri"].get<std::string>(), "dossier%20%C3%A9/a%20b.cpp");
    CHECK_EQ(place["region"]["startColumn"].get<int>(), 1);
}

TEST("HTML : le contenu analysé ne peut pas sortir du script") {
    const std::string page = exportAs("html");
    CHECK(page.find("<script>alert") == std::string::npos);
    CHECK(page.find("DRAGON_EYES_DATA") == std::string::npos);
    CHECK(page.find("\\u003c/script>") != std::string::npos);
}

TEST("DOT : guillemets échappés") {
    std::ostringstream out;
    writeDot(buildGraph(sample(), {GraphLevel::Symbol, false, {}}), out);
    CHECK(out.str().find("f\\\"g") != std::string::npos);
}

TEST("identifiants de règles uniques") {
    std::vector<std::string> ids;
    for (const auto& rule : builtinRules()) ids.push_back(rule->info().id);
    std::ranges::sort(ids);
    CHECK(std::ranges::adjacent_find(ids) == ids.end());
}

TEST("score") {
    CHECK_EQ(computeScore({}, 1000), 100.0);
    const std::vector<Issue> one(1);
    const std::vector<Issue> many(50);
    CHECK(computeScore(one, 1000) > computeScore(many, 1000));
    CHECK(computeScore(many, 10000) > computeScore(many, 1000));
}
