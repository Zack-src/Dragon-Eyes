#include "web/security.hpp"

#include <algorithm>
#include <cctype>
#include <regex>

#include "util/files.hpp"
#include "web/syntax.hpp"

namespace dragon_eyes::web {

namespace {

/// Les expressions plus profondes que cela sont tenues pour variables.
constexpr unsigned kMaxDepth = 64;
/// COMPENSABLE, TABLES.user : par convention, une valeur fixée par le programme.
bool isConstantName(std::string_view name) {
    return name.size() > 1 && std::ranges::all_of(name, [](char c) {
        return std::isupper(static_cast<unsigned char>(c)) != 0 ||
               std::isdigit(static_cast<unsigned char>(c)) != 0 || c == '_';
    });
}

/// `for (const t of ['a', 'b'])` : la variable ne prend que ces textes.
bool iteratesLiterals(TSNode use, const SecurityScope& scope) {
    const std::string_view name = textOf(use, scope.source);
    for (TSNode node = ts_node_parent(use); !ts_node_is_null(node); node = ts_node_parent(node)) {
        if (typeOf(node) != "for_in_statement") continue;
        if (textOf(field(node, "left"), scope.source) != name) continue;
        const TSNode list = field(node, "right");
        return typeOf(list) == "array" &&
               std::ranges::all_of(childrenOf(list), [](TSNode item) {
                   return !ts_node_is_named(item) || typeOf(item) == "string";
               });
    }
    return false;
}

bool isSafe(TSNode value, const SecurityScope& scope, unsigned depth);

/// `liste.map((ligne, i) => ...)` : le deuxième paramètre est un rang, donc un nombre.
bool isPosition(TSNode use, const SecurityScope& scope) {
    const std::string_view name = textOf(use, scope.source);
    for (TSNode node = ts_node_parent(use); !ts_node_is_null(node); node = ts_node_parent(node)) {
        const TSNode parameters = field(node, "parameters");
        if (ts_node_is_null(parameters)) continue;
        const TSNode call = ts_node_parent(ts_node_parent(node));
        const std::string_view method =
            textOf(field(field(call, "function"), "property"), scope.source);
        if (method != "map" && method != "forEach" && method != "flatMap" && method != "filter" &&
            method != "from") {
            continue;
        }
        const TSNode second = namedChild(parameters, 1);
        const TSNode pattern = field(second, "pattern");
        if (textOf(ts_node_is_null(pattern) ? second : pattern, scope.source) == name) return true;
    }
    return false;
}

struct Composed {
    std::string fixed;  ///< Ce qui est écrit dans le code.
    bool variable = false;
};

Composed composedOf(TSNode node, const SecurityScope& scope, unsigned depth);

bool allSafe(TSNode node, const SecurityScope& scope, unsigned depth) {
    return std::ranges::all_of(childrenOf(node), [&](TSNode child) {
        const std::string_view type = typeOf(child);
        if (!ts_node_is_named(child) || type == "string_fragment" || type == "escape_sequence" ||
            type == "comment") {
            return true;
        }
        return isSafe(child, scope, depth + 1);
    });
}

/// Appel dont le résultat ne peut pas porter de code : assainisseur ou conversion en nombre.
bool isSanitizer(std::string_view callee) {
    const std::string name = lowercase(std::string(callee));
    static const std::set<std::string> numbers{"number", "parseint", "parsefloat"};
    return numbers.contains(name) || name.find("sanitize") != std::string::npos ||
           name.find("escape") != std::string::npos || name.find("purify") != std::string::npos;
}

bool isSafeName(TSNode value, const SecurityScope& scope) {
    const std::string name(textOf(value, scope.source));
    return isConstantName(name) || scope.constants.contains(name) ||
           iteratesLiterals(value, scope) || isPosition(value, scope);
}

/// `ids.map((_, i) => `$${i + 1}`).join()`, `Array.from(n, ...).join()` : des morceaux fixes.
bool isPlaceholderList(TSNode call, const SecurityScope& scope, unsigned depth) {
    const TSNode join = field(call, "function");
    if (textOf(field(join, "property"), scope.source) != "join") return false;
    const TSNode map = field(join, "object");
    const std::string_view method =
        textOf(field(field(map, "function"), "property"), scope.source);
    if (method != "map" && method != "from") return false;
    const TSNode each = namedChild(field(map, "arguments"), method == "from" ? 1 : 0);
    return typeOf(each) == "arrow_function" && isSafe(field(each, "body"), scope, depth + 1);
}

bool isSafeCall(TSNode call, const SecurityScope& scope, unsigned depth) {
    const std::string_view callee = textOf(field(call, "function"), scope.source);
    return isSanitizer(callee) || scope.constants.contains(std::string(callee)) ||
           isPlaceholderList(call, scope, depth);
}

bool isLiteral(std::string_view type) {
    static const std::set<std::string_view> literals{"string", "number", "true",
                                                     "false",  "null",   "undefined"};
    return literals.contains(type);
}

/// Sûr si tout ce qui le compose l'est.
bool isComposite(std::string_view type) {
    static const std::set<std::string_view> composites{"template_substitution", "binary_expression",
                                                       "parenthesized_expression", "array"};
    return composites.contains(type);
}

bool isSafe(TSNode value, const SecurityScope& scope, unsigned depth) {
    if (depth > kMaxDepth || ts_node_is_null(value)) return false;
    const std::string_view type = typeOf(value);
    if (isLiteral(type)) return true;
    if (type == "identifier") return isSafeName(value, scope);
    if (type == "member_expression" || type == "subscript_expression") {
        const TSNode object = field(value, "object");
        if (typeOf(object) != "identifier") return false;
        const std::string name(textOf(object, scope.source));
        return isConstantName(name) || scope.constants.contains(name);
    }
    if (type == "call_expression") return isSafeCall(value, scope, depth);
    if (type == "ternary_expression") {
        return isSafe(field(value, "consequence"), scope, depth + 1) &&
               isSafe(field(value, "alternative"), scope, depth + 1);
    }
    if (type == "template_string") return !composedOf(value, scope, depth).variable;
    return isComposite(type) && allSafe(value, scope, depth);
}

// --- Requêtes SQL -------------------------------------------------------------------------

/// Rassemble les morceaux d'un gabarit ou d'une concaténation.
void compose(TSNode node, const SecurityScope& scope, Composed& result, unsigned depth) {
    const std::string_view type = typeOf(node);
    if (type == "string_fragment") {
        result.fixed += textOf(node, scope.source);
    } else if (depth <= kMaxDepth && (type == "string" || type == "template_string" ||
                                      type == "binary_expression" ||
                                      type == "parenthesized_expression")) {
        for (const TSNode child : childrenOf(node)) {
            if (ts_node_is_named(child)) compose(child, scope, result, depth + 1);
        }
    } else if (type == "template_substitution") {
        // « $${n} » numérote un paramètre lié : la valeur reste à part de la requête.
        const bool placeholder = result.fixed.ends_with('$');
        if (!placeholder && !isSafe(node, scope, depth)) result.variable = true;
        result.fixed += ' ';
    } else if (!isSafe(node, scope, depth)) {
        result.variable = true;
    }
}

Composed composedOf(TSNode node, const SecurityScope& scope, unsigned depth) {
    Composed result;
    compose(node, scope, result, depth);
    return result;
}

/// Vrai si le nœud est le premier argument d'une méthode qui exécute une requête.
bool isQueryArgument(TSNode node, const SecurityScope& scope) {
    const TSNode arguments = ts_node_parent(node);
    if (typeOf(arguments) != "arguments" || !ts_node_eq(namedChild(arguments, 0), node)) {
        return false;
    }
    const TSNode callee = field(ts_node_parent(arguments), "function");
    const TSNode name = typeOf(callee) == "member_expression" ? field(callee, "property") : callee;
    const std::string_view method = textOf(name, scope.source);
    return method == "query" || method == "execute" || method == "raw" || method == "prepare";
}

bool looksLikeSql(const std::string& text, bool queried) {
    static const char* statement =
        R"(^\s*(SELECT\b[\s\S]*\bFROM\b|INSERT\s+INTO\b|UPDATE\s+\S+\s+SET\b|DELETE\s+FROM\b|)"
        R"(WITH\s+\w+\s+AS\b))";
    // En majuscules partout ; sans égard à la casse seulement là où une requête est attendue,
    // faute de quoi « Select a file from ... » en serait une.
    static const std::regex written(statement);
    static const std::regex any(statement, std::regex::icase);
    constexpr std::size_t kEnough = 2000;
    const std::string start = text.substr(0, kEnough);
    return std::regex_search(start, queried ? any : written);
}

void checkQuery(TSNode node, const SecurityScope& scope, std::vector<Finding>& found) {
    const std::string_view type = typeOf(node);
    const bool concatenation = type == "binary_expression" &&
                               textOf(field(node, "operator"), scope.source) == "+" &&
                               typeOf(ts_node_parent(node)) != "binary_expression";
    if (type != "template_string" && !concatenation) return;
    const Composed query = composedOf(node, scope, 0);
    if (query.variable && looksLikeSql(query.fixed, isQueryArgument(node, scope))) {
        found.push_back({FactKind::ConcatenatedQuery, excerpt(node, scope.source)});
    }
}

// --- HTML, code et commandes --------------------------------------------------------------

/// `dangerouslySetInnerHTML={{ __html: x }}`.
void checkJsxHtml(TSNode node, const SecurityScope& scope, std::vector<Finding>& found) {
    const std::vector<TSNode> parts = childrenOf(node);
    if (parts.empty() || textOf(parts.front(), scope.source) != "dangerouslySetInnerHTML") return;
    TSNode value = parts.back();
    if (typeOf(value) == "jsx_expression") value = namedChild(value, 0);
    if (typeOf(value) == "object") {
        for (const TSNode pair : childrenOf(value)) {
            if (typeOf(pair) == "pair" && !isSafe(field(pair, "value"), scope, 0)) {
                found.push_back({FactKind::UnsafeHtml, excerpt(field(pair, "value"), scope.source)});
            }
        }
    } else if (!ts_node_is_null(value)) {
        found.push_back({FactKind::UnsafeHtml, excerpt(value, scope.source)});
    }
}

void checkAssignment(TSNode node, const SecurityScope& scope, std::vector<Finding>& found) {
    const TSNode left = field(node, "left");
    if (typeOf(left) != "member_expression") return;
    const std::string_view property = textOf(field(left, "property"), scope.source);
    const bool html = property == "innerHTML" || property == "outerHTML";
    if (html && !isSafe(field(node, "right"), scope, 0)) {
        found.push_back({FactKind::UnsafeHtml, excerpt(node, scope.source)});
    }
}

std::vector<TSNode> argumentsOf(TSNode call) {
    std::vector<TSNode> arguments;
    for (const TSNode child : childrenOf(field(call, "arguments"))) {
        if (ts_node_is_named(child) && typeOf(child) != "comment") arguments.push_back(child);
    }
    return arguments;
}

bool isBuiltText(TSNode node, const SecurityScope& scope) {
    const std::string_view type = typeOf(node);
    return (type == "template_string" || type == "binary_expression") && !isSafe(node, scope, 0);
}

bool runsShell(TSNode callee, const SecurityScope& scope) {
    const bool member = typeOf(callee) == "member_expression";
    const std::string method(textOf(member ? field(callee, "property") : callee, scope.source));
    if (method != "exec" && method != "execSync") return false;
    // « regex.exec() » n'a rien à voir : le nom doit venir de child_process.
    const TSNode origin = member ? field(callee, "object") : callee;
    return scope.fromShell(std::string(textOf(origin, scope.source)));
}

/// eval(), new Function() et les minuteries à qui l'on donne un texte.
bool evaluatesText(TSNode node, const SecurityScope& scope) {
    const bool isNew = typeOf(node) == "new_expression";
    const std::string_view name =
        textOf(field(node, isNew ? "constructor" : "function"), scope.source);
    if (name == "eval" || (isNew && name == "Function")) {
        return !allSafe(field(node, "arguments"), scope, 0);
    }
    const bool timer = name == "setTimeout" || name == "setInterval";
    return timer && isBuiltText(argumentsOf(node).front(), scope);
}

/// Argument qui devient du HTML, ou rang hors limites.
std::size_t htmlArgument(std::string_view callee) {
    if (callee == "document.write") return 0;
    return callee.ends_with(".insertAdjacentHTML") ? 1 : static_cast<std::size_t>(-1);
}

void checkCall(TSNode node, const SecurityScope& scope, std::vector<Finding>& found) {
    const std::vector<TSNode> arguments = argumentsOf(node);
    if (arguments.empty()) return;
    const TSNode callee = field(node, "function");
    const std::size_t html = htmlArgument(textOf(callee, scope.source));
    if (evaluatesText(node, scope)) {
        found.push_back({FactKind::DynamicCode, excerpt(node, scope.source)});
    } else if (runsShell(callee, scope) && !isSafe(arguments.front(), scope, 0)) {
        found.push_back({FactKind::ShellCommand, excerpt(arguments.front(), scope.source)});
    } else if (html < arguments.size() && !isSafe(arguments[html], scope, 0)) {
        found.push_back({FactKind::UnsafeHtml, excerpt(node, scope.source)});
    }
}

}  // namespace

bool isFixedText(TSNode value, const SecurityScope& scope) {
    const std::string_view type = typeOf(value);
    const bool literal = type == "string" || type == "number" || type == "template_string";
    return literal && isSafe(value, scope, 0);
}

namespace {

/// « const cellule = (i: number) => `...` » : des nombres ne portent pas de code.
bool buildsFromNumbers(TSNode value, const SecurityScope& scope) {
    if (typeOf(value) != "arrow_function") return false;
    const TSNode body = field(value, "body");
    if (typeOf(body) == "statement_block") return false;
    std::set<std::string> names = scope.constants;
    for (const TSNode parameter : childrenOf(field(value, "parameters"))) {
        if (!ts_node_is_named(parameter)) continue;
        const std::string_view type = textOf(field(parameter, "type"), scope.source);
        if (type != ": number" && type != ": boolean") return false;
        names.emplace(textOf(field(parameter, "pattern"), scope.source));
    }
    return isSafe(body, {scope.source, names, scope.fromShell}, 0);
}

}  // namespace

bool isFromSource(TSNode value, const SecurityScope& scope) {
    while (typeOf(value) == "as_expression" || typeOf(value) == "satisfies_expression") {
        value = namedChild(value, 0);
    }
    if (typeOf(value) == "call_expression") {
        const std::string_view callee = textOf(field(value, "function"), scope.source);
        // Fichiers lus à la construction, puis seulement remis en forme.
        if (callee.starts_with("import.meta.glob")) return true;
        const TSNode first = namedChild(field(value, "arguments"), 0);
        if (callee == "Object.fromEntries" || callee == "Object.entries" ||
            callee == "Object.values") {
            return isFromSource(first, scope);
        }
        const TSNode function = field(value, "function");
        return textOf(field(function, "property"), scope.source) == "map" &&
               isFromSource(field(function, "object"), scope);
    }
    if (typeOf(value) == "identifier") {
        return scope.constants.contains(std::string(textOf(value, scope.source)));
    }
    return buildsFromNumbers(value, scope);
}

std::vector<Finding> inspectSecurity(TSNode node, const SecurityScope& scope) {
    std::vector<Finding> found;
    const std::string_view type = typeOf(node);
    if (type == "jsx_attribute") checkJsxHtml(node, scope, found);
    if (type == "assignment_expression" || type == "augmented_assignment_expression") {
        checkAssignment(node, scope, found);
    }
    if (type == "call_expression" || type == "new_expression") checkCall(node, scope, found);
    checkQuery(node, scope, found);
    return found;
}

}  // namespace dragon_eyes::web
