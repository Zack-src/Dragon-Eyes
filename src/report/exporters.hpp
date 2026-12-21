// Formats de sortie intégrés.
#pragma once

#include <memory>
#include <ostream>
#include <vector>

#include "analysis/engine.hpp"
#include "dragon_eyes/plugin.hpp"
#include "graph/graph.hpp"

namespace dragon_eyes {

using ExporterSet = std::vector<std::unique_ptr<Exporter>>;

/// json, html, sarif, dot et text. `rules` décrit les règles dans le SARIF et doit
/// survivre aux exporteurs.
ExporterSet builtinExporters(const RuleSet& rules);

void writeDot(const Graph& graph, std::ostream& out);

/// Rapport lisible dans un terminal, avec couleurs ANSI facultatives.
void writeText(const Project& project, std::ostream& out, bool colors);

}  // namespace dragon_eyes
