#include "web/routes.hpp"

#include <algorithm>
#include <map>
#include <regex>

#include "util/files.hpp"
#include "web/syntax.hpp"

namespace dragon_eyes::web {

namespace {

bool isFunctionNode(std::string_view type) {
    return type == "arrow_function" || type == "function_expression" ||
           type == "function_declaration";
}

std::vector<TSNode> namedChildren(TSNode node) {
    std::vector<TSNode> children;
    for (const TSNode child : childrenOf(node)) {
        if (ts_node_is_named(child) && typeOf(child) != "comment") children.push_back(child);
    }
    return children;
}

bool matches(const std::string& text, const std::regex& pattern) {
    return std::regex_search(text, pattern);
}

/// Ce qu'un nom de fonction intermédiaire promet.
Protection named(const std::string& name) {
    static const std::regex limiter("limit|throttl|bruteforce", std::regex::icase);
    static const std::regex validator("valid|schema", std::regex::icase);
    static const std::regex guard(
        "require|auth|protect|ensure|islogged|passport|jwt|verifytoken|permission|isadmin",
        std::regex::icase);
    Protection protection;
    protection.limiter = matches(name, limiter);
    protection.validator = matches(name, validator);
    protection.guard = !protection.limiter && matches(name, guard);
    return protection;
}

/// Une limite par compte se reconnaît à une clé tirée de ce que la requête désigne.
bool keyedByAccount(const std::string& code) {
    static const std::regex account(
        R"(\b(key|keyGenerator)\b[\s\S]*(\bbody\b|user_?name|e-?mail|login|account))",
        std::regex::icase);
    return matches(code, account);
}

/// Une fonction écrite sur place protège si elle sait répondre « non autorisé ».
Protection inlined(std::string_view body) {
    static const std::regex refusal(R"(\b(401|403)\b|unauthori[sz]ed|forbidden)",
                                    std::regex::icase);
    Protection protection;
    protection.guard = matches(std::string(body), refusal);
    return protection;
}

class Reader {
public:
    explicit Reader(std::string_view source) : source_(source) {}

    Routing run(TSNode root) {
        walk(root, [&](TSNode node) {
            const std::string_view type = typeOf(node);
            if (type == "variable_declarator") declare(node);
            if (type == "function_declaration" && inlined(textOf(node, source_)).guard) {
                routing_.refusers.insert(text(field(node, "name")));
            }
            // « import {api} from ... » : l'application est peut-être déclarée ailleurs.
            if (type == "import_specifier") {
                const TSNode alias = field(node, "alias");
                imported_.insert(text(ts_node_is_null(alias) ? field(node, "name") : alias));
            }
            if (type == "import_clause" && typeOf(namedChild(node, 0)) == "identifier") {
                imported_.insert(text(namedChild(node, 0)));
            }
        });
        std::vector<TSNode> calls;
        walk(root, [&](TSNode node) {
            if (typeOf(node) == "call_expression") calls.push_back(node);
        });
        std::ranges::sort(calls, {}, [](TSNode node) { return ts_node_start_byte(node); });
        for (const TSNode call : calls) step(call);
        return std::move(routing_);
    }

private:
    std::string text(TSNode node) const { return std::string(textOf(node, source_)); }

    /// Routeurs, listes de modules, et intermédiaires rangés dans une variable.
    void declare(TSNode node) {
        const std::string name = text(field(node, "name"));
        const TSNode value = field(node, "value");
        if (typeOf(value) == "array") {
            for (const TSNode item : namedChildren(value)) lists_[name].push_back(text(item));
        }
        if (isFunctionNode(typeOf(value))) values_[name] = text(value);  // Fabrique locale.
        if (typeOf(value) != "call_expression") return;
        const std::string callee = text(field(value, "function"));
        if (callee == "Router" || callee == "express.Router") routing_.routers.insert(name);
        if (callee == "express") {
            routing_.routers.insert(name);
            routing_.applications.insert(name);
        }
        aliases_[name] = callee;
        values_[name] = text(value);
    }

