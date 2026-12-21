#include "graph/graph.hpp"
#include "test.hpp"

using namespace dragon_eyes;

namespace {

Graph makeGraph(std::size_t count, const std::vector<std::pair<std::size_t, std::size_t>>& links) {
    Graph graph;
    graph.nodes.resize(count);
    for (const auto& [from, to] : links) graph.edges.push_back({from, to, EdgeKind::Call, 1});
    return graph;
}

}  // namespace

TEST("cycles") {
    CHECK(findCycles(makeGraph(4, {{0, 1}, {1, 2}, {0, 2}, {2, 3}})).empty());
    const auto cycles = findCycles(makeGraph(6, {{0, 1}, {1, 2}, {2, 0}, {2, 3}, {4, 5}, {5, 4}}));
    CHECK_EQ(cycles.size(), 2U);
    CHECK_EQ(cycles[0].size() + cycles[1].size(), 5U);
}

TEST("graphe profond sans récursion") {
    std::vector<std::pair<std::size_t, std::size_t>> links;
    constexpr std::size_t kDepth = 200000;
    for (std::size_t i = 0; i + 1 < kDepth; ++i) links.emplace_back(i, i + 1);
    CHECK(findCycles(makeGraph(kDepth, links)).empty());
}

TEST("niveaux et filtres") {
    Project project;
    for (const char* path : {"a.cpp", "b.hpp"}) {
        FileInfo file;
        file.path = path;
        project.files.push_back(file);
    }
    project.files[0].includes.push_back({"b.hpp", "b.hpp", 1, true, false});
    FunctionInfo caller;
    caller.id = "caller";
    caller.location = {"a.cpp", 1, 1};
    FunctionInfo callee;
    callee.id = "callee";
    callee.location = {"b.hpp", 1, 1};
    for (int i = 0; i < 3; ++i) {
        Call call;
        call.calleeId = "callee";
        caller.calls.push_back(call);
    }
    project.functions = {caller, callee};

    const Graph files = buildGraph(project);
    CHECK_EQ(files.nodes.size(), 2U);
    CHECK_EQ(files.edges.size(), 2U);
    const Graph includes = buildGraph(project, {GraphLevel::File, false, {EdgeKind::Include}});
    CHECK_EQ(includes.edges.size(), 1U);
    const Graph symbols = buildGraph(project, {GraphLevel::Symbol, false, {}});
    CHECK_EQ(symbols.nodes.size(), 2U);
    CHECK_EQ(symbols.edges.size(), 1U);
    CHECK_EQ(symbols.edges[0].weight, 3U);
}
