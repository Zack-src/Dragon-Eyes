#include "web/fixed.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <unordered_map>

#include "web/syntax.hpp"

namespace dragon_eyes::web {

void Proof::add(const Proof& other) {
    unknown = unknown || other.unknown;
    for (const Need& need : other.needs) {
        if (std::ranges::find(needs, need) == needs.end()) needs.push_back(need);
    }
}

namespace {

constexpr unsigned kMaxDepth = 24;
/// Étapes accordées à une preuve : des noms qui se citent en double feraient exploser le coût.
constexpr unsigned kBudget = 2000;

const Proof kUnknown{true, {}};

bool isFunctionNode(std::string_view type) {
    return type == "arrow_function" || type == "function_expression" ||
           type == "function_declaration" || type == "method_definition" ||
           type == "generator_function" || type == "generator_function_declaration";
}

bool isConstantName(std::string_view name) {
    return name.size() > 1 && std::ranges::all_of(name, [](char c) {
        return std::isupper(static_cast<unsigned char>(c)) != 0 ||
               std::isdigit(static_cast<unsigned char>(c)) != 0 || c == '_';
    });
}

bool isLiteral(std::string_view type) {
    static const std::set<std::string_view> literals{
        "string", "number", "true", "false", "null", "undefined", "string_fragment",
        "escape_sequence", "comment"};
    return literals.contains(type);
}

/// Rendent leur liste, raccourcie ou réordonnée, ou le texte qu'elle forme.
bool keepsContent(std::string_view method) {
    static const std::set<std::string_view> names{"filter", "slice",  "sort",     "reverse",
                                                  "concat", "trim",   "toString", "toUpperCase",
                                                  "join",   "toLowerCase"};
    return names.contains(method);
}

/// Rendent un nombre ou un booléen.
bool returnsNoText(std::string_view name) {
    static const std::set<std::string_view> names{"push",     "unshift", "indexOf", "includes",
                                                  "has",      "test",    "Number",  "parseInt",
                                                  "parseFloat", "Boolean"};
    return names.contains(name);
}

std::vector<TSNode> namedChildren(TSNode node) {
    std::vector<TSNode> children;
    for (const TSNode child : childrenOf(node)) {
        if (ts_node_is_named(child) && typeOf(child) != "comment") children.push_back(child);
    }
    return children;
}

class Prover {
public:
    explicit Prover(std::string_view source) : source_(source) {}

    /// La preuve d'une expression, avec un effort borné.
    Proof proveWhole(TSNode node) const {
        steps_ = 0;
        return prove(node, 0);
    }

private:
    Proof prove(TSNode node, unsigned depth) const {
        if (depth > kMaxDepth || ++steps_ > kBudget || ts_node_is_null(node)) return kUnknown;
        const std::string_view type = typeOf(node);
        if (isLiteral(type)) return {};
        if (type == "identifier" || type == "shorthand_property_identifier") {
            return isConstantName(textOf(node, source_)) ? Proof{} : named(node, depth);
        }
        return expression(node, type, depth);
    }

    /// Ce qui se compose d'autres expressions.
    Proof expression(TSNode node, std::string_view type, unsigned depth) const {
        if (type == "member_expression" || type == "subscript_expression") return member(node);
        if (type == "call_expression") return call(node, depth);
        if (type == "unary_expression" || type == "update_expression") return {};
        if (type == "binary_expression") return binary(node, depth);
        if (type == "ternary_expression") {
            Proof both = prove(field(node, "consequence"), depth + 1);
            both.add(prove(field(node, "alternative"), depth + 1));
            return both;
        }
        const bool composed = type == "template_string" || type == "array" ||
                              type == "parenthesized_expression" ||
                              type == "template_substitution" || type == "spread_element";
        return composed ? pieces(node, depth) : kUnknown;
    }

    std::string text(TSNode node) const { return std::string(textOf(node, source_)); }

    Proof pieces(TSNode node, unsigned depth) const {
        Proof total;
        std::string_view before;
        for (const TSNode child : namedChildren(node)) {
            // « $${n} » numérote un paramètre lié : la valeur reste à part de la requête.
            const bool placeholder =
                typeOf(child) == "template_substitution" && before.ends_with('$');
            if (!placeholder) total.add(prove(child, depth + 1));
            before = textOf(child, source_);
        }
        return total;
    }