    void step(TSNode call) {
        const TSNode callee = field(call, "function");
        const std::string router = text(field(callee, "object"));
        const std::string method = text(field(callee, "property"));
        const bool route = method == "get" || method == "post" || method == "put" ||
                           method == "patch" || method == "delete";
        if (!mayRoute(router) || (!route && method != "use")) return;
        std::vector<TSNode> arguments = namedChildren(field(call, "arguments"));
        RouterStep step;
        step.router = router;
        step.method = route ? method : "";
        step.line = lineOf(call);
        step.column = ts_node_start_point(call).column + 1;
        if (!arguments.empty() && isPath(arguments.front())) {
            step.paths = pathsIn(arguments.front());
            arguments.erase(arguments.begin());
        }
        if (route) {
            if (arguments.empty() || step.paths.empty()) return;  // « map.get(clé) ».
            inspectHandler(arguments.back(), step);
            arguments.pop_back();
        }
        for (const TSNode argument : arguments) middleware(argument, step);
        routing_.steps.push_back(std::move(step));
    }

    bool mayRoute(const std::string& name) const {
        return routing_.routers.contains(name) || imported_.contains(name);
    }

    static bool isPath(TSNode node) {
        const std::string_view type = typeOf(node);
        if (type == "string" || type == "template_string") return true;
        const auto items = namedChildren(node);
        return type == "array" && !items.empty() && typeOf(items.front()) == "string";
    }

    std::vector<std::string> pathsIn(TSNode node) const {
        std::vector<std::string> paths;
        const std::vector<TSNode> items =
            typeOf(node) == "array" ? namedChildren(node) : std::vector<TSNode>{node};
        for (const TSNode item : items) {
            const std::string raw = text(item);
            if (raw.size() >= 2) paths.push_back(raw.substr(1, raw.size() - 2));
        }
        return paths;
    }

    void middleware(TSNode node, RouterStep& step) {
        const std::string_view type = typeOf(node);
        if (isFunctionNode(type)) {
            step.protection.add(inlined(textOf(node, source_)));
        } else if (type == "call_expression") {
            step.protection.add(named(text(field(node, "function"))));
            step.protection.perAccount |= keyedByAccount(text(node));
        } else if (type == "spread_element") {
            const std::string list = text(namedChild(node, 0));
            for (const auto& item : lists_[list]) step.mounted.push_back(item);
        } else if (type == "identifier") {
            const std::string name = text(node);
            step.mounted.push_back(name);
            // « const guard = limiter() » : la valeur dit ce que c'est, pas le nom.
            const auto alias = aliases_.find(name);
            step.protection.add(named(alias == aliases_.end() ? name : alias->second));
            const auto value = values_.find(name);
            if (value == values_.end()) return;
            // « limiter() » sans argument : la clé est écrite dans la fabrique.
            const auto factory = alias != aliases_.end() && value->second == alias->second + "()"
                                     ? values_.find(alias->second)
                                     : value;
            step.protection.perAccount |=
                factory != values_.end() && keyedByAccount(factory->second);
        }
    }

    void inspectHandler(TSNode handler, RouterStep& step) const {
        if (!isFunctionNode(typeOf(handler))) return;  // Contrôleur écrit ailleurs.
        const std::string body = text(handler);
        static const std::regex inlineGuard(R"(if\s*\(\s*!\s*req\.(user|session|auth)\b)");
        // Un schéma, un lecteur à qui le corps est confié, ou un refus 400 écrit à la main.
        static const std::regex validation(
            R"(\.(safeParse|parse)(Async)?\(|validat|\bparse\w*\(\s*req\.body|status\(\s*(400|422)\s*\))");
        static const std::regex jsonParse(R"(JSON\.parse\()");
        step.protection.guard |= matches(body, inlineGuard);
        step.protection.validator |= matches(std::regex_replace(body, jsonParse, "("), validation);
        step.readsBody = body.find("req.body") != std::string::npos;
        // Un bouchon qui ne regarde pas la requête ne permet d'essayer aucun mot de passe.
        step.inert = body.find("req.") == std::string::npos;
        static const std::regex attempts(R"(attempts?\b|lockout|locked_?until|failed_?(logins?|attempts?|count))",
                                         std::regex::icase);
        step.countsAttempts = matches(body, attempts);
    }

    std::string_view source_;
    Routing routing_;
    std::set<std::string> imported_;
    std::map<std::string, std::string> aliases_;
    std::map<std::string, std::string> values_;  ///< Texte de l'appel rangé dans la variable.
    std::map<std::string, std::vector<std::string>> lists_;
};

}  // namespace

Routing readRouting(TSNode root, std::string_view source) {
    return Reader(source).run(root);
}

}  // namespace dragon_eyes::web
