#include "web/flow.hpp"

#include <algorithm>
#include <set>
#include <unordered_map>
#include <utility>

#include "util/secret_names.hpp"
#include "web/security.hpp"
#include "web/syntax.hpp"

namespace dragon_eyes::web {

namespace {

constexpr unsigned kMaxDepth = 400;
/// Au-delà, une valeur dépend de trop de choses pour que le détail importe.
constexpr std::size_t kMaxOrigins = 32;

void merge(ValueOrigins& to, const ValueOrigins& from) {
    for (const ValueOrigin& origin : from) {
        if (to.size() >= kMaxOrigins) return;
        if (std::ranges::find(to, origin) == to.end()) to.push_back(origin);
    }
}

bool isFunctionNode(std::string_view type) {
    return type == "arrow_function" || type == "function_expression" ||
           type == "function_declaration" || type == "method_definition" ||
           type == "generator_function" || type == "generator_function_declaration";
}

bool isAny(std::string_view name, const std::set<std::string_view>& names) {
    return names.contains(name);
}

/// Rendent une valeur qui ne peut plus rien injecter.
bool cleans(std::string_view name) {
    static const std::set<std::string_view> names{
        "Number",    "parseInt",   "parseFloat",         "Boolean", "encodeURIComponent",
        "includes",  "has",        "test",               "indexOf", "isArray",
        "isInteger", "startsWith", "endsWith",           "some",    "every",
        "basename",  "randomUUID", "randomBytes"};
    if (isAny(name, names)) return true;
    for (const char* word : {"sanitize", "Sanitize", "escape", "Escape", "purify", "hash"}) {
        if (name.find(word) != std::string_view::npos) return true;
    }
    return false;
}

bool opensPath(std::string_view object, std::string_view method) {
    static const std::set<std::string_view> files{
        "readFile",  "readFileSync",     "writeFile",         "writeFileSync", "appendFile",
        "unlink",    "unlinkSync",       "createReadStream",  "createWriteStream",
        "readdir",   "readdirSync",      "rm",                "rmSync"};
    static const std::set<std::string_view> replies{"sendFile", "download"};
    const bool response = object == "res" || object == "response";
    return (response && replies.contains(method)) || files.contains(method);
}

/// Nom de la propriété d'un motif `{ a, b: c, d = 1, ...e }` et ce qui la reçoit.
std::pair<std::string, TSNode> property(TSNode entry, std::string_view source) {
    const std::string_view type = typeOf(entry);
    if (type == "shorthand_property_identifier_pattern") return {std::string(textOf(entry, source)), entry};
    if (type == "pair_pattern") return {std::string(textOf(field(entry, "key"), source)), field(entry, "value")};
    if (type == "object_assignment_pattern") {
        return {std::string(textOf(field(entry, "left"), source)), field(entry, "left")};
    }
    if (type == "rest_pattern") return {"...", namedChild(entry, 0)};
    return {{}, entry};
}

bool isSchemaParse(TSNode node, std::string_view source) {
    if (typeOf(node) != "call_expression") return false;
    const TSNode callee = field(node, "function");
    const std::string_view method = textOf(field(callee, "property"), source);
    return (method == "parse" || method == "parseAsync") &&
           textOf(field(callee, "object"), source) != "JSON";
}

/// `req.body.x`, `location.hash`, `process.env.X` : ce qui vient du dehors.
bool isExternal(std::string_view object, std::string_view property) {
    static const std::set<std::string_view> request{"body",    "query",   "params",
                                                    "headers", "cookies", "files"};
    static const std::set<std::string_view> address{"search", "hash", "href", "pathname"};
    if (object == "req" || object == "request" || object == "ctx.request") {
        return request.contains(property);
    }
    if (object == "location" || object == "window.location") return address.contains(property);
    return object == "document" && property == "cookie";
}

std::vector<TSNode> argumentsOf(TSNode call) {
    std::vector<TSNode> arguments;
    for (const TSNode child : childrenOf(field(call, "arguments"))) {
        if (ts_node_is_named(child) && typeOf(child) != "comment") arguments.push_back(child);
    }
    return arguments;
}

/// Ce qu'une fonction appelée par ce nom fait de son premier argument.
bool isQuery(bool method, std::string_view name) {
    return method && (name == "query" || name == "execute" || name == "raw" || name == "prepare");
}

/// `eval(x)` ou `child_process.exec(x)`, mais pas « regex.exec(x) », qui n'exécute rien.
bool executes(bool method, std::string_view object, std::string_view name) {
    const bool runner = name == "eval" || name == "exec" || name == "execSync";
    return runner && (!method || object == "child_process");
}

/// Un motif ancré qui ne laisse passer aucun texte libre.
bool isStrict(std::string_view pattern) {
    if (!pattern.starts_with('^') || !pattern.ends_with('$')) return false;
    for (const char* loose : {".*", ".+", "[^", "\\S", "\\D", "\\W", "|"}) {
        if (pattern.find(loose) != std::string_view::npos) return false;
    }
    return true;
}

bool isConstantName(std::string_view name) {
    return name.size() > 1 && std::ranges::all_of(name, [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    });
}

bool isName(std::string_view type) {
    return type == "identifier" || type == "shorthand_property_identifier";
}

/// Ce que reçoit un rappel passé à la méthode : l'erreur d'un « catch » n'est pas la valeur
/// attendue.
ValueOrigins handedTo(std::string_view method, const ValueOrigins& receiver) {
    return method == "catch" || method == "finally" ? ValueOrigins{} : receiver;
}

/// Rang du paramètre qui reçoit la position dans la liste, qui n'est qu'un nombre.
int positionParameter(std::string_view method) {
    static const std::set<std::string_view> lists{"map",   "forEach", "filter",   "flatMap",
                                                  "some",  "every",   "find",     "findIndex"};
    if (lists.contains(method)) return 1;
    return method == "reduce" ? 2 : -1;
}

/// « !ids.every((id) => Number.isInteger(id)) » : la liste entière n'est faite que de nombres.
std::string allNumbers(TSNode list, TSNode test, std::string_view source) {
    const bool numbers = typeOf(list) == "identifier" &&
                         textOf(test, source).find("Number.is") != std::string_view::npos;
    return numbers ? std::string(textOf(list, source)) : std::string{};
}

/// « liste.map(f) » rend ce que f produit, pas la liste.
bool producesItsOwn(std::string_view method, TSNode call) {
    const std::vector<TSNode> arguments = argumentsOf(call);
    return (method == "map" || method == "flatMap") && !arguments.empty() &&
           isFunctionNode(typeOf(arguments.front()));
}

/// Nom que valide « motif.test(x) » ou « LISTE.includes(x) », refusé sinon ; vide autrement.
std::string checkedName(TSNode call, std::string_view source) {
    if (typeOf(call) != "call_expression") return {};
    const TSNode callee = field(call, "function");
    const TSNode object = field(callee, "object");
    const std::string_view method = textOf(field(callee, "property"), source);
    const std::vector<TSNode> arguments = argumentsOf(call);
    if (arguments.size() != 1) return {};
    const bool plain = typeOf(arguments.front()) == "identifier";
    if (!plain && method != "every") return {};
    if (method == "every") return allNumbers(object, arguments.front(), source);
    const bool shape = method == "test" && typeOf(object) == "regex" &&
                       isStrict(textOf(field(object, "pattern"), source));
    const bool listed = method == "includes" && isConstantName(textOf(object, source));
    const bool number = textOf(object, source) == "Number" &&
                        (method == "isFinite" || method == "isInteger" || method == "isSafeInteger");
    return shape || listed || number ? std::string(textOf(arguments.front(), source)) : std::string{};
}

/// « if (!/^M\d{2}$/.test(mois)) return; » : la suite ne voit qu'une valeur de cette forme.
std::vector<std::string> validatedBy(TSNode statement, std::string_view source) {
    TSNode exit = field(statement, "consequence");
    if (typeOf(exit) == "statement_block") {
        const std::vector<TSNode> body = childrenOf(exit);
        exit = body.size() < 2 ? TSNode{} : body[body.size() - 2];
    }
    const std::string_view how = typeOf(exit);
    if (how != "return_statement" && how != "throw_statement" && how != "continue_statement") {
        return {};
    }
    std::vector<std::string> names;
    std::vector<TSNode> pending{namedChild(field(statement, "condition"), 0)};
    while (!pending.empty()) {
        const TSNode test = pending.back();
        pending.pop_back();
        const std::string_view op = textOf(field(test, "operator"), source);
        if (op == "||") {
            pending.push_back(field(test, "left"));
            pending.push_back(field(test, "right"));
        } else if (op == "&&") {
            // « x !== null && !Number.isInteger(x) » : reste null, ou ce que le test admet.
            if (textOf(field(field(test, "left"), "operator"), source) == "!==") {
                pending.push_back(field(test, "right"));
            }
        } else if (op == "!") {
            names.push_back(checkedName(field(test, "argument"), source));
        }
    }
    return names;
}

/// Oublie ce que valaient les noms d'un motif.
void forget(std::unordered_map<std::string, ValueOrigins>& variables, TSNode pattern,
            std::string_view source) {
    dragon_eyes::web::walk(pattern, [&](TSNode node) {
        const std::string_view type = typeOf(node);
        if (type == "identifier" || type == "shorthand_property_identifier_pattern") {
            variables.erase(std::string(textOf(node, source)));
        }
    });
}

/// `Object.keys(x)` d'un objet validé par un schéma : des noms fixés par le code.
bool keepsShape(TSNode call, const std::string& object, const std::string& name,
                const std::set<std::string>& shaped, std::string_view source) {
    if (object != "Object" || name != "keys") return false;
    const std::vector<TSNode> arguments = argumentsOf(call);
    return arguments.size() == 1 &&
           shaped.contains(std::string(textOf(arguments.front(), source)));
}

class Analyzer {
public:
    Analyzer(const std::string& path, std::string_view source) : path_(path), source_(source) {}

