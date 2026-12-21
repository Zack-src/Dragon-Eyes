#include "web/habits.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <set>

#include "web/syntax.hpp"

namespace dragon_eyes::web {

namespace {

/// Ne sont tenues pour indépendantes que les lectures, reconnues à leur nom. Une écriture peut
/// devoir suivre la précédente, et « reader.read() » avance dans un flux.
bool isIndependentRead(TSNode call, std::string_view source) {
    const TSNode callee = field(call, "function");
    const bool member = typeOf(callee) == "member_expression";
    const std::string_view name = textOf(member ? field(callee, "property") : callee, source);
    TSNode root = callee;
    while (!ts_node_is_null(field(root, "object"))) root = field(root, "object");
    const std::string_view receiver = member ? textOf(root, source) : std::string_view{};
    // Une connexion, une transaction ou une page de navigateur ne traite qu'un appel à la fois.
    static const std::set<std::string_view> serial{"tx",   "trx",        "client",      "conn",
                                                   "page", "connection", "transaction", "session"};
    if (serial.contains(receiver)) return false;
    if (name == "get") return receiver == "api" || receiver == "axios" || receiver == "http";
    if (name == "fetch") {
        return textOf(field(call, "arguments"), source).find("method") == std::string_view::npos;
    }
    if (name == "stat" || name == "lstat" || name == "readFile" || name == "readdir") return true;
    static constexpr std::array<std::string_view, 5> verbs{"get", "fetch", "load", "find", "count"};
    return std::ranges::any_of(verbs, [&](std::string_view verb) {
        return name.size() > verb.size() && name.starts_with(verb) &&
               std::isupper(static_cast<unsigned char>(name[verb.size()])) != 0;
    });
}

bool mentions(TSNode node, const std::set<std::string_view>& names, std::string_view source) {
    bool found = false;
    walk(node, [&](TSNode inner) {
        const std::string_view type = typeOf(inner);
        if (type != "identifier" && type != "shorthand_property_identifier") return;
        found = found || names.contains(textOf(inner, source));
    });
    return found;
}

/// Ni appel, ni attente, ni écriture : rien qui lie un tour au suivant.
bool isPlain(TSNode node) {
    bool plain = true;
    walk(node, [&](TSNode inner) {
        const std::string_view type = typeOf(inner);
        plain = plain && type != "call_expression" && type != "await_expression" &&
                type != "assignment_expression" && type != "update_expression";
    });
    return plain;
}

/// Ce que fait un tour de boucle : une attente, puis au plus le rangement de son résultat.
class Turn {
public:
    explicit Turn(std::string_view source) : source_(source) {}

    /// Faux dès qu'une instruction pourrait lier un tour au suivant.
    bool read(TSNode statement) {
        const std::string_view type = typeOf(statement);
        if (type == "lexical_declaration") {
            return ts_node_named_child_count(statement) == 1 &&
                   await(field(namedChild(statement, 0), "value"));
        }
        if (type != "expression_statement") return false;
        const TSNode expression = namedChild(statement, 0);
        if (typeOf(expression) == "await_expression") return await(expression);
        if (typeOf(expression) == "assignment_expression") {
            const TSNode left = field(expression, "left");
            return typeOf(left) == "subscript_expression" &&
                   store(field(left, "object"), field(expression, "right"), field(left, "index"));
        }
        const TSNode callee = field(expression, "function");
        const std::string_view method = textOf(field(callee, "property"), source_);
        if (method != "push" && method != "set") return false;
        const TSNode arguments = field(expression, "arguments");
        if (ts_node_named_child_count(arguments) == 1) {
            return store(field(callee, "object"), namedChild(arguments, 0), TSNode{});
        }
        return store(field(callee, "object"), namedChild(arguments, 1), namedChild(arguments, 0));
    }

    TSNode call() const { return call_; }

    /// L'appel ne doit pas lire ce que les tours précédents ont rangé.
    bool isFed() const { return mentions(call_, accumulators_, source_); }

private:
    bool await(TSNode expression) {
        if (!ts_node_is_null(call_) || typeOf(expression) != "await_expression") return false;
        const TSNode call = namedChild(expression, 0);
        if (typeOf(call) != "call_expression" || !isIndependentRead(call, source_)) return false;
        call_ = call;
        return isPlain(field(call, "arguments"));
    }

    bool store(TSNode target, TSNode value, TSNode key) {
        if (typeOf(target) != "identifier") return false;
        accumulators_.insert(textOf(target, source_));
        if (!ts_node_is_null(key) && !isPlain(key)) return false;
        if (typeOf(value) == "await_expression") return await(value);
        return !ts_node_is_null(value) && isPlain(value);
    }

    std::string_view source_;
    TSNode call_{};
    std::set<std::string_view> accumulators_;
};

/// Un commentaire dit souvent pourquoi l'ordre importe ; « for await » suit un flux.
bool isDeliberate(TSNode loop) {
    bool deliberate = false;
    for (const TSNode child : childrenOf(loop)) {
        deliberate = deliberate || typeOf(child) == "await";
    }
    walk(loop, [&](TSNode node) { deliberate = deliberate || typeOf(node) == "comment"; });
    const TSNode before = ts_node_prev_sibling(loop);
    return deliberate || (typeOf(before) == "comment" && endLineOf(before) + 1 >= lineOf(loop));
}

}  // namespace

std::vector<ReactFinding> inspectSequentialAwait(TSNode loop, std::string_view source) {
    std::vector<ReactFinding> found;
    if (typeOf(loop) != "for_in_statement" || textOf(field(loop, "operator"), source) != "of" ||
        isDeliberate(loop)) {
        return found;
    }
    Turn turn(source);
    const TSNode body = field(loop, "body");
    if (typeOf(body) != "statement_block") {
        if (!turn.read(body)) return found;
    } else {
        for (const TSNode statement : childrenOf(body)) {
            if (ts_node_is_named(statement) && !turn.read(statement)) return found;
        }
    }
    const TSNode call = turn.call();
    if (ts_node_is_null(call) || turn.isFed()) return found;
    // Sans rapport avec l'élément du tour, c'est une attente répétée et non un lot.
    std::set<std::string_view> element;
    walk(field(loop, "left"), [&](TSNode node) {
        const std::string_view type = typeOf(node);
        if (type == "identifier" || type == "shorthand_property_identifier_pattern") {
            element.insert(textOf(node, source));
        }
    });
    if (mentions(call, element, source)) {
        found.push_back(
            {FactKind::SequentialAwait, call, excerpt(field(call, "function"), source)});
    }
    return found;
}

}  // namespace dragon_eyes::web
