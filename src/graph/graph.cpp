#include "graph/graph.hpp"

#include <algorithm>
#include <map>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace dragon_eyes {

namespace {

constexpr std::size_t kNone = static_cast<std::size_t>(-1);

class Builder {
public:
    Builder(const Project& project, const GraphOptions& options)
        : project_(project), options_(options) {}

    Graph run() {
        addFiles();
        addClasses();
        addFunctions();
        addGlobals();
        addEdges();
        addIssues();
        return std::move(graph_);
    }

private:
    using Index = std::unordered_map<std::string, std::size_t>;

    static std::size_t find(const Index& index, const std::string& key) {
        const auto it = index.find(key);
        return it == index.end() ? kNone : it->second;
    }

    std::size_t addNode(std::string id, std::string label, NodeKind kind, const Location& at,
                        unsigned size) {
        Node node;
        node.id = std::move(id);
        node.label = std::move(label);
        node.kind = kind;
        node.file = at.file;
        node.line = at.line;
        node.size = size;
        graph_.nodes.push_back(std::move(node));
        return graph_.nodes.size() - 1;
    }

    /// Les fichiers servent de repli aux symboles sans classe, sauf au niveau symbole.
    void addFiles() {
        if (options_.level == GraphLevel::Symbol) return;
        for (const auto& file : project_.files) {
            files_[file.path] =
                addNode(file.path, file.path, NodeKind::File, {file.path, 1, 1}, file.codeLines);
        }
    }

    void addClasses() {
        for (const auto& info : project_.classes) {
            symbols_[info.id] = options_.level == GraphLevel::File
                                    ? find(files_, info.location.file)
                                    : addNode(info.id, info.qualifiedName, NodeKind::Class,
                                              info.location, info.endLine - info.location.line + 1);
        }
    }

    void addFunctions() {
        for (const auto& function : project_.functions) {
            std::size_t node = kNone;
            if (options_.level == GraphLevel::Symbol) {
                node = addNode(function.id, function.qualifiedName, NodeKind::Function,
                               function.location, function.metrics.lines);
            } else if (options_.level == GraphLevel::Class) {
                node = find(symbols_, function.classId);
            }
            if (node == kNone) node = find(files_, function.location.file);
            symbols_[function.id] = node;
            if (node == kNone) continue;
            auto& complexity = graph_.nodes[node].complexity;
            complexity = std::max(complexity, function.metrics.cyclomatic);
        }
    }

    void addGlobals() {
        for (const auto& global : project_.globals) {
            symbols_[global.id] =
                options_.level == GraphLevel::Symbol
                    ? addNode(global.id, global.qualifiedName, NodeKind::Global, global.location, 1)
                    : find(files_, global.location.file);
        }
    }

    void link(std::size_t from, std::size_t to, EdgeKind kind) {
        if (from == kNone || to == kNone || from == to) return;
        if (!options_.kinds.empty() && !options_.kinds.contains(kind)) return;
        ++weights_[{from, to, kind}];
    }

    /// Relie un symbole à ceux que désigne le champ `target` de chaque élément.
    template <typename Item>
    void linkAll(const std::string& symbol, const std::vector<Item>& items,
                 std::string Item::*target, EdgeKind kind) {
        const std::size_t from = find(symbols_, symbol);
        for (const Item& item : items) link(from, find(symbols_, item.*target), kind);
    }

    void addEdges() {
        for (const auto& file : project_.files) {
            for (const auto& include : file.includes) {
                if (options_.runtimeOnly && include.typeOnly) continue;
                link(find(files_, file.path), find(files_, include.target), EdgeKind::Include);
            }
        }
        for (const auto& info : project_.classes) {
            linkAll(info.id, info.bases, &BaseClass::id, EdgeKind::Inherit);
            linkAll(info.id, info.fields, &Field::classId, EdgeKind::Compose);
        }
        for (const auto& function : project_.functions) {
            linkAll(function.id, function.calls, &Call::calleeId, EdgeKind::Call);
            linkAll(function.id, function.globals, &GlobalUse::globalId, EdgeKind::GlobalUse);
        }
        for (const auto& [key, weight] : weights_) {
            const auto& [from, to, kind] = key;
            graph_.edges.push_back({from, to, kind, weight});
        }
    }

    void addIssues() {
        for (const auto& issue : project_.issues) {
            std::size_t node = find(symbols_, issue.symbolId);
            if (node == kNone) node = find(files_, issue.location.file);
            if (node == kNone) continue;
            switch (issue.severity) {
                case Severity::Error: ++graph_.nodes[node].errors; break;
                case Severity::Warning: ++graph_.nodes[node].warnings; break;
                case Severity::Info: ++graph_.nodes[node].infos; break;
            }
        }
    }

    const Project& project_;
    const GraphOptions& options_;
    Graph graph_;
    Index files_;
    Index symbols_;
    std::map<std::tuple<std::size_t, std::size_t, EdgeKind>, unsigned> weights_;
};

/// Algorithme de Tarjan, itératif : un graphe profond ferait déborder la pile.
class CycleFinder {
public:
    explicit CycleFinder(const Graph& graph)
        : successors_(graph.nodes.size()),
          order_(graph.nodes.size(), kNone),
          low_(graph.nodes.size(), 0),
          active_(graph.nodes.size(), false) {
        for (const Edge& edge : graph.edges) successors_[edge.from].push_back(edge.to);
    }

    std::vector<std::vector<std::size_t>> run() {
        for (std::size_t start = 0; start < order_.size(); ++start) {
            if (order_[start] != kNone) continue;
            enter(start);
            while (!work_.empty()) advance();
        }
        return std::move(cycles_);
    }

private:
    struct Frame {
        std::size_t node;
        std::size_t next;
    };

    void enter(std::size_t node) {
        order_[node] = low_[node] = counter_++;
        path_.push_back(node);
        active_[node] = true;
        work_.push_back({node, 0});
    }

    void advance() {
        Frame& frame = work_.back();
        const std::size_t node = frame.node;
        if (frame.next < successors_[node].size()) {
            const std::size_t target = successors_[node][frame.next++];
            if (order_[target] == kNone) {
                enter(target);
            } else if (active_[target]) {
                low_[node] = std::min(low_[node], order_[target]);
            }
            return;
        }
        work_.pop_back();
        if (!work_.empty()) {
            const std::size_t parent = work_.back().node;
            low_[parent] = std::min(low_[parent], low_[node]);
        }
        if (low_[node] == order_[node]) collect(node);
    }

    void collect(std::size_t root) {
        const auto first = std::ranges::find(path_, root);
        std::vector<std::size_t> component(first, path_.end());
        path_.erase(first, path_.end());
        for (const std::size_t member : component) active_[member] = false;
        if (component.size() > 1) cycles_.push_back(std::move(component));
    }

    std::vector<std::vector<std::size_t>> successors_;
    std::vector<std::size_t> order_;
    std::vector<std::size_t> low_;
    std::vector<bool> active_;
    std::vector<std::size_t> path_;
    std::vector<Frame> work_;
    std::vector<std::vector<std::size_t>> cycles_;
    std::size_t counter_ = 0;
};

}  // namespace

Graph buildGraph(const Project& project, const GraphOptions& options) {
    return Builder(project, options).run();
}

std::vector<std::vector<std::size_t>> findCycles(const Graph& graph) {
    return CycleFinder(graph).run();
}

}  // namespace dragon_eyes