    Proof binary(TSNode node, unsigned depth) const {
        const std::string_view op = textOf(field(node, "operator"), source_);
        // Seuls « + » et les choix transmettent un texte.
        if (op != "+" && op != "||" && op != "??" && op != "&&") return {};
        Proof both = prove(field(node, "left"), depth + 1);
        both.add(prove(field(node, "right"), depth + 1));
        return both;
    }

    Proof member(TSNode node) const {
        if (textOf(field(node, "property"), source_) == "length") return {};
        const TSNode object = field(node, "object");
        const bool table =
            typeOf(object) == "identifier" && isConstantName(textOf(object, source_));
        return table ? Proof{} : kUnknown;
    }

    Proof call(TSNode node, unsigned depth) const {
        const TSNode callee = field(node, "function");
        const bool method = typeOf(callee) == "member_expression";
        const std::string name = text(method ? field(callee, "property") : callee);
        if (returnsNoText(name)) return {};
        if (!method) return local(node, depth);
        const TSNode receiver = field(callee, "object");
        const std::vector<TSNode> arguments = namedChildren(field(node, "arguments"));
        if (keepsContent(name)) {
            Proof total = prove(receiver, depth + 1);
            // Le séparateur de join() et les ajouts de concat() entrent dans le résultat.
            if (name == "join" || name == "concat") {
                for (const TSNode each : arguments) total.add(prove(each, depth + 1));
            }
            return total;
        }
        return listResult(name, receiver, arguments, depth);
    }

    /// Ce que rendent « map », « flatMap » et « Object.entries(TABLE) ».
    Proof listResult(const std::string& name, TSNode receiver,
                     const std::vector<TSNode>& arguments, unsigned depth) const {
        if ((name == "map" || name == "flatMap") && !arguments.empty() &&
            typeOf(arguments.front()) == "arrow_function") {
            return returned(arguments.front(), depth);
        }
        // « Object.entries(TABLE) » : les entrées d'une table écrite dans le code.
        const bool entries = name == "entries" || name == "values" || name == "keys";
        if (entries && text(receiver) == "Object" && arguments.size() == 1) {
            return prove(arguments.front(), depth + 1);
        }
        return kUnknown;
    }

    /// Ce que rend une fonction écrite dans le fichier ; ses paramètres sont jugés chez ses
    /// appelants.
    Proof local(TSNode node, unsigned depth) const {
        const std::string name = text(field(node, "function"));
        for (TSNode scope = ts_node_parent(node); !ts_node_is_null(scope);
             scope = ts_node_parent(scope)) {
            const std::string_view type = typeOf(scope);
            if (type != "statement_block" && type != "program") continue;
            const auto& known = declarations(scope);
            const auto found = known.find(name);
            if (found == known.end()) continue;
            return isFunctionNode(typeOf(found->second)) ? returned(found->second, depth)
                                                         : kUnknown;
        }
        return kUnknown;
    }

    /// Toutes les valeurs que la fonction peut rendre.
    Proof returned(TSNode function, unsigned depth) const {
        const TSNode body = field(function, "body");
        if (typeOf(body) != "statement_block") return prove(body, depth + 1);
        Proof total;
        std::vector<TSNode> pending{body};
        while (!pending.empty()) {
            const TSNode node = pending.back();
            pending.pop_back();
            if (typeOf(node) == "return_statement") {
                const TSNode value = namedChild(node, 0);
                if (!ts_node_is_null(value)) total.add(prove(value, depth + 1));
                continue;
            }
            for (const TSNode child : childrenOf(node)) {
                if (!isFunctionNode(typeOf(child))) pending.push_back(child);
            }
        }
        return total;
    }

    // --- Noms --------------------------------------------------------------------------------

    /// Cherche, de bloc en bloc vers l'extérieur, ce qui donne sa valeur au nom.
    Proof named(TSNode use, unsigned depth) const {
        const std::string name = text(use);
        for (TSNode scope = ts_node_parent(use); !ts_node_is_null(scope);
             scope = ts_node_parent(scope)) {
            const std::string_view type = typeOf(scope);
            Proof proof;
            if (type == "for_in_statement" && binds(field(scope, "left"), name)) {
                return iterated(scope, depth);
            }
            if (isFunctionNode(type) && parameterOf(scope, name, depth, proof)) {
                proof.add(mutations(field(scope, "body"), name, depth));
                return proof;
            }
            if ((type == "statement_block" || type == "program") &&
                declaredIn(scope, name, depth, proof)) {
                proof.add(mutations(scope, name, depth));
                return proof;
            }
        }
        return kUnknown;
    }

