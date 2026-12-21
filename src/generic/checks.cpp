#include "generic/checks.hpp"

#include <algorithm>
#include <cctype>

#include "web/syntax.hpp"

namespace dragon_eyes::generic {

using web::childrenOf;
using web::excerpt;
using web::field;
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
               std::isdigit(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '$';
    });
}

/// Une valeur que le programme ne connaît qu'à l'exécution.
bool hasVariable(TSNode value, const Language& language, std::string_view source) {
    return contains(value, [&](TSNode node) {
        return language.variables.contains(typeOf(node)) && !isConstantName(textOf(node, source));
    });
}

std::vector<TSNode> argumentsOf(const CallSite& call) {
    std::vector<TSNode> arguments;
    for (const TSNode child : childrenOf(call.arguments)) {
        if (ts_node_is_named(child)) arguments.push_back(child);
    }
    return arguments;
}

/// Texte assemblé : interpolation, concaténation ou appel de formatage, avec une variable.
bool isBuilt(TSNode value, const Language& language, std::string_view source) {
    return contains(value, [&](TSNode node) {
        const std::string_view type = typeOf(node);
        if (language.interpolation.contains(type)) {
            // PHP : la variable est elle-même le morceau inséré, dans la chaîne.
            const bool inside = !language.variables.contains(type) ||
                                language.strings.contains(typeOf(ts_node_parent(node)));
            return inside && hasVariable(node, language, source);
        }
        if (type == language.concatenation) return hasVariable(node, language, source);
        CallSite call;
        return asCall(node, language, source, call) && language.formats.contains(call.name) &&
               hasVariable(call.arguments, language, source);
    });
}

/// Le texte fixe d'une requête : sans lui, « exec(a + b) » serait pris pour du SQL.
bool mentionsSql(TSNode value, const Language& language, std::string_view source) {
    return contains(value, [&](TSNode node) {
        if (!language.strings.contains(typeOf(node))) return false;
        std::string text(textOf(node, source));
        std::ranges::transform(text, text.begin(), [](char c) {
            return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        });
        return std::ranges::any_of(
            std::initializer_list<const char*>{"SELECT ", "INSERT ", "UPDATE ", "DELETE ",
                                               " FROM ", " WHERE "},
            [&](const char* word) { return text.find(word) != std::string::npos; });
    });
}

bool runsShell(const CallSite& call, const std::string& full, const Language& language,
               std::string_view source) {
    if (language.shell.contains(full)) return true;
    if (language.shellPrefix.empty() || !full.starts_with(language.shellPrefix)) return false;
    return std::ranges::any_of(argumentsOf(call), [&](TSNode argument) {
        return textOf(argument, source) == language.shellArgument;
    });
}

void checkCall(const CallSite& call, TSNode node, const Language& language,
               std::string_view source, std::vector<Finding>& found) {
    const std::vector<TSNode> arguments = argumentsOf(call);
    if (arguments.empty()) return;
    const std::string full = call.object.empty() ? call.name : call.object + "." + call.name;
    const bool variable = hasVariable(arguments.front(), language, source);
    if (language.dynamicCode.contains(full) && variable) {
        found.push_back({FactKind::DynamicCode, excerpt(node, source)});
    } else if (variable && runsShell(call, full, language, source)) {
        found.push_back({FactKind::ShellCommand, excerpt(arguments.front(), source)});
    } else if (language.query.contains(call.name)) {
        // La requête n'est pas toujours le premier argument : un contexte peut la précéder.
        for (const TSNode argument : arguments) {
            if (!isBuilt(argument, language, source) ||
                !mentionsSql(argument, language, source)) {
                continue;
            }
            found.push_back({FactKind::ConcatenatedQuery, excerpt(argument, source)});
            return;
        }
    }
}

/// Un bloc qui ne fait rien, sans commentaire pour dire pourquoi.
bool swallows(TSNode clause, const Language& language) {
    const std::vector<TSNode> parts = childrenOf(clause);
    if (parts.empty()) return false;
    const bool explained = contains(
        clause, [&](TSNode node) { return language.comments.contains(typeOf(node)); });
    const TSNode body = parts.back();
    return !explained && ts_node_is_named(body) &&
           std::ranges::all_of(childrenOf(body), [&](TSNode statement) {
               return !ts_node_is_named(statement) || language.noop.contains(typeOf(statement));
           });
}

}  // namespace

bool asCall(TSNode node, const Language& language, std::string_view source, CallSite& call) {
    const auto form = std::ranges::find(language.calls, typeOf(node), &CallForm::node);
    if (form == language.calls.end()) return false;
    if (!form->callee.empty()) {
        const TSNode callee = field(node, form->callee);
        const std::string_view type = typeOf(callee);
        const auto member = std::ranges::find(language.members, type, &MemberForm::node);
        if (member == language.members.end()) {
            call.name = textOf(callee, source);
        } else {
            call.object = textOf(field(callee, member->object), source);
            call.name = textOf(field(callee, member->name), source);
        }
    } else {
        call.object = textOf(field(node, form->object), source);
        call.name = textOf(field(node, form->name), source);
    }
    if (!form->arguments.empty()) {
        call.arguments = field(node, form->arguments);
    } else {
        // Sans champ pour eux (macros de Rust), les arguments sont le dernier enfant.
        const std::vector<TSNode> parts = childrenOf(node);
        if (!parts.empty()) call.arguments = parts.back();
    }
    return true;
}

std::vector<Finding> inspect(TSNode node, const Language& language, std::string_view source) {
    std::vector<Finding> found;
    CallSite call;
    if (asCall(node, language, source, call)) checkCall(call, node, language, source, found);
    if (!language.catchClause.empty() && typeOf(node) == language.catchClause &&
        swallows(node, language)) {
        found.push_back({FactKind::EmptyCatch, {}});
    }
    return found;
}

}  // namespace dragon_eyes::generic
