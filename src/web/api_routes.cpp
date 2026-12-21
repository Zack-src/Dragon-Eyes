#include "web/api_routes.hpp"

#include <algorithm>
#include <regex>

#include "web/syntax.hpp"

namespace dragon_eyes::web {

namespace {

/// Le chemin d'une route se lit : au moins un morceau écrit.
bool readable(const UrlParts& parts) {
    return std::ranges::any_of(parts, [](const UrlPart& each) {
        return each.kind == UrlPart::Kind::Text &&
               (each.text.find('/') != std::string::npos || each.text == "*");
    });
}

/// Un intermédiaire appelé sur place peut lire des champs à la place de la route.
bool intercepted(const std::vector<TSNode>& arguments) {
    for (std::size_t i = 1; i + 1 < arguments.size(); ++i) {
        if (typeOf(arguments[i]) == "call_expression") return true;
    }
    return false;
}

bool passesOn(const std::string& name) {
    static const std::regex middleware(
        "middleware|guard|auth|require|protect|limit|log|valid|cors|helmet|parser|json|"
        "urlencoded|header|csrf|session|compress|upload|multer|morgan|cookie|raw|text",
        std::regex::icase);
    return std::regex_search(name, middleware);
}

}  // namespace

void RouteReader::declare(TSNode node) {
    const std::string_view type = typeOf(node);
    if (type == "import_statement" && values_.text(node).find("express") != std::string::npos) {
        express_ = true;
    }
    if (type == "import_specifier" || type == "import_clause") {
        for (const TSNode child : named(node)) imported_.insert(values_.text(child));
    }
    if (type == "variable_declarator" &&
        values_.text(field(node, "value")).starts_with("require(\"express\")")) {
        express_ = true;
    }
}

bool RouteReader::read(const std::string& object, const std::string& method,
                       const std::vector<TSNode>& arguments) {
    if (object == "axios" || facts_.clients.contains(object)) return false;
    if (method == "use") {
        use(object, arguments);
        return true;
    }
    if (method == "route" && (declared(object) || express_)) {
        add(object, "all", arguments.front());
        return true;
    }
    if ((!isVerb(method) && method != "all") || arguments.size() < 2) return false;
    if (!accepts(object, arguments)) return false;
    if (fallback(arguments.front(), arguments.back())) return true;
    ApiRoute& added = add(object, method, arguments.front());
    if (isFunction(arguments.back()) && !intercepted(arguments)) {
        added.reads = readsOf(arguments.back());
    }
    return true;
}

bool RouteReader::declared(const std::string& name) const {
    return facts_.routers.contains(name) || facts_.applications.contains(name);
}

bool RouteReader::accepts(const std::string& object, const std::vector<TSNode>& arguments) const {
    const TSNode handler = arguments.back();
    const std::string_view type = typeOf(handler);
    const bool written = isFunction(handler);
    // Chemin calculé : seul un gestionnaire « (req, res) » dit qu'il s'agit d'une route.
    if (!readable(values_.url(arguments.front()))) return written && answers(handler);
    const bool passed = type == "identifier" || type == "member_expression" ||
                        type == "call_expression" || type == "array";
    return written || declared(object) ||
           (passed && (express_ || imported_.contains(object)));
}

/// Le repli d'une application d'une seule page ne sert pas l'API.
bool RouteReader::fallback(TSNode path, TSNode handler) const {
    const bool any = typeOf(path) == "regex" || values_.text(path).find('*') == 1;
    return any && values_.text(handler).find("sendFile") != std::string::npos;
}

bool RouteReader::answers(TSNode handler) const {
    const auto parameters = values_.parametersOf(handler);
    return parameters.size() >= 2 &&
           (parameters.front().starts_with("req") || parameters.front().starts_with("_req"));
}

ApiRoute& RouteReader::add(const std::string& object, const std::string& method, TSNode path) {
    ApiRoute added;
    added.router = object;
    added.method = method;
    added.path = values_.url(path);
    added.offset = ts_node_start_byte(path);
    added.computed = !readable(added.path);
    facts_.routes.push_back(std::move(added));
    return facts_.routes.back();
}

void RouteReader::use(const std::string& object, const std::vector<TSNode>& arguments) {
    ApiRoute added;
    added.router = object;
    added.method = "use";
    std::size_t first = 0;
    const UrlParts path = values_.url(arguments.front());
    if (isPathLike(path)) {
        added.path = path;
        first = 1;
    }
    for (std::size_t i = first; i < arguments.size(); ++i) {
        const TSNode argument = arguments[i];
        if (typeOf(argument) == "identifier") {
            added.mounted.push_back(values_.text(argument));
        } else if (isFunction(argument)) {
            added.serves |= values_.parametersOf(argument).size() < 3;
        } else if (typeOf(argument) == "call_expression") {
            added.serves |= !passesOn(values_.text(field(argument, "function")));
        } else {
            added.serves |= typeOf(argument) != "array";
        }
    }
    facts_.routes.push_back(std::move(added));
}

/// Les noms d'un « const {a, b: c = 1} = ... » ; absent s'il garde un reste.
std::optional<std::set<std::string>> RouteReader::destructured(TSNode pattern) const {
    std::set<std::string> names;
    for (TSNode entry : named(pattern)) {
        if (typeOf(entry) == "rest_pattern") return std::nullopt;
        const TSNode left = field(entry, "left");
        if (!ts_node_is_null(left)) entry = left;
        const TSNode key = field(entry, "key");
        names.insert(values_.text(ts_node_is_null(key) ? entry : key));
    }
    return names;
}

/// Les champs tirés de ce `req.body`, ou rien s'il part ailleurs tout entier.
std::optional<std::set<std::string>> RouteReader::taken(TSNode node) const {
    TSNode up = ts_node_parent(node);
    if (typeOf(up) == "member_expression") {
        return std::set<std::string>{values_.text(field(up, "property"))};
    }
    while (typeOf(up) == "parenthesized_expression" || typeOf(up) == "as_expression" ||
           typeOf(up) == "binary_expression") {
        up = ts_node_parent(up);
    }
    const TSNode name = field(up, "name");
    if (typeOf(up) != "variable_declarator" || typeOf(name) != "object_pattern") {
        return std::nullopt;
    }
    return destructured(name);
}

std::optional<std::set<std::string>> RouteReader::readsOf(TSNode handler) const {
    const auto parameters = values_.parametersOf(handler);
    if (parameters.empty()) return std::nullopt;
    const std::string request = parameters.front();
    const std::string whole = request + ".body";
    std::set<std::string> names;
    bool known = true;
    walk(field(handler, "body"), [&](TSNode node) {
        if (typeOf(node) == "identifier" && values_.text(node) == request) {
            known &= typeOf(ts_node_parent(node)) == "member_expression";
        }
        if (typeOf(node) != "member_expression" || values_.text(node) != whole) return;
        const auto found = taken(node);
        known &= found.has_value();
        if (found) names.insert(found->begin(), found->end());
    });
    if (!known) return std::nullopt;
    return names;
}

}  // namespace dragon_eyes::web
