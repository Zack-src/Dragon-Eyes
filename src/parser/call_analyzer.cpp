#include "parser/call_analyzer.hpp"

#include <algorithm>
#include <optional>

#include "parser/expressions.hpp"

namespace dragon_eyes {

namespace {

bool hasUnboundedString(std::string_view format) {
    for (std::size_t i = 0; i + 1 < format.size(); ++i) {
        if (format[i] != '%') continue;
        ++i;
        if (format[i] == 'l' && i + 1 < format.size()) ++i;
        if (format[i] == 's' || format[i] == '[') return true;
    }
    return false;
}

/// Appels implicites de la bibliothèque standard, sans intérêt pour le lecteur.
bool isNoise(CXCursor target, const std::string& name) {
    return target.kind == CXCursor_Constructor || target.kind == CXCursor_Destructor ||
           target.kind == CXCursor_ConversionFunction || name.starts_with("operator");
}

/// `f()` ou `this->f()` depuis une méthode : même objet.
bool isOnSelf(CXCursor call) {
    const auto children = childrenOf(call);
    if (children.empty() || children[0].kind != CXCursor_MemberRefExpr) return false;
    const auto object = childrenOf(children[0]);
    return object.empty() || object[0].kind == CXCursor_CXXThisExpr ||
           object[0].kind == CXCursor_TypeRef;
}

struct Lookup {
    CXCursor container;
    CXCursor key;
};

/// `m[k]`, ou `m.f(k)` pour une méthode à un argument.
std::optional<Lookup> lookupOf(CXCursor call, const std::string& name) {
    const auto arguments = argumentsOf(call);
    if (name == "operator[]") {
        if (arguments.size() != 2) return std::nullopt;
        return Lookup{arguments[0], arguments[1]};
    }
    const auto children = childrenOf(call);
    const bool isMethod = !children.empty() && children[0].kind == CXCursor_MemberRefExpr;
    if (!isMethod || arguments.size() != 1) return std::nullopt;
    const auto object = childrenOf(children[0]);
    if (object.empty()) return std::nullopt;
    return Lookup{object.front(), arguments[0]};
}

}  // namespace

void CallAnalyzer::check(CXCursor call, const std::string& name, bool discarded) {
    record(call, name, discarded);
    if (state_.inForCondition && (name == "strlen" || name == "wcslen")) {
        state_.addFact(FactKind::CostlyLoopCondition, call,
                       std::string(state_.context.source().text(call)));
    }
    checkScanf(call, name);
    if (state_.loopDepth > 0 && name == "operator=") checkAppend(call);
    if (name == "operator[]") indexes_.checkOperator(call);
    checkLookup(call, name);
    taint_.checkCall(call, name);
    threads_.checkCall(call, name);
}

void CallAnalyzer::record(CXCursor call, const std::string& name, bool discarded) {
    Call entry;
    entry.location = state_.context.locate(call);
    entry.loopDepth = state_.loopDepth;
    entry.external = true;
    entry.calleeName = name;
    entry.thread = threads_.context();
    entry.held = threads_.held();
    entry.onSelf = isOnSelf(call);
    entry.discarded = discarded;
    const CXCursor callee = clang_getCursorReferenced(call);
    if (clang_Cursor_isNull(callee) != 0 || !isFunctionKind(callee.kind)) {
        // Appel dépendant d'un template ou via un pointeur : seul le nom est connu, et il peut
        // coïncider avec celui d'une fonction système.
        entry.discarded = false;
        if (!name.empty()) state_.function.calls.push_back(std::move(entry));
        return;
    }
    const CXCursor target = templateOrSelf(callee);
    entry.external = !state_.context.inProject(target);
    if (entry.external && isNoise(target, name)) return;
    if (!entry.external) entry.calleeId = usr(target);
    const std::string qualified = qualifiedName(target);
    if (!qualified.starts_with("__builtin_")) entry.calleeName = qualified;
    state_.function.calls.push_back(std::move(entry));
}

void CallAnalyzer::checkScanf(CXCursor call, const std::string& name) {
    const bool readsStdin = name == "scanf";
    if (!readsStdin && name != "fscanf" && name != "sscanf") return;
    const std::size_t format = readsStdin ? 0 : 1;
    const auto arguments = argumentsOf(call);
    if (arguments.size() > format &&
        hasUnboundedString(state_.context.source().text(arguments[format]))) {
        state_.addFact(FactKind::UnboundedScanf, call, name);
    }
}

/// s = s + x : chaque tour recopie toute la chaîne.
void CallAnalyzer::checkAppend(CXCursor call) {
    const auto operands = argumentsOf(call);
    if (operands.size() != 2) return;
    const CXType type = clang_getCursorType(operands[0]);
    if (!plainTypeName(type).starts_with("std::basic_string<")) return;
    const std::string target(state_.context.source().text(operands[0]));
    const std::string_view value = state_.context.source().text(operands[1]);
    if (!target.empty() && value.starts_with(target + " +")) {
        state_.addFact(FactKind::StringAppendInLoop, call, target);
    }
}

void CallAnalyzer::checkLookup(CXCursor call, const std::string& name) {
    static const NameSet queries{"count", "find", "contains"};
    const bool isQuery = queries.contains(name);
    if (!isQuery && name != "operator[]" && name != "at") return;
    const auto lookup = lookupOf(call, name);
    if (!lookup || !isMapType(clang_getCursorType(strip(lookup->container)))) return;

    const std::string container(state_.context.source().text(lookup->container));
    const std::string key(state_.context.source().text(lookup->key));
    if (key.empty()) return;
    const std::string identity = container + '\x1f' + key;
    if (isQuery) {
        lookups_.insert(identity);
    } else if (lookups_.erase(identity) > 0) {
        state_.addFact(FactKind::DoubleLookup, call, container + "[" + key + "]");
    }
}

void IndexChecker::checkArray(CXCursor subscript) {
    const auto outer = childrenOf(subscript);
    if (outer.size() != 2) return;
    const CXCursor base = strip(outer[0]);
    if (base.kind == CXCursor_ArraySubscriptExpr) {
        const auto inner = childrenOf(base);
        if (inner.size() == 2) checkOrder(inner[0], inner[1], outer[1]);
    }
    taint_.checkIndex(subscript, outer[1]);
}

void IndexChecker::checkOperator(CXCursor call) {
    const auto outer = argumentsOf(call);
    if (outer.size() != 2) return;
    // Conteneurs imbriqués : grid[y][x] est un operator[] sur un operator[].
    const CXCursor base = strip(outer[0]);
    if (base.kind == CXCursor_CallExpr && spelling(base) == "operator[]") {
        const auto inner = argumentsOf(base);
        if (inner.size() == 2) checkOrder(inner[0], inner[1], outer[1]);
    }
    // Une clé de dictionnaire ne peut pas sortir des bornes.
    const CXTypeKind kind = clang_getCanonicalType(clang_getCursorType(strip(outer[1]))).kind;
    const bool isInteger = kind >= CXType_Char_U && kind <= CXType_Int128;
    if (isInteger && !isMapType(clang_getCursorType(outer[0]))) taint_.checkIndex(call, outer[1]);
}

void IndexChecker::checkOrder(CXCursor array, CXCursor innerIndex, CXCursor outerIndex) {
    const auto& variables = state_.loopVariables;
    if (variables.size() < 2 || !refersTo(innerIndex, variables.back())) return;
    const bool outerLoopVaries =
        std::any_of(variables.begin(), variables.end() - 1,
                    [&](DeclKey variable) { return refersTo(outerIndex, variable); });
    const std::string name(state_.context.source().text(array));
    if (outerLoopVaries && reported_.insert(name).second) {
        state_.addFact(FactKind::ColumnMajorAccess, array, name);
    }
}

}  // namespace dragon_eyes
