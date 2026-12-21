#include "web/habits.hpp"

#include <set>
#include <string>

#include "web/syntax.hpp"

namespace dragon_eyes::web {

namespace {

bool isFunctionLiteral(TSNode node) {
    const std::string_view type = typeOf(node);
    return type == "arrow_function" || type == "function_expression" ||
           type == "function_declaration";
}

/// Nom appelé, sans le « window. » qui n'y change rien.
std::string_view globalCall(TSNode call, std::string_view source) {
    std::string_view name = textOf(field(call, "function"), source);
    if (name.starts_with("window.")) name.remove_prefix(7);
    return name;
}

/// Vrai si l'appel s'exécute avec l'effet lui-même, et non plus tard dans un rappel.
bool runsWithEffect(TSNode node, TSNode effect, std::string_view source) {
    for (TSNode up = ts_node_parent(node); !ts_node_is_null(up); up = ts_node_parent(up)) {
        if (ts_node_eq(up, effect)) return true;
        if (!isFunctionLiteral(up)) continue;
        // « évènements.forEach(e => window.addEventListener(e, f)) » reste immédiat.
        const TSNode call = ts_node_parent(ts_node_parent(up));
        if (textOf(field(field(call, "function"), "property"), source) != "forEach") return false;
    }
    return false;
}

/// Fonction déclarée dans l'effet sous ce nom.
TSNode localFunction(TSNode effect, std::string_view name, std::string_view source) {
    TSNode found{};
    walk(effect, [&](TSNode node) {
        const std::string_view type = typeOf(node);
        if (type != "variable_declarator" && type != "function_declaration") return;
        if (textOf(field(node, "name"), source) != name) return;
        const TSNode value = type == "function_declaration" ? node : field(node, "value");
        if (isFunctionLiteral(value)) found = value;
    });
    return found;
}

struct Cleanup {
    bool unknown = false;  ///< Rendu par une expression dont on ignore ce qu'elle retire.
    std::vector<TSNode> functions;
};

void addReturned(TSNode value, TSNode effect, std::string_view source, Cleanup& cleanup) {
    while (typeOf(value) == "parenthesized_expression") value = namedChild(value, 0);
    const std::string_view type = typeOf(value);
    if (type.empty() || type == "undefined" || type == "null") return;
    if (type == "identifier") value = localFunction(effect, textOf(value, source), source);
    if (isFunctionLiteral(value)) {
        cleanup.functions.push_back(value);
    } else {
        cleanup.unknown = true;
    }
}

Cleanup cleanupOf(TSNode effect, std::string_view source) {
    Cleanup cleanup;
    const TSNode body = field(effect, "body");
    if (typeOf(body) != "statement_block") {
        // « () => window.addEventListener(...) » ne rend rien d'utile.
        const std::string_view name = globalCall(body, source);
        if (name != "setInterval" && !name.ends_with("addEventListener")) cleanup.unknown = true;
        return cleanup;
    }
    walk(body, [&](TSNode node) {
        if (typeOf(node) != "return_statement") return;
        TSNode up = ts_node_parent(node);
        while (!ts_node_is_null(up) && !isFunctionLiteral(up)) up = ts_node_parent(up);
        if (ts_node_eq(up, effect)) addReturned(namedChild(node, 0), effect, source, cleanup);
    });
    return cleanup;
}

/// Vrai si un « removeEventListener » sous `root` retire ce rappel pour cet évènement.
bool removes(TSNode root, std::string_view event, std::string_view handler,
             std::string_view source) {
    bool removed = false;
    walk(root, [&](TSNode node) {
        if (typeOf(node) != "call_expression") return;
        if (!textOf(field(node, "function"), source).ends_with("removeEventListener")) return;
        const TSNode arguments = field(node, "arguments");
        if (textOf(namedChild(arguments, 1), source) != handler) return;
        const std::string_view other = textOf(namedChild(arguments, 0), source);
        // Deux noms écrits en toutes lettres doivent concorder ; une variable, on la croit.
        const auto literal = [](std::string_view text) {
            return text.size() > 1 && (text.front() == '\'' || text.front() == '"');
        };
        removed = removed || !literal(event) || !literal(other) ||
                  other.substr(1, other.size() - 2) == event.substr(1, event.size() - 2);
    });
    return removed;
}

/// Le nettoyage confie le rappel à une autre fonction : « off(window, rappel) ».
bool handsOver(const Cleanup& cleanup, std::string_view handler, std::string_view source) {
    bool handed = false;
    for (const TSNode function : cleanup.functions) {
        walk(function, [&](TSNode node) {
            if (typeOf(node) != "call_expression") return;
            if (textOf(field(node, "function"), source).ends_with("EventListener")) return;
            for (const TSNode argument : childrenOf(field(node, "arguments"))) {
                handed = handed || textOf(argument, source) == handler;
            }
        });
    }
    return handed;
}

/// Cible qui dure autant que la page ; vide pour un « addEventListener » nu.
bool isGlobal(std::string_view target) {
    static const std::set<std::string_view> globals{
        "", "window", "document", "document.body", "document.documentElement",
        "window.visualViewport"};
    return globals.contains(target) || target.starts_with("window.matchMedia(");
}

/// « window », « document », une ref : ce qui survit à l'effet. Un objet créé sur place
/// disparaît avec ses écouteurs, et un objet inconnu laisse le doute.
bool outlivesEffect(TSNode target, TSNode effect, bool rerun, std::string_view source) {
    const std::string_view text = textOf(target, source);
    if (isGlobal(text)) return true;
    bool created = false;
    walk(effect, [&](TSNode node) {
        if (typeOf(node) != "assignment_expression") return;
        created = created || (textOf(field(node, "left"), source) == text &&
                              typeOf(field(node, "right")) == "new_expression");
    });
    // « ref.current = new Reconnaissance() » : l'objet, neuf à chaque fois, part avec l'effet.
    if (created) return false;
    if (text.find(".current") != std::string_view::npos) return rerun;
    bool outlives = false;
    walk(effect, [&](TSNode node) {
        if (typeOf(node) != "variable_declarator") return;
        if (textOf(field(node, "name"), source) != text) return;
        const std::string_view value = textOf(field(node, "value"), source);
        outlives = value.starts_with("window.matchMedia(") ||
                   (rerun && value.find(".current") != std::string_view::npos);
    });
    return outlives;
}

struct Effect {
    TSNode callback;
    Cleanup cleanup;
    bool rerun;  ///< L'effet peut rejouer, et empiler les abonnements.
    std::string_view source;
};

/// Vrai si l'écouteur posé par `call` reste après l'effet.
bool keepsListening(TSNode call, const Effect& effect) {
    const std::string_view source = effect.source;
    const TSNode callee = field(call, "function");
    const TSNode arguments = field(call, "arguments");
    const TSNode handler = namedChild(arguments, 1);
    if (ts_node_is_null(handler)) return false;
    const std::string_view options = textOf(namedChild(arguments, 2), source);
    // « { signal } » et « { once: true } » retirent l'écouteur d'eux-mêmes.
    const bool selfRemoving = options.find("signal") != std::string_view::npos ||
                              options.find("once") != std::string_view::npos ||
                              options == "options" || options == "opts";
    if (selfRemoving) return false;
    if (!outlivesEffect(field(callee, "object"), effect.callback, effect.rerun, source)) {
        return false;
    }
    // Écrit sur place, le rappel ne pourra jamais être désigné pour le retrait.
    const std::string_view name = textOf(handler, source);
    if (isFunctionLiteral(handler) || name.ends_with(".bind(this)")) return true;
    const std::string_view event = textOf(namedChild(arguments, 0), source);
    if (removes(effect.callback, event, name, source)) return false;
    if (effect.cleanup.functions.empty()) return true;
    // Le nettoyage peut appeler une fonction du composant qui fait le retrait.
    TSNode root = effect.callback;
    while (!ts_node_is_null(ts_node_parent(root))) root = ts_node_parent(root);
    return !handsOver(effect.cleanup, name, source) && !removes(root, event, name, source);
}

/// Vrai si l'identifiant de la minuterie ne sert nulle part : rien ne pourra l'arrêter.
bool keepsTicking(TSNode call, const Effect& effect) {
    const std::string_view source = effect.source;
    const TSNode parent = ts_node_parent(call);
    const std::string_view type = typeOf(parent);
    if (type == "expression_statement" || ts_node_eq(parent, effect.callback)) return true;
    TSNode target{};
    if (type == "variable_declarator") target = field(parent, "name");
    if (type == "assignment_expression") target = field(parent, "left");
    if (ts_node_is_null(target)) return false;  // Rangé ailleurs : on ne suit pas.
    const std::string name(textOf(target, source));
    if (typeOf(target) != "identifier") {
        // « ref.current » : un autre effet peut l'arrêter.
        return source.find("clearInterval(" + name) == std::string_view::npos &&
               source.find("clearTimeout(" + name) == std::string_view::npos;
    }
    bool used = false;
    walk(effect.callback, [&](TSNode node) {
        const std::string_view kind = typeOf(node);
        if (kind != "identifier" && kind != "shorthand_property_identifier") return;
        if (textOf(node, source) != name || ts_node_eq(node, target)) return;
        // « let id; » déclare sans s'en servir.
        used = used || typeOf(ts_node_parent(node)) != "variable_declarator";
    });
    return !used;
}

}  // namespace

std::vector<ReactFinding> inspectSubscriptions(TSNode call, std::string_view source) {
    std::vector<ReactFinding> found;
    std::string_view hook = textOf(field(call, "function"), source);
    if (hook.starts_with("React.")) hook.remove_prefix(6);
    if (hook != "useEffect" && hook != "useLayoutEffect") return found;
    const TSNode arguments = field(call, "arguments");
    const TSNode callback = namedChild(arguments, 0);
    if (!isFunctionLiteral(callback)) return found;
    const bool rerun = textOf(namedChild(arguments, 1), source) != "[]";
    const Effect effect{callback, cleanupOf(callback, source), rerun, source};
    if (effect.cleanup.unknown) return found;
    walk(callback, [&](TSNode node) {
        if (typeOf(node) != "call_expression" || !runsWithEffect(node, callback, source)) return;
        const std::string_view name = globalCall(node, source);
        if (name == "setInterval") {
            if (keepsTicking(node, effect)) {
                found.push_back({FactKind::UncleanedSubscription, node, "setInterval"});
            }
        } else if (name == "addEventListener" || name.ends_with(".addEventListener")) {
            if (keepsListening(node, effect)) {
                found.push_back({FactKind::UncleanedSubscription, node, excerpt(node, source)});
            }
        }
    });
    return found;
}

}  // namespace dragon_eyes::web
