#include "generic/checks.hpp"

#include <algorithm>
#include <cctype>

#include "web/syntax.hpp"

namespace dragon_eyes::generic {

using web::childrenOf;
using web::excerpt;
using web::field;
using web::namedChild;
using web::textOf;
using web::typeOf;

namespace {

/// Vrai si quelque chose sous `root` satisfait `wanted`.
template <typename Test>
bool contains(TSNode root, const Test& wanted) {
    std::vector<TSNode> pending{root};
    while (!pending.empty()) {
        const TSNode node = pending.back();
        pending.pop_back();
        if (wanted(node)) return true;
        for (const TSNode child : childrenOf(node)) pending.push_back(child);
    }
    return false;
}

bool isConstantName(std::string_view name) {
    return name.size() > 1 && std::ranges::all_of(name, [](char c) {
        return std::isupper(static_cast<unsigned char>(c)) != 0 ||
               std::isdigit(static_cast<unsigned char>(c)) != 0 || c == '_';
    });
}

/// Une valeur que le programme ne connaît qu'à l'exécution.
bool hasVariable(TSNode value, std::string_view source) {
    return contains(value, [&](TSNode node) {
        return typeOf(node) == "identifier" && !isConstantName(textOf(node, source));
    });
}

/// Texte assemblé : interpolation, concaténation ou appel de formatage, avec une variable.
bool isBuilt(TSNode value, const Language& language, std::string_view source) {
    const std::string_view type = typeOf(value);
    if (type == language.concatenation) return hasVariable(value, source);
    if (type == language.callNode) {
        const TSNode callee = field(value, language.callee);
        return textOf(field(callee, language.memberName), source) == language.format &&
               hasVariable(field(value, language.arguments), source);
    }
    return contains(value, [&](TSNode node) {
        return typeOf(node) == language.interpolation && hasVariable(node, source);
    });
}

bool asksShell(TSNode arguments, const Language& language, std::string_view source) {
    return std::ranges::any_of(childrenOf(arguments), [&](TSNode argument) {
        return textOf(argument, source) == language.shellArgument;
    });
}

void checkCall(TSNode node, const Language& language, std::string_view source,
               std::vector<Finding>& found) {
    const TSNode callee = field(node, language.callee);
    const TSNode arguments = field(node, language.arguments);
    const TSNode first = namedChild(arguments, 0);
    if (ts_node_is_null(first)) return;
    const std::string_view name = textOf(callee, source);
    const std::string_view method = textOf(field(callee, language.memberName), source);
    const bool variable = hasVariable(first, source);
    const bool shell = language.shell.contains(name) ||
                       (!language.shellPrefix.empty() && name.starts_with(language.shellPrefix) &&
                        asksShell(arguments, language, source));
    if (language.dynamicCode.contains(name) && variable) {
        found.push_back({FactKind::DynamicCode, excerpt(node, source)});
    } else if (shell && variable) {
        found.push_back({FactKind::ShellCommand, excerpt(first, source)});
    } else if (language.query.contains(method) && isBuilt(first, language, source)) {
        found.push_back({FactKind::ConcatenatedQuery, excerpt(first, source)});
    }
}

/// Un bloc qui ne fait rien, sans commentaire pour dire pourquoi.
bool swallows(TSNode clause, const Language& language) {
    const std::vector<TSNode> parts = childrenOf(clause);
    if (parts.empty()) return false;
    const bool explained = contains(
        clause, [&](TSNode node) { return language.comments.contains(typeOf(node)); });
    const std::vector<TSNode> statements = childrenOf(parts.back());
    return !explained && !statements.empty() &&
           std::ranges::all_of(statements, [&](TSNode statement) {
               return language.noop.contains(typeOf(statement));
           });
}

}  // namespace

std::vector<Finding> inspect(TSNode node, const Language& language, std::string_view source) {
    std::vector<Finding> found;
    const std::string_view type = typeOf(node);
    if (type == language.callNode) checkCall(node, language, source, found);
    if (type == language.catchClause && swallows(node, language)) {
        found.push_back({FactKind::EmptyCatch, {}});
    }
    return found;
}

}  // namespace dragon_eyes::generic
