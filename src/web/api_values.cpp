#include "web/api_values.hpp"

#include <algorithm>

#include "util/files.hpp"
#include "web/syntax.hpp"

namespace dragon_eyes::web {

namespace {

UrlPart part(UrlPart::Kind kind, std::string text, int param = -1) {
    return {kind, std::move(text), param};
}

}  // namespace

bool isFunction(TSNode node) {
    const std::string_view type = typeOf(node);
    return type == "arrow_function" || type == "function_expression" ||
           type == "function_declaration" || type == "method_definition";
}

std::vector<TSNode> named(TSNode node) {
    std::vector<TSNode> children;
    if (ts_node_is_null(node)) return children;
    for (const TSNode child : childrenOf(node)) {
        if (ts_node_is_named(child) && typeOf(child) != "comment") children.push_back(child);
    }
    return children;
}

/// Retire les parenthèses et les annotations de type, qui ne changent pas la valeur.
TSNode unwrapped(TSNode node) {
    while (typeOf(node) == "parenthesized_expression" || typeOf(node) == "as_expression" ||
           typeOf(node) == "satisfies_expression" || typeOf(node) == "non_null_expression") {
        node = namedChild(node, 0);
    }
    return node;
}

bool isVerb(const std::string& name) {
    return name == "get" || name == "post" || name == "put" || name == "patch" || name == "delete";
}

bool isPathLike(const UrlParts& parts) {
    return std::ranges::any_of(parts, [](const UrlPart& each) {
        return each.kind == UrlPart::Kind::Param ||
               (each.kind == UrlPart::Kind::Text && each.text.starts_with('/'));
    });
}

std::string Values::text(TSNode node) const {
    return std::string(textOf(node, source_));
}

void Values::remember(const std::string& name, TSNode value) {
    // Deux valeurs sous un même nom : on ne sait pas laquelle.
    const auto [entry, added] = constants_.try_emplace(name, value);
    if (!added) entry->second = TSNode{};
}

std::vector<std::string> Values::parametersOf(TSNode function) const {
    std::vector<std::string> names;
    const TSNode single = field(function, "parameter");
    if (!ts_node_is_null(single)) return {text(single)};
    for (TSNode parameter : named(field(function, "parameters"))) {
        const TSNode pattern = field(parameter, "pattern");
        if (!ts_node_is_null(pattern)) parameter = pattern;
        const TSNode left = field(parameter, "left");
        if (!ts_node_is_null(left)) parameter = left;
        names.push_back(text(parameter));
    }
    return names;
}

std::string Values::nameOf(TSNode function) const {
    const TSNode name = field(function, "name");
    if (!ts_node_is_null(name)) return text(name);
    const TSNode parent = ts_node_parent(function);
    return typeOf(parent) == "variable_declarator" ? text(field(parent, "name"))
                                                   : std::string{};
}

/// La fonction nommée dont `node` désigne un paramètre, et sa position.
std::pair<std::string, int> Values::parameter(TSNode node) const {
    const std::string name = text(node);
    for (TSNode up = ts_node_parent(node); !ts_node_is_null(up); up = ts_node_parent(up)) {
        if (!isFunction(up)) continue;
        const auto names = parametersOf(up);
        const auto found = std::ranges::find(names, name);
        if (found == names.end()) continue;
        const std::string function = nameOf(up);
        if (function.empty()) break;
        return {function, static_cast<int>(found - names.begin())};
    }
    return {{}, -1};
}

UrlParts Values::url(TSNode node, unsigned depth) const {
    node = unwrapped(node);
    const std::string_view type = typeOf(node);
    if (type == "string") {
        const std::string raw = text(node);
        return {part(UrlPart::Kind::Text, raw.substr(1, raw.size() < 2 ? 0 : raw.size() - 2))};
    }
    if (type == "template_string") return templated(node, depth);
    if (type == "binary_expression" && text(field(node, "operator")) == "+") {
        UrlParts parts = url(field(node, "left"), depth);
        const UrlParts right = url(field(node, "right"), depth);
        parts.insert(parts.end(), right.begin(), right.end());
        return parts;
    }
    if (type == "identifier") return identified(node, depth);
    return {part(UrlPart::Kind::Hole, text(node))};
}

UrlParts Values::templated(TSNode node, unsigned depth) const {
    UrlParts parts;
    for (const TSNode child : named(node)) {
        if (typeOf(child) != "template_substitution") {
            parts.push_back(part(UrlPart::Kind::Text, text(child)));
            continue;
        }
        const UrlParts inner = url(namedChild(child, 0), depth);
        parts.insert(parts.end(), inner.begin(), inner.end());
    }
    return parts;
}

UrlParts Values::identified(TSNode node, unsigned depth) const {
    const auto [function, position] = parameter(node);
    if (position >= 0) return {part(UrlPart::Kind::Param, text(node), position)};
    const auto constant = constants_.find(text(node));
    if (depth < 3 && constant != constants_.end() && !ts_node_is_null(constant->second)) {
        return url(constant->second, depth + 1);
    }
    return {part(UrlPart::Kind::Hole, text(node))};
}

std::optional<std::set<std::string>> Values::keysOf(TSNode object) const {
    std::set<std::string> keys;
    for (const TSNode entry : named(object)) {
        const std::string_view type = typeOf(entry);
        if (type == "shorthand_property_identifier") {
            keys.insert(text(entry));
            continue;
        }
        const TSNode key = field(entry, type == "method_definition" ? "name" : "key");
        if (ts_node_is_null(key) || typeOf(key) == "computed_property_name") {
            return std::nullopt;
        }
        std::string name = text(key);
        if (typeOf(key) == "string") name = name.substr(1, name.size() - 2);
        keys.insert(name);
    }
    return keys;
}

/// Ce qu'envoie une valeur : un objet, JSON.stringify(objet) ou un paramètre.
ApiBody Values::body(TSNode value) const {
    value = unwrapped(value);
    if (typeOf(value) == "call_expression" &&
        text(field(value, "function")) == "JSON.stringify") {
        value = unwrapped(namedChild(field(value, "arguments"), 0));
    }
    ApiBody result;
    if (typeOf(value) == "object") result.keys = keysOf(value);
    if (typeOf(value) == "identifier") result.param = parameter(value).second;
    return result;
}

void Values::option(TSNode entry, ApiArg& arg, std::string& function) const {
    const std::string_view type = typeOf(entry);
    if (type == "spread_element") {
        spread(namedChild(entry, 0), arg, function);
        return;
    }
    if (type == "shorthand_property_identifier") {
        if (text(entry) == "method") arg.method = "?";
        if (text(entry) == "url") arg.target = {part(UrlPart::Kind::Hole, "url")};
        return;
    }
    const std::string key = text(field(entry, "key"));
    const TSNode value = field(entry, "value");
    if (key == "method") {
        const std::string raw = text(value);
        arg.method = typeOf(value) == "string" ? lowercase(raw.substr(1, raw.size() - 2)) : "?";
    }
    if (key == "body" || key == "data") arg.body = body(value);
    if (key == "url") arg.target = url(value);
}

void Values::spread(TSNode value, ApiArg& arg, std::string& function) const {
    if (typeOf(value) == "identifier") {
        const auto [owner, position] = parameter(value);
        arg.spread = position;
        if (position < 0) arg.method = "?";
        else function = owner;
        return;
    }
    // « ...(signal ? {signal} : {}) » ne touche ni à la méthode ni au corps.
    if (text(value).find("method") != std::string::npos) arg.method = "?";
}

ApiArg Values::argument(TSNode node, std::string& function) const {
    ApiArg arg;
    arg.offset = ts_node_start_byte(node);
    const TSNode value = unwrapped(node);
    const std::string_view type = typeOf(value);
    // « signal ? {signal} : undefined » ne choisit ni méthode ni corps.
    if (type == "ternary_expression" && text(value).find("method") == std::string::npos &&
        text(value).find("body") == std::string::npos) {
        arg.object = true;
        return arg;
    }
    if (type == "object") {
        arg.object = true;
        arg.keys = keysOf(value);
        for (const TSNode entry : named(value)) option(entry, arg, function);
        return arg;
    }
    if (type == "identifier") {
        const auto [owner, position] = parameter(value);
        arg.param = position;
        if (position >= 0) function = owner;
    }
    if (type == "string" || type == "template_string" || type == "binary_expression" ||
        type == "identifier") {
        arg.url = url(value);
    }
    return arg;
}

}  // namespace dragon_eyes::web