    FunctionFlow run(TSNode function) {
        parameters(function);
        const TSNode body = field(function, "body");
        if (typeOf(body) == "statement_block") {
            walk(body, 0, false);
        } else {
            merge(result_.flow.result, value(body, 0));  // « x => expression »
        }
        return std::move(result_);
    }

private:
    std::string text(TSNode node) const { return std::string(textOf(node, source_)); }

    Location at(TSNode node) const {
        return {path_, lineOf(node), ts_node_start_point(node).column + 1};
    }

    // --- Paramètres ------------------------------------------------------------------------

    void parameters(TSNode function) {
        const TSNode single = field(function, "parameter");
        if (!ts_node_is_null(single)) {
            result_.parameters.push_back({});
            bind(single, parameter());
        }
        for (const TSNode child : childrenOf(field(function, "parameters"))) {
            if (!ts_node_is_named(child) || typeOf(child) == "comment") continue;
            declareParameter(child);
        }
    }

    ValueOrigins parameter() { return {{ValueOrigin::Kind::Parameter, 0, slot_++, {}}}; }

    void declareParameter(TSNode node) {
        TSNode pattern = node;
        // TypeScript enveloppe le motif ; une valeur par défaut aussi.
        if (const TSNode inner = field(node, "pattern"); !ts_node_is_null(inner)) pattern = inner;
        if (typeOf(pattern) == "assignment_pattern") pattern = field(pattern, "left");
        std::vector<std::string> keys;
        if (typeOf(pattern) == "object_pattern") {
            for (const TSNode entry : childrenOf(pattern)) {
                if (!ts_node_is_named(entry)) continue;
                const auto [key, target] = property(entry, source_);
                if (key.empty()) continue;
                keys.push_back(key);
                bind(target, parameter());
            }
        }
        if (keys.empty()) bind(pattern, parameter());
        result_.parameters.push_back(std::move(keys));
    }

