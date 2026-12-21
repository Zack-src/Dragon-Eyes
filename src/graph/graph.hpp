// Graphe orienté des dépendances du projet.
#pragma once

#include <set>
#include <string>
#include <vector>

#include "dragon_eyes/model.hpp"

namespace dragon_eyes {

enum class NodeKind { File, Class, Function, Global };
enum class EdgeKind { Include, Call, Inherit, Compose, GlobalUse };
/// Granularité : les relations sont ramenées au niveau demandé.
enum class GraphLevel { File, Class, Symbol };

struct Node {
    std::string id;
    std::string label;
    NodeKind kind = NodeKind::File;
    std::string file;
    unsigned line = 0;
    unsigned size = 0;        ///< Lignes de code, pour dimensionner le nœud.
    unsigned complexity = 0;  ///< Complexité cyclomatique maximale contenue.
    unsigned errors = 0;
    unsigned warnings = 0;
    unsigned infos = 0;
};

struct Edge {
    std::size_t from = 0;
    std::size_t to = 0;
    EdgeKind kind = EdgeKind::Include;
    unsigned weight = 1;  ///< Nombre de relations fusionnées.
};

struct Graph {
    std::vector<Node> nodes;
    std::vector<Edge> edges;
};

struct GraphOptions {
    GraphLevel level = GraphLevel::File;
    bool runtimeOnly = false;  ///< Sans les inclusions qui n'apportent que des types.
    std::set<EdgeKind> kinds;  ///< Vide = toutes.
};

Graph buildGraph(const Project& project, const GraphOptions& options = {});

/// Composantes fortement connexes d'au moins deux nœuds.
std::vector<std::vector<std::size_t>> findCycles(const Graph& graph);

}  // namespace dragon_eyes
