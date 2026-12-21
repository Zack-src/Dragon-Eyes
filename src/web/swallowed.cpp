#include "web/habits.hpp"

#include <set>
#include <string>

#include "web/syntax.hpp"

namespace dragon_eyes::web {

namespace {

/// Opérations dont l'échec ne change rien à la suite : on essaie, sans plus.
bool isHarmless(std::string_view name) {
    static const std::set<std::string_view> names{
        "play",     "cancel",         "close",             "abort",
        "rm",       "unsubscribe",    "disconnect",        "release",
        "unlink",   "exitFullscreen", "requestFullscreen", "exitPictureInPicture",
        "vibrate",  "lock",           "unlock",            "cleanup",
        "destroy",  "stop",           "prefetch",          "preload",
        "resume",   "suspend",        "scrollIntoView",    "import"};
    return names.contains(name);
}

/// Vrai pour « () => null », « () => undefined », « () => {} » : rien n'est montré ni noté.
bool isMute(TSNode handler, std::string_view source) {
    if (typeOf(handler) != "arrow_function" && typeOf(handler) != "function_expression") {
        return false;
    }
    TSNode body = field(handler, "body");
    while (typeOf(body) == "parenthesized_expression") body = namedChild(body, 0);
    const auto isNothing = [&](TSNode value) {
        const std::string_view text = textOf(value, source);
        return text.empty() || text == "null" || text == "undefined" || text == "void 0" ||
               text == "{}";
    };
    if (typeOf(body) != "statement_block") return isNothing(body);
    for (const TSNode statement : childrenOf(body)) {
        if (!ts_node_is_named(statement)) continue;
        if (typeOf(statement) != "return_statement" || !isNothing(namedChild(statement, 0))) {
            return false;
        }
    }
    return true;
}

/// Vrai si la chaîne part d'un appel anodin, ou traite déjà l'échec. Une promesse rangée dans
/// une variable est peut-être attendue ailleurs : le « catch » ne fait alors que la couvrir.
bool isExcused(TSNode link, std::string_view source) {
    if (typeOf(link) != "call_expression") return true;
    while (typeOf(link) == "call_expression" || typeOf(link) == "new_expression") {
        const TSNode callee = field(link, "function");
        const bool member = typeOf(callee) == "member_expression";
        const std::string_view name = textOf(member ? field(callee, "property") : callee, source);
        if (isHarmless(name) || name == "catch") return true;
        if (name == "then" && ts_node_named_child_count(field(link, "arguments")) > 1) return true;
        link = member ? field(callee, "object") : TSNode{};
        if (ts_node_is_null(link)) return false;
    }
    return false;
}

/// L'instruction qui abandonne le résultat de la chaîne, ou nul si quelqu'un le reçoit.
TSNode discarding(TSNode call, std::string_view source) {
    TSNode node = call;
    TSNode parent = ts_node_parent(node);
    // « .finally() » ne lit pas le résultat ; « .then() », si.
    while (typeOf(parent) == "member_expression" &&
           textOf(field(parent, "property"), source) == "finally") {
        node = ts_node_parent(parent);
        parent = ts_node_parent(node);
    }
    while (typeOf(parent) == "await_expression" || typeOf(parent) == "parenthesized_expression" ||
           (typeOf(parent) == "unary_expression" && textOf(parent, source).starts_with("void"))) {
        node = parent;
        parent = ts_node_parent(node);
    }
    if (typeOf(parent) == "expression_statement") return parent;
    // « onClick={() => f().catch(...)} » : React ignore ce que rend le gestionnaire.
    const bool handler = typeOf(parent) == "arrow_function" &&
                         typeOf(ts_node_parent(parent)) == "jsx_expression";
    return handler ? parent : TSNode{};
}

/// « catch { await supprimer(id).catch(...) } » : on défait au mieux, l'échec est déjà traité.
bool isRollback(TSNode node) {
    while (!ts_node_is_null(node) && typeOf(node) != "catch_clause") {
        const std::string_view type = typeOf(node);
        if (type == "arrow_function" || type == "function_declaration") return false;
        node = ts_node_parent(node);
    }
    return !ts_node_is_null(node);
}

/// Un commentaire dans l'instruction, juste au-dessus ou au bout de sa ligne la justifie.
bool isExplained(TSNode statement) {
    bool explained = false;
    walk(statement, [&](TSNode node) { explained = explained || typeOf(node) == "comment"; });
    const TSNode before = ts_node_prev_sibling(statement);
    const TSNode after = ts_node_next_sibling(statement);
    explained = explained ||
                (typeOf(before) == "comment" && endLineOf(before) + 1 >= lineOf(statement));
    return explained || (typeOf(after) == "comment" && lineOf(after) == endLineOf(statement));
}

}  // namespace

std::vector<ReactFinding> inspectSwallowedError(TSNode call, std::string_view source) {
    std::vector<ReactFinding> found;
    const TSNode callee = field(call, "function");
    if (textOf(field(callee, "property"), source) != "catch") return found;
    const TSNode handler = namedChild(field(call, "arguments"), 0);
    if (!isMute(handler, source) || isExcused(field(callee, "object"), source)) return found;
    const TSNode statement = discarding(call, source);
    if (ts_node_is_null(statement) || isExplained(statement) || isRollback(statement)) {
        return found;
    }
    found.push_back({FactKind::SwallowedError, field(callee, "property"),
                     ".catch(" + excerpt(handler, source) + ")"});
    return found;
}

}  // namespace dragon_eyes::web