    /// Donne la valeur à tous les noms d'un motif.
    void bind(TSNode pattern, const ValueOrigins& origins) {
        std::vector<TSNode> pending{pattern};
        while (!pending.empty()) {
            const TSNode node = pending.back();
            pending.pop_back();
            const std::string_view type = typeOf(node);
            if (type == "identifier" || type == "shorthand_property_identifier_pattern") {
                merge(variables_[text(node)], origins);
            } else if (type == "pair_pattern") {
                pending.push_back(field(node, "value"));
            } else if (type == "assignment_pattern" || type == "object_assignment_pattern") {
                pending.push_back(field(node, "left"));
            } else {
                for (const TSNode child : childrenOf(node)) {
                    if (ts_node_is_named(child)) pending.push_back(child);
                }
            }
        }
    }

    // --- Instructions ----------------------------------------------------------------------

    /// `callback` : dans un rappel, dont les retours ne sont pas ceux de la fonction.
    void walk(TSNode node, unsigned depth, bool callback) {
        if (depth > kMaxDepth || !ts_node_is_named(node)) return;
        const std::string_view type = typeOf(node);
        if (type == "function_declaration" || type == "class_declaration") return;
        if (type == "variable_declarator") return declare(node, depth);
        if (type == "return_statement") {
            const ValueOrigins returned = value(namedChild(node, 0), depth + 1);
            if (!callback) {
                merge(result_.flow.result, returned);
            } else if (returns_ != nullptr) {
                merge(*returns_, returned);
            }
            return;
        }
        if (type.ends_with("expression") || type.starts_with("jsx_")) {
            value(node, depth + 1);
            return;
        }
        for (const TSNode child : childrenOf(node)) walk(child, depth + 1, callback);
        if (type != "if_statement") return;
        for (const std::string& name : validatedBy(node, source_)) variables_[name].clear();
    }

