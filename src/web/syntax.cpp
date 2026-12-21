#include "web/syntax.hpp"

#include <string>

#include "util/files.hpp"

extern "C" {
const TSLanguage* tree_sitter_javascript(void);
const TSLanguage* tree_sitter_typescript(void);
const TSLanguage* tree_sitter_tsx(void);
}

namespace dragon_eyes::web {

namespace {

const TSLanguage* grammarFor(std::string_view path) {
    const std::string name = lowercase(std::string(path));
    if (name.ends_with(".tsx")) return tree_sitter_tsx();
    if (name.ends_with(".ts") || name.ends_with(".mts") || name.ends_with(".cts")) {
        return tree_sitter_typescript();
    }
    return tree_sitter_javascript();  // JSX compris.
}

}  // namespace

Tree parse(std::string_view path, std::string_view source) {
    const std::unique_ptr<TSParser, void (*)(TSParser*)> parser(ts_parser_new(), ts_parser_delete);
    if (!ts_parser_set_language(parser.get(), grammarFor(path))) return nullptr;
    return Tree(ts_parser_parse_string(parser.get(), nullptr, source.data(),
                                       static_cast<uint32_t>(source.size())));
}

std::vector<TSNode> childrenOf(TSNode node) {
    std::vector<TSNode> children;
    if (ts_node_is_null(node)) return children;
    TSTreeCursor cursor = ts_tree_cursor_new(node);
    if (ts_tree_cursor_goto_first_child(&cursor)) {
        do {
            children.push_back(ts_tree_cursor_current_node(&cursor));
        } while (ts_tree_cursor_goto_next_sibling(&cursor));
    }
    ts_tree_cursor_delete(&cursor);
    return children;
}

}  // namespace dragon_eyes::web
