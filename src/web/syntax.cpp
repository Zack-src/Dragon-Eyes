#include "web/syntax.hpp"

#include <chrono>
#include <mutex>
#include <set>
#include <string>

#include "util/files.hpp"

extern "C" {
const TSLanguage* tree_sitter_javascript(void);
const TSLanguage* tree_sitter_typescript(void);
const TSLanguage* tree_sitter_tsx(void);
}

namespace dragon_eyes::web {

namespace {

/// Un fichier ordinaire se lit en quelques millisecondes.
constexpr std::chrono::seconds kParseLimit{5};

const char* readChunk(void* payload, uint32_t offset, TSPoint, uint32_t* length) {
    const auto& source = *static_cast<const std::string_view*>(payload);
    *length = offset < source.size() ? static_cast<uint32_t>(source.size() - offset) : 0;
    return *length == 0 ? "" : source.data() + offset;
}

bool isOverdue(TSParseState* state) {
    return std::chrono::steady_clock::now() >
           *static_cast<const std::chrono::steady_clock::time_point*>(state->payload);
}

const TSLanguage* grammarFor(std::string_view path) {
    const std::string name = lowercase(std::string(path));
    if (name.ends_with(".tsx")) return tree_sitter_tsx();
    if (name.ends_with(".ts") || name.ends_with(".mts") || name.ends_with(".cts")) {
        return tree_sitter_typescript();
    }
    return tree_sitter_javascript();  // JSX compris.
}

}  // namespace

Tree parseWith(const TSLanguage* grammar, std::string_view source) {
    // Le même fichier est relu par plusieurs règles : un échec ne se paie qu'une fois.
    static std::mutex guard;
    static std::set<std::pair<const TSLanguage*, std::size_t>> abandoned;
    const std::pair key{grammar, std::hash<std::string_view>{}(source)};
    {
        const std::scoped_lock lock(guard);
        if (abandoned.contains(key)) return nullptr;
    }
    const std::unique_ptr<TSParser, void (*)(TSParser*)> parser(ts_parser_new(), ts_parser_delete);
    if (!ts_parser_set_language(parser.get(), grammar)) return nullptr;

    TSInput input{};
    input.payload = &source;
    input.read = readChunk;
    input.encoding = TSInputEncodingUTF8;
    auto deadline = std::chrono::steady_clock::now() + kParseLimit;
    // Sur du code abîmé, la reprise sur erreur de tree-sitter peut boucler sans fin.
    TSParseOptions options{&deadline, isOverdue};
    Tree tree(ts_parser_parse_with_options(parser.get(), nullptr, input, options));
    if (!tree) {
        const std::scoped_lock lock(guard);
        abandoned.insert(key);
    }
    return tree;
}

Tree parse(std::string_view path, std::string_view source) {
    return parseWith(grammarFor(path), source);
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

std::string excerpt(TSNode node, std::string_view source) {
    constexpr std::size_t kLength = 60;
    std::string text(textOf(node, source));
    std::erase_if(text, [](char c) { return c == '\n' || c == '\r'; });
    if (text.size() <= kLength) return text;
    std::size_t end = kLength;
    // Ne pas couper un caractère UTF-8 en deux.
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
    return text.substr(0, end) + "...";
}

}  // namespace dragon_eyes::web