    void declare(TSNode node, unsigned depth) {
        const TSNode name = field(node, "name");
        const TSNode initial = field(node, "value");
        if (isFunctionNode(typeOf(initial))) return;  // Analysée à part.
        const ValueOrigins origins = value(initial, depth + 1);
        // Les clés d'un objet validé par un schéma sont celles du schéma.
        if (typeOf(name) == "identifier" && isSchemaParse(initial, source_)) shaped_.insert(text(name));
        bind(name, origins);
    }

    // --- Valeurs ---------------------------------------------------------------------------

    ValueOrigins value(TSNode node, unsigned depth) {
        if (depth > kMaxDepth || ts_node_is_null(node)) return {};
        const std::string_view type = typeOf(node);
        sinks(node, type, depth);
        if (isName(type)) return named(node);
        if (type == "member_expression" || type == "subscript_expression") {
            return member(node, depth);
        }
        if (type == "call_expression" || type == "new_expression") return call(node, depth);
        if (type == "assignment_expression" || type == "augmented_assignment_expression") {
            return assignment(node, depth);
        }
        if (type == "binary_expression") return binary(node, depth);
        if (type == "ternary_expression") return choice(node, depth);
        if (type == "unary_expression" || type == "update_expression") {
            value(field(node, "argument"), depth + 1);
            return {};
        }
        if (isFunctionNode(type)) return rappel(node, {}, depth);
        return all(node, depth);
    }

    ValueOrigins choice(TSNode node, unsigned depth) {
        value(field(node, "condition"), depth + 1);
        ValueOrigins both = value(field(node, "consequence"), depth + 1);
        merge(both, value(field(node, "alternative"), depth + 1));
        return both;
    }

