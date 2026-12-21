#include "parser/growth_tracker.hpp"

#include <cctype>
#include <optional>

#include "parser/expressions.hpp"

namespace dragon_eyes {

void GrowthTracker::declare(CXCursor variable) {
    const CXType type = clang_getCursorType(variable);
    const bool isObject = clang_getCanonicalType(type).kind == CXType_Record;
    if (!isObject || !plainTypeName(type).starts_with("std::vector<")) return;
    // Avec un initialiseur, le vecteur peut déjà avoir sa taille.
    if (!state_.context.source().text(variable).ends_with(spelling(variable))) return;
    empty_[keyOf(variable)] = state_.loopDepth;
}

void GrowthTracker::checkCall(CXCursor call, const std::string& name) {
    static const NameSet resizing{"reserve", "resize",   "assign", "insert",
                                  "swap",    "pop_back", "clear",  "operator="};
    const bool appends = name == "push_back" || name == "emplace_back";
    if (empty_.empty() || (!appends && !resizing.contains(name))) return;

    std::optional<CXCursor> target = receiverOf(call);
    if (name == "operator=") {
        const auto operands = argumentsOf(call);
        if (!operands.empty()) target = operands.front();
    }
    if (!target) return;
    const CXCursor object = strip(*target);
    if (object.kind != CXCursor_DeclRefExpr) return;
    const auto vector = empty_.find(keyOf(clang_getCursorReferenced(object)));
    if (vector == empty_.end()) return;
    if (appends) {
        // Un seul niveau de boucle, parcouru en entier : le nombre d'ajouts est connu.
        if (!state_.steadyLoop || state_.loopDepth != vector->second + 1) return;
        state_.addFact(FactKind::MissingReserve, call, spelling(object));
    }
    empty_.erase(vector);
}

bool isCountedCondition(CXCursor condition, DeclKey variable, const SourceText& source) {
    condition = strip(condition);
    if (condition.kind != CXCursor_BinaryOperator) return false;
    const auto op = clang_getCursorBinaryOperatorKind(condition);
    if (op != CXBinaryOperator_LT && op != CXBinaryOperator_LE) return false;
    const auto operands = childrenOf(condition);
    if (operands.size() != 2 || !refersTo(operands[0], variable)) return false;
    // Pour moins de dix éléments, réserver n'apporterait rien.
    const std::string_view limit = source.text(operands[1]);
    const bool isDigit = limit.size() == 1 && std::isdigit(static_cast<unsigned char>(limit[0]));
    return !isDigit;
}

}  // namespace dragon_eyes
