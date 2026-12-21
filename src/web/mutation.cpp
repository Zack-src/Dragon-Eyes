#include "web/habits.hpp"

#include <cctype>
#include <set>
#include <string>

#include "web/syntax.hpp"

namespace dragon_eyes::web {

namespace {

using Names = std::set<std::string, std::less<>>;

bool isFunction(std::string_view type) {
    return type == "arrow_function" || type == "function_expression" ||
           type == "function_declaration" || type == "method_definition";
}

bool declares(TSNode pattern, std::string_view name, std::string_view source) {
    bool found = false;
    walk(pattern, [&](TSNode node) {
        const std::string_view type = typeOf(node);
        if (type != "identifier" && type != "shorthand_property_identifier_pattern") return;
        found = found || textOf(node, source) == name;
    });
    return found;
}

/// Noms donnés par les props : « ({ lignes, tri: ordre = [] }) » ou « (props) ».
Names propsOf(TSNode function, std::string_view source) {
    Names props;
    TSNode first = namedChild(field(function, "parameters"), 0);
    if (!ts_node_is_null(field(first, "pattern"))) first = field(first, "pattern");
    if (typeOf(first) == "identifier") props.emplace(textOf(first, source));
    if (typeOf(first) != "object_pattern") return props;
    for (const TSNode entry : childrenOf(first)) {
        TSNode name = entry;
        if (typeOf(name) == "pair_pattern") name = field(name, "value");
        if (typeOf(name) == "object_assignment_pattern" || typeOf(name) == "assignment_pattern") {
            name = field(name, "left");
        }
        const std::string_view type = typeOf(name);
        if (type == "identifier" || type == "shorthand_property_identifier_pattern") {
            props.emplace(textOf(name, source));
        }
    }
    return props;
}

/// Valeurs des « const [valeur, modifier] = useState() » du composant lui-même.
Names statesOf(TSNode function, std::string_view source) {
    Names states;
    for (const TSNode statement : childrenOf(field(function, "body"))) {
        for (const TSNode declarator : childrenOf(statement)) {
            if (typeOf(declarator) != "variable_declarator") continue;
            std::string_view hook = textOf(field(field(declarator, "value"), "function"), source);
            if (hook.starts_with("React.")) hook.remove_prefix(6);
            if (hook != "useState" && hook != "useReducer") continue;
            const TSNode name = field(declarator, "name");
            if (typeOf(name) != "array_pattern") continue;
            const TSNode value = namedChild(name, 0);
            if (typeOf(value) == "identifier") states.emplace(textOf(value, source));
        }
    }
    return states;
}

/// « liste.champ » : des propriétés seules, sans appel qui rendrait une copie.
TSNode rootOf(TSNode chain, std::string_view source) {
    while (typeOf(chain) == "member_expression") {
        // « ref.current » est fait pour être modifié.
        if (textOf(field(chain, "property"), source) == "current") return {};
        chain = field(chain, "object");
    }
    return typeOf(chain) == "identifier" ? chain : TSNode{};
}

/// Vrai si le bloc déclare ce nom pour lui-même.
bool blockDeclares(TSNode block, std::string_view name, std::string_view source) {
    for (const TSNode statement : childrenOf(block)) {
        for (const TSNode declarator : childrenOf(statement)) {
            if (typeOf(declarator) != "variable_declarator") continue;
            if (declares(field(declarator, "name"), name, source)) return true;
        }
    }
    return false;
}

/// Vrai si ce nœud redonne le nom : paramètre, variable de boucle ou d'erreur.
bool rebinds(TSNode node, std::string_view name, std::string_view source) {
    const std::string_view type = typeOf(node);
    if (type == "statement_block") return blockDeclares(node, name, source);
    if (type.starts_with("for_")) return declares(field(node, "left"), name, source);
    if (!isFunction(type) && type != "catch_clause") return false;
    return declares(field(node, "parameters"), name, source) ||
           declares(field(node, "parameter"), name, source);
}

/// Vrai si un rappel ou un bloc entre l'appel et le composant redonne ce nom à autre chose.
bool isShadowed(TSNode call, TSNode component, std::string_view name, std::string_view source) {
    for (TSNode up = ts_node_parent(call); !ts_node_eq(up, component); up = ts_node_parent(up)) {
        if (ts_node_is_null(up)) return true;
        // Le corps du composant est là où se déclarent ses propres états.
        if (!ts_node_eq(up, field(component, "body")) && rebinds(up, name, source)) return true;
    }
    return false;
}

const Names& arrayMethods() {
    static const Names methods{"map",   "filter",  "forEach",  "reduce",  "some",     "every",
                               "slice", "join",    "includes", "find",    "flatMap",  "findIndex"};
    return methods;
}

/// « lignes.sort().map(...) », « lignes.sort((a, b) => ...) » : seul un tableau se lit ainsi.
bool usedAsArray(TSNode call, std::string_view source) {
    const TSNode parent = ts_node_parent(call);
    if (typeOf(parent) == "member_expression" &&
        arrayMethods().contains(textOf(field(parent, "property"), source))) {
        return true;
    }
    const std::string_view method = textOf(field(field(call, "function"), "property"), source);
    return method == "sort" && isFunction(typeOf(namedChild(field(call, "arguments"), 0)));
}

/// Vrai si le composant traite bien cette valeur en tableau : « history.push() » n'en est pas un.
bool isArray(TSNode component, std::string_view value, std::string_view source) {
    bool array = false;
    const std::string spread = "..." + std::string(value);
    walk(component, [&](TSNode node) {
        const std::string_view type = typeOf(node);
        if (type == "member_expression" && textOf(field(node, "object"), source) == value) {
            array = array || arrayMethods().contains(textOf(field(node, "property"), source));
        }
        if (type == "spread_element" && textOf(node, source) == spread) {
            array = array || typeOf(ts_node_parent(node)) == "array";
        }
        if (type != "variable_declarator") return;
        // « useState([]) », « useState<Ligne[]>() ».
        const TSNode name = namedChild(field(node, "name"), 0);
        if (textOf(name, source) != value) return;
        const TSNode call = field(node, "value");
        const TSNode initial = namedChild(field(call, "arguments"), 0);
        const std::string_view types = textOf(field(call, "type_arguments"), source);
        array = array || typeOf(initial) == "array" || types.ends_with("[]>");
    });
    return array;
}

bool isReassigned(TSNode component, std::string_view name, std::string_view source) {
    bool reassigned = false;
    walk(component, [&](TSNode node) {
        if (typeOf(node) != "assignment_expression") return;
        reassigned = reassigned || textOf(field(node, "left"), source) == name;
    });
    return reassigned;
}

bool mutates(std::string_view method) {
    return method == "push" || method == "splice" || method == "sort" || method == "reverse";
}

bool rendersJsx(TSNode function) {
    bool jsx = false;
    walk(function, [&](TSNode node) { jsx = jsx || typeOf(node).starts_with("jsx_"); });
    return jsx;
}

}  // namespace

std::vector<ReactFinding> inspectStateMutations(TSNode function, std::string_view name,
                                                std::string_view source) {
    std::vector<ReactFinding> found;
    if (!isComponentOrHook(name)) return found;
    const Names states = statesOf(function, source);
    // Les paramètres d'un hook ne sont pas des props.
    const bool component =
        std::isupper(static_cast<unsigned char>(name.front())) != 0 && rendersJsx(function);
    const Names props = component ? propsOf(function, source) : Names{};
    if (states.empty() && props.empty()) return found;
    walk(field(function, "body"), [&](TSNode node) {
        if (typeOf(node) != "call_expression") return;
        const TSNode callee = field(node, "function");
        const std::string_view method = textOf(field(callee, "property"), source);
        if (!mutates(method)) return;
        const TSNode object = field(callee, "object");
        const std::string_view root = textOf(rootOf(object, source), source);
        if (!props.contains(root) && !states.contains(root)) return;
        const std::string_view value = textOf(object, source);
        if (isShadowed(node, function, root, source) ||
            !(usedAsArray(node, source) || isArray(function, value, source)) ||
            isReassigned(function, root, source)) {
            return;
        }
        found.push_back({FactKind::StateMutation, field(callee, "property"),
                         std::string(value) + "." + std::string(method) + "()"});
    });
    return found;
}

}  // namespace dragon_eyes::web