    ValueOrigins all(TSNode node, unsigned depth) {
        ValueOrigins total;
        for (const TSNode child : childrenOf(node)) {
            if (!ts_node_is_named(child)) continue;
            const std::string_view type = typeOf(child);
            if (type == "statement_block") {
                walk(child, depth + 1, true);
            } else {
                merge(total, value(child, depth + 1));
            }
        }
        return total;
    }

    /// Rappel anonyme : ses paramètres reçoivent `inputs`, son expression est son résultat.
    ValueOrigins rappel(TSNode function, const ValueOrigins& inputs, unsigned depth,
                        int position = -1) {
        int rank = 0;
        for (const TSNode parameter : childrenOf(field(function, "parameters"))) {
            if (!ts_node_is_named(parameter) || typeOf(parameter) == "comment") continue;
            forget(variables_, parameter, source_);
            if (rank++ != position) bind(parameter, inputs);
        }
        bind(field(function, "parameter"), inputs);
        const TSNode body = field(function, "body");
        if (typeOf(body) != "statement_block") return value(body, depth + 1);
        ValueOrigins returned;
        ValueOrigins* const outer = std::exchange(returns_, &returned);
        walk(body, depth + 1, true);
        returns_ = outer;
        return returned;
    }

    ValueOrigins named(TSNode node) const {
        const std::string name = text(node);
        ValueOrigins origins;
        if (const auto known = variables_.find(name); known != variables_.end()) {
            origins = known->second;
        }
        if (namesSecret(name)) merge(origins, {{ValueOrigin::Kind::Secret, 0, 0, name}});
        return origins;
    }

    ValueOrigins member(TSNode node, unsigned depth) {
        const TSNode object = field(node, "object");
        const std::string_view owner = textOf(object, source_);
        const std::string property = text(field(node, "property"));
        if (isExternal(owner, property)) return {{ValueOrigin::Kind::External, 0, 0, {}}};
        if (owner == "process" && (property == "argv" || property == "env")) {
            return {{ValueOrigin::Kind::Launch, 0, 0, {}}};
        }
        value(field(node, "index"), depth + 1);
        ValueOrigins origins = value(object, depth + 1);
        if (property == "length") return {};
        if (namesSecret(property)) merge(origins, {{ValueOrigin::Kind::Secret, 0, 0, property}});
        return origins;
    }

    ValueOrigins binary(TSNode node, unsigned depth) {
        ValueOrigins both = value(field(node, "left"), depth + 1);
        merge(both, value(field(node, "right"), depth + 1));
        const std::string_view op = textOf(field(node, "operator"), source_);
        // Seuls « + » et les choix transmettent le texte ; le reste rend un nombre ou un booléen.
        return op == "+" || op == "||" || op == "??" || op == "&&" ? both : ValueOrigins{};
    }

    ValueOrigins assignment(TSNode node, unsigned depth) {
        const TSNode left = field(node, "left");
        const ValueOrigins origins = value(field(node, "right"), depth + 1);
        if (typeOf(left) == "identifier") {
            merge(variables_[text(left)], origins);
        } else {
            TSNode root = left;
            while (!ts_node_is_null(field(root, "object"))) root = field(root, "object");
            if (typeOf(root) == "identifier") merge(variables_[text(root)], origins);
        }
        return origins;
    }

    // --- Appels ----------------------------------------------------------------------------

    FlowArgument argument(TSNode node, const ValueOrigins& receiver, unsigned depth,
                          int position = -1) {
        FlowArgument result;
        if (isFunctionNode(typeOf(node))) {
            result.all = rappel(node, receiver, depth, position);
            return result;
        }
        if (typeOf(node) != "object") {
            result.all = value(node, depth + 1);
            return result;
        }
        result.object = true;
        for (const TSNode entry : childrenOf(node)) {
            if (!ts_node_is_named(entry)) continue;
            const bool pair = typeOf(entry) == "pair";
            const ValueOrigins origins = value(pair ? field(entry, "value") : entry, depth + 1);
            merge(result.all, origins);
            if (typeOf(entry) == "spread_element") {
                merge(result.spread, origins);
            } else {
                merge(result.properties[text(pair ? field(entry, "key") : entry)], origins);
            }
        }
        return result;
    }