    std::set<std::string_view> boundNames(TSNode pattern) const {
        std::set<std::string_view> names;
        walk(pattern, [&](TSNode node) {
            const std::string_view type = typeOf(node);
            if (type == "identifier" || type == "shorthand_property_identifier_pattern") {
                names.insert(textOf(node, source_));
            }
        });
        return names;
    }

    bool binds(TSNode pattern, const std::string& name) const {
        return boundNames(pattern).contains(name);
    }

    /// `for (const [a, b] of [['x', 'y'], ...])` : la variable ne prend que ces textes.
    Proof iterated(TSNode loop, unsigned depth) const {
        const TSNode list = field(loop, "right");
        if (textOf(field(loop, "operator"), source_) == "in") return kUnknown;
        return prove(list, depth + 1);
    }

    using Names = std::unordered_map<std::string_view, std::vector<TSNode>>;

    /// Valeur de la première déclaration de chaque nom du bloc.
    const std::unordered_map<std::string_view, TSNode>& declarations(TSNode block) const {
        const auto [slot, inserted] = declarations_.try_emplace(block.id);
        if (!inserted) return slot->second;
        for (TSNode statement : childrenOf(block)) {
            if (typeOf(statement) == "export_statement") {
                statement = field(statement, "declaration");
            }
            const std::string_view type = typeOf(statement);
            if (type != "lexical_declaration" && type != "variable_declaration") continue;
            for (const TSNode child : namedChildren(statement)) {
                const TSNode target = field(child, "name");
                if (typeOf(target) != "identifier") continue;
                slot->second.try_emplace(textOf(target, source_), field(child, "value"));
            }
        }
        return slot->second;
    }

    bool declaredIn(TSNode block, const std::string& name, unsigned depth, Proof& proof) const {
        const auto& known = declarations(block);
        const auto found = known.find(name);
        if (found == known.end()) return false;
        const TSNode value = found->second;
        proof = ts_node_is_null(value) ? Proof{} : prove(value, depth + 1);
        return true;
    }

    /// Les valeurs ajoutées à chaque nom sous `scope`. Un seul parcours par bloc : un par nom
    /// cherché rendrait l'analyse quadratique sur un gros fichier.
    const Names& additions(TSNode scope) const {
        const auto [slot, inserted] = additions_.try_emplace(scope.id);
        if (!inserted) return slot->second;
        Names& names = slot->second;
        walk(scope, [&](TSNode node) {
            const std::string_view type = typeOf(node);
            if (type == "assignment_expression" || type == "augmented_assignment_expression") {
                TSNode target = field(node, "left");
                while (!ts_node_is_null(field(target, "object"))) target = field(target, "object");
                const TSNode value = field(node, "right");
                for (const std::string_view name : boundNames(target)) names[name].push_back(value);
            }
            if (type != "call_expression") return;
            const TSNode callee = field(node, "function");
            const std::string_view method = textOf(field(callee, "property"), source_);
            if (method != "push" && method != "unshift" && method != "splice") return;
            auto& values = names[textOf(field(callee, "object"), source_)];
            for (const TSNode each : namedChildren(field(node, "arguments"))) {
                values.push_back(each);
            }
        });
        return names;
    }

    /// Ce qui est ajouté au nom après sa déclaration.
    Proof mutations(TSNode scope, const std::string& name, unsigned depth) const {
        Proof total;
        if (ts_node_is_null(scope)) return total;
        const Names& names = additions(scope);
        const auto found = names.find(name);
        if (found == names.end()) return total;
        for (const TSNode value : found->second) total.add(prove(value, depth + 1));
        return total;
    }

    /// Vrai si le nom est un paramètre : la preuve dépend alors des appelants, ou de la liste
    /// que parcourt le rappel.
    bool parameterOf(TSNode function, const std::string& name, unsigned depth,
                     Proof& proof) const {
        std::vector<TSNode> parameters = namedChildren(field(function, "parameters"));
        if (const TSNode single = field(function, "parameter"); !ts_node_is_null(single)) {
            parameters = {single};
        }
        for (unsigned i = 0; i < parameters.size(); ++i) {
            if (!binds(parameters[i], name)) continue;
            proof = isListCallback(function)
                        ? element(function, i, depth)
                        : Proof{false, {{ts_node_start_byte(function), i,
                                         keyOf(parameters[i], name)}}};
            return true;
        }
        return false;
    }

