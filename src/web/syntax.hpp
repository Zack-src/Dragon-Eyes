// Enveloppe minimale de tree-sitter pour le code web (JavaScript, TypeScript, JSX).
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <tree_sitter/api.h>

namespace dragon_eyes::web {

struct TreeDeleter {
    void operator()(TSTree* tree) const { ts_tree_delete(tree); }
};
using Tree = std::unique_ptr<TSTree, TreeDeleter>;

/// Arbre syntaxique, avec la grammaire choisie d'après l'extension. Nul si illisible.
Tree parse(std::string_view path, std::string_view source);

/// Arbre d'un texte selon la grammaire donnée.
Tree parseWith(const TSLanguage* grammar, std::string_view source);

std::vector<TSNode> childrenOf(TSNode node);

/// Appelle `visit` sur chaque nœud sous `root`, sans récursion.
template <typename Visit>
void walk(TSNode root, const Visit& visit) {
    if (ts_node_is_null(root)) return;
    std::vector<TSNode> pending{root};
    // Un seul curseur : childrenOf() allouerait deux fois par nœud.
    TSTreeCursor cursor = ts_tree_cursor_new(root);
    const std::unique_ptr<TSTreeCursor, void (*)(TSTreeCursor*)> owner(&cursor,
                                                                       ts_tree_cursor_delete);
    while (!pending.empty()) {
        const TSNode node = pending.back();
        pending.pop_back();
        visit(node);
        ts_tree_cursor_reset(&cursor, node);
        if (!ts_tree_cursor_goto_first_child(&cursor)) continue;
        do {
            pending.push_back(ts_tree_cursor_current_node(&cursor));
        } while (ts_tree_cursor_goto_next_sibling(&cursor));
    }
}

/// Texte d'un nœud sur une ligne, abrégé, pour un message.
std::string excerpt(TSNode node, std::string_view source);

inline std::string_view typeOf(TSNode node) {
    return ts_node_is_null(node) ? std::string_view{} : std::string_view{ts_node_type(node)};
}

/// Nul si absent, et aussi pour un nœud nul, que tree-sitter lui-même ne supporte pas.
inline TSNode field(TSNode node, std::string_view name) {
    if (ts_node_is_null(node)) return node;
    return ts_node_child_by_field_name(node, name.data(), static_cast<uint32_t>(name.size()));
}

/// Comme field() : un nœud nul n'a pas d'enfant, là où tree-sitter planterait.
inline TSNode namedChild(TSNode node, uint32_t index) {
    return ts_node_is_null(node) ? node : ts_node_named_child(node, index);
}

inline std::string_view textOf(TSNode node, std::string_view source) {
    if (ts_node_is_null(node)) return {};
    return source.substr(ts_node_start_byte(node),
                         ts_node_end_byte(node) - ts_node_start_byte(node));
}

inline unsigned lineOf(TSNode node) { return ts_node_start_point(node).row + 1; }
inline unsigned endLineOf(TSNode node) { return ts_node_end_point(node).row + 1; }

}  // namespace dragon_eyes::web