    /// L'appel avant que sa cible soit connue : ses arguments, et ce qu'il rend à défaut.
    PendingCall pendingCall(TSNode node, const std::string& name, bool method,
                            const ValueOrigins& receiver, unsigned depth) {
        PendingCall pending;
        pending.name = name;
        for (const TSNode child : argumentsOf(node)) {
            pending.arguments.push_back(
                argument(child, handedTo(name, receiver), depth, positionParameter(name)));
        }
        if (!method || !producesItsOwn(name, node)) pending.otherwise = receiver;
        // « table.get(clé) » rend ce que la table contient, pas la clé.
        if (!(method && name == "get" && pending.arguments.size() == 1)) {
            for (const FlowArgument& each : pending.arguments) merge(pending.otherwise, each.all);
        }
        return pending;
    }

    ValueOrigins call(TSNode node, unsigned depth) {
        const bool isNew = typeOf(node) == "new_expression";
        const TSNode callee = field(node, isNew ? "constructor" : "function");
        const bool method = typeOf(callee) == "member_expression";
        const TSNode object = method ? field(callee, "object") : TSNode{};
        const std::string name = text(method ? field(callee, "property") : callee);
        const ValueOrigins receiver = method ? value(object, depth + 1) : ValueOrigins{};

        PendingCall pending = pendingCall(node, name, method, receiver, depth);
        const std::string_view owner = typeOf(object);
        if (owner == "identifier" || owner == "this") pending.object = text(object);
        ValueOrigins known;
        if (hasKnownEffect(node, object, pending, known)) return known;
        // Sans nom simple, la cible ne sera jamais trouvée.
        if (typeOf(callee) != "identifier" && pending.object.empty()) return pending.otherwise;
        const auto index = static_cast<unsigned>(result_.pending.size());
        result_.flow.calls.push_back({{}, at(node), {}});
        result_.pending.push_back(std::move(pending));
        return {{ValueOrigin::Kind::Result, index, 0, {}}};
    }

    /// Vrai si l'effet de l'appel se sait sans connaître sa cible ; `result` le reçoit.
    bool hasKnownEffect(TSNode node, TSNode object, const PendingCall& call,
                        ValueOrigins& result) {
        const std::string& name = call.name;
        if (name == "useSearchParams") {
            result = {{ValueOrigin::Kind::External, 0, 0, {}}};
            return true;
        }
        if (name == "push" || name == "unshift") {
            // La liste reçoit les valeurs ; l'appel, lui, ne rend que sa longueur.
            if (typeOf(object) == "identifier") merge(variables_[text(object)], call.otherwise);
            return true;
        }
        return cleans(name) || keepsShape(node, text(object), name, shaped_, source_);
    }

    // --- Opérations dangereuses ------------------------------------------------------------

    void sink(FlowSink::Kind kind, TSNode node, const ValueOrigins& origins) {
        if (origins.empty()) return;
        result_.flow.sinks.push_back({kind, at(node), excerpt(node, source_), origins});
    }

    void sinks(TSNode node, std::string_view type, unsigned depth) {
        // Les constantes ne servent qu'à taire les motifs : ici, la provenance tranche.
        static const std::set<std::string> none;
        const SecurityScope scope{source_, none, [](const std::string&) { return true; }};
        for (const Finding& finding : inspectSecurity(node, scope)) {
            if (finding.kind != FactKind::ConcatenatedQuery) continue;
            // Les morceaux seuls, sans repasser par les puits du texte assemblé.
            const bool sum = type == "binary_expression";
            sink(FlowSink::Kind::Query, node, sum ? binary(node, depth) : all(node, depth));
        }
        if (type == "call_expression") callSinks(node, depth);
        if (type == "assignment_expression") {
            const std::string_view target = textOf(field(field(node, "left"), "property"), source_);
            if (target == "innerHTML" || target == "outerHTML") {
                sink(FlowSink::Kind::Value, node, value(field(node, "right"), depth + 1));
            }
        }
    }