    /// La propriété d'un paramètre déstructuré qui porte ce nom.
    std::string keyOf(TSNode parameter, const std::string& name) const {
        TSNode pattern = parameter;
        if (const TSNode inner = field(pattern, "pattern"); !ts_node_is_null(inner)) {
            pattern = inner;
        }
        if (typeOf(pattern) == "assignment_pattern") pattern = field(pattern, "left");
        if (typeOf(pattern) != "object_pattern") return {};
        for (const TSNode entry : namedChildren(pattern)) {
            if (!binds(entry, name)) continue;
            if (typeOf(entry) == "pair_pattern") return text(field(entry, "key"));
            if (typeOf(entry) == "object_assignment_pattern") return text(field(entry, "left"));
            return text(entry);
        }
        return {};
    }

    bool isListCallback(TSNode function) const {
        const TSNode arguments = ts_node_parent(function);
        if (typeOf(arguments) != "arguments") return false;
        const TSNode callee = field(ts_node_parent(arguments), "function");
        const std::string_view method = textOf(field(callee, "property"), source_);
        return method == "map" || method == "filter" || method == "forEach" || method == "flatMap";
    }

    /// Premier paramètre d'un rappel : un élément de la liste ; le deuxième : sa position.
    Proof element(TSNode function, unsigned position, unsigned depth) const {
        if (position != 0) return {};
        const TSNode call = ts_node_parent(ts_node_parent(function));
        return prove(field(field(call, "function"), "object"), depth + 1);
    }

    std::string_view source_;
    mutable unsigned steps_ = 0;
    // Par identifiant de nœud. std::map : les références restent valables pendant la preuve.
    mutable std::map<const void*, Names> additions_;
    mutable std::map<const void*, std::unordered_map<std::string_view, TSNode>> declarations_;
};

ArgumentProof argumentProof(const Prover& prover, TSNode node, std::string_view source) {
    ArgumentProof result;
    result.whole = prover.proveWhole(node);
    if (typeOf(node) != "object") return result;
    result.object = true;
    for (const TSNode entry : namedChildren(node)) {
        if (typeOf(entry) == "spread_element") {
            // « ...reste » peut fournir n'importe quelle propriété.
            result.object = false;
            result.whole = kUnknown;
            return result;
        }
        const bool pair = typeOf(entry) == "pair";
        const TSNode key = pair ? field(entry, "key") : entry;
        result.properties[std::string(textOf(key, source))] =
            prover.proveWhole(pair ? field(entry, "value") : entry);
    }
    return result;
}

/// Vrai si ce nom est lu sans être appelé : la fonction qu'il désigne peut alors l'être
/// n'importe où.
bool isMention(TSNode node) {
    const TSNode parent = ts_node_parent(node);
    const std::string_view type = typeOf(parent);
    if (type == "call_expression" && ts_node_eq(field(parent, "function"), node)) return false;
    if (type == "variable_declarator" || type == "function_declaration") {
        return !ts_node_eq(field(parent, "name"), node);
    }
    return type != "import_specifier" && type != "import_clause" && type != "export_specifier" &&
           type != "namespace_import";
}

}  // namespace

Proofs proveQueries(TSNode root, std::string_view source, const std::vector<TSNode>& queries) {
    Proofs proofs;
    const Prover prover(source);
    for (const TSNode query : queries) {
        const TSPoint start = ts_node_start_point(query);
        proofs.queries.push_back({start.row + 1, start.column + 1, prover.proveWhole(query)});
    }
    walk(root, [&](TSNode node) {
        const std::string_view type = typeOf(node);
        if (type == "identifier" || type == "shorthand_property_identifier") {
            if (isMention(node)) proofs.mentions.emplace_back(textOf(node, source));
            return;
        }
        if (type != "call_expression") return;
        const TSNode callee = field(node, "function");
        CallProof call;
        if (typeOf(callee) == "identifier") {
            call.name = textOf(callee, source);
        } else {
            call.object = textOf(field(callee, "object"), source);
            call.name = textOf(field(callee, "property"), source);
        }
        for (const TSNode each : namedChildren(field(node, "arguments"))) {
            call.arguments.push_back(argumentProof(prover, each, source));
        }
        proofs.calls.push_back(std::move(call));
    });
    return proofs;
}

}  // namespace dragon_eyes::web