    void callSinks(TSNode node, unsigned depth) {
        const std::vector<TSNode> arguments = argumentsOf(node);
        if (arguments.empty() || isFunctionNode(typeOf(arguments.front()))) return;
        const TSNode callee = field(node, "function");
        const bool method = typeOf(callee) == "member_expression";
        const std::string_view object = textOf(field(callee, "object"), source_);
        const std::string_view name =
            textOf(method ? field(callee, "property") : callee, source_);
        const TSNode first = arguments.front();
        if (isQuery(method, name)) {
            // Un texte SQL assemblé est déjà relevé : ici, la requête reçue toute faite.
            if (typeOf(first) == "identifier") {
                sink(FlowSink::Kind::Query, first, value(first, depth + 1));
            }
        } else if (opensPath(object, name)) {
            sink(FlowSink::Kind::Path, first, value(first, depth + 1));
        } else if (executes(method, object, name)) {
            sink(FlowSink::Kind::Value, first, value(first, depth + 1));
        } else if (object == "console" || object == "logger") {
            for (const TSNode each : arguments) {
                sink(FlowSink::Kind::Log, node, value(each, depth + 1));
            }
        }
    }

    const std::string& path_;
    std::string_view source_;
    ValueOrigins* returns_ = nullptr;  ///< Reçoit les retours du rappel en cours.
    FunctionFlow result_;
    std::unordered_map<std::string, ValueOrigins> variables_;
    std::set<std::string> shaped_;
    unsigned slot_ = 0;
};

}  // namespace

FunctionFlow analyzeFlow(TSNode function, const std::string& path, std::string_view source) {
    return Analyzer(path, source).run(function);
}

std::vector<ValueOrigins> argumentsFor(const PendingCall& call,
                                       const std::vector<std::vector<std::string>>& parameters) {
    std::vector<ValueOrigins> ranked;
    for (std::size_t i = 0; i < parameters.size(); ++i) {
        const FlowArgument* given = i < call.arguments.size() ? &call.arguments[i] : nullptr;
        if (parameters[i].empty()) {
            ranked.push_back(given ? given->all : ValueOrigins{});
            continue;
        }
        for (const std::string& key : parameters[i]) {
            ValueOrigins origins;
            if (given && !given->object) origins = given->all;
            if (given && given->object) {
                origins = given->spread;
                const auto found = given->properties.find(key);
                if (found != given->properties.end()) merge(origins, found->second);
            }
            ranked.push_back(std::move(origins));
        }
    }
    return ranked;
}

void settleUnknownCalls(FunctionFlow& function) {
    DataFlow& flow = function.flow;
    std::vector<ValueOrigins> settled(flow.calls.size());
    const auto rewrite = [&](ValueOrigins& origins) {
        ValueOrigins result;
        for (const ValueOrigin& origin : origins) {
            const bool unknown = origin.kind == ValueOrigin::Kind::Result &&
                                 flow.calls[origin.call].calleeId.empty();
            merge(result, unknown ? settled[origin.call] : ValueOrigins{origin});
        }
        origins = std::move(result);
    };
    // Un appel ne reçoit que des résultats d'appels antérieurs : l'ordre suffit.
    for (std::size_t i = 0; i < flow.calls.size(); ++i) {
        settled[i] = function.pending[i].otherwise;
        rewrite(settled[i]);
        for (ValueOrigins& argument : flow.calls[i].arguments) rewrite(argument);
    }
    for (FlowSink& sink : flow.sinks) rewrite(sink.origins);
    rewrite(flow.result);
}

}  // namespace dragon_eyes::web
