#include "parser/move_tracker.hpp"

#include <algorithm>
#include <array>

#include "parser/expressions.hpp"

namespace dragon_eyes {

namespace {

bool isTransparent(CXCursor expression) {
    return expression.kind == CXCursor_UnexposedExpr || expression.kind == CXCursor_ParenExpr;
}

/// Types dont le déplacement vide la source. Pour les autres, déplacer revient à copier.
bool isEmptiedByMove(CXType type) {
    const CXType object = clang_getCanonicalType(clang_getNonReferenceType(type));
    if (object.kind != CXType_Record || clang_isConstQualifiedType(object) != 0 ||
        clang_isPODType(object) != 0) {
        return false;
    }
    const std::string name = plainTypeName(object);
    return std::ranges::none_of(
        std::array{"std::basic_string_view<", "std::span<", "std::chrono::"},
        [&](const char* prefix) { return name.starts_with(prefix); });
}

bool isSmartPointer(CXType type) {
    const std::string name = plainTypeName(clang_getNonReferenceType(type));
    return std::ranges::any_of(std::array{"std::unique_ptr<", "std::shared_ptr<", "std::weak_ptr<"},
                               [&](const char* prefix) { return name.starts_with(prefix); });
}

bool isStdMove(CXCursor call) {
    if (call.kind != CXCursor_CallExpr || simpleName(call) != "move") return false;
    const CXCursor callee = clang_getCursorReferenced(call);
    return clang_Cursor_isNull(callee) == 0 && argumentsOf(call).size() == 1 &&
           qualifiedName(templateOrSelf(callee)) == "std::move";
}

/// Méthodes non constantes qui lisent pourtant le contenu.
bool isAccessor(const std::string& name) {
    static const NameSet accessors{"begin",     "end",        "rbegin",    "rend", "data",
                                   "front",     "back",       "at",        "top",  "value",
                                   "operator*", "operator->", "operator[]"};
    return accessors.contains(name);
}

/// Blocs exécutés à un moment qu'on ne connaît pas : plus tard, ou après une exception.
bool isIsolated(CXCursor parent) {
    return parent.kind == CXCursor_LambdaExpr || parent.kind == CXCursor_CXXCatchStmt;
}

}  // namespace

void MoveTracker::declare(CXCursor variable) {
    const CXType type = clang_getCursorType(variable);
    if (!isEmptiedByMove(type)) return;
    variables_[keyOf(variable)] = {state_.loopDepth, isSmartPointer(type), false};
}

void MoveTracker::report(CXCursor use, DeclKey key) {
    const auto move = moved_.find(key);
    const unsigned line = state_.context.locate(move->second.where).line;
    moved_.erase(move);
    // Un seul signalement par déplacement, même si plusieurs branches le relisent.
    if (!reported_.emplace(key, line).second) return;
    state_.addFact(FactKind::UseAfterMove, use,
                   "« " + spelling(use) + " », déplacé ligne " + std::to_string(line));
}

void MoveTracker::reference(CXCursor use, CXCursor variable, const std::vector<CXCursor>& ancestors,
                            bool mutated) {
    const DeclKey key = keyOf(variable);
    const auto known = variables_.find(key);
    if (known == variables_.end()) return;
    const auto parent =
        std::ranges::find_if_not(ancestors.rbegin(), ancestors.rend(), isTransparent);
    if (parent == ancestors.rend()) return;

    if (isStdMove(*parent)) {
        if (moved_.contains(key)) report(use, key);
        recordMove(use, key, {ancestors.begin(), std::prev(parent.base())});
        return;
    }
    const bool isAccess =
        parent->kind == CXCursor_CallExpr || parent->kind == CXCursor_MemberRefExpr;
    if (mutated && !(isAccess && isAccessor(spelling(*parent)))) {
        moved_.erase(key);
        if (state_.loopDepth > known->second.loopDepth) known->second.refilledInLoop = true;
    } else if (moved_.contains(key)) {
        if (isRead(known->second, *parent)) {
            report(use, key);
        } else if (known->second.isSmartPointer) {
            moved_.erase(key);  // `if (p)` : le programme tient compte du cas nul.
        }
    }
}

bool MoveTracker::isRead(const Variable& variable, CXCursor parent) const {
    // Un pointeur intelligent déplacé vaut nullptr : seul le déréférencer est une erreur.
    if (variable.isSmartPointer) {
        const std::string name = parent.kind == CXCursor_CallExpr ? spelling(parent) : "";
        return name == "operator->" || name == "operator*" || name == "operator[]";
    }
    // Base(std::move(other)), champ_(std::move(other.champ_)) : seule la base a été déplacée.
    const FunctionInfo& function = state_.function;
    const bool isField = parent.kind == CXCursor_MemberRefExpr &&
                         clang_getCursorReferenced(parent).kind == CXCursor_FieldDecl;
    return !isField || !(function.isConstructor || function.name == "operator=");
}

/// `ancestors` s'arrête avant l'appel à std::move().
void MoveTracker::recordMove(CXCursor use, DeclKey key, const std::vector<CXCursor>& ancestors) {
    const auto user = std::ranges::find_if_not(ancestors.rbegin(), ancestors.rend(), isTransparent);
    if (user == ancestors.rend() || user->kind == CXCursor_CompoundStmt) return;
    // try_emplace() ne déplace rien si la clé existe déjà.
    if (user->kind == CXCursor_CallExpr && spelling(*user) == "try_emplace") return;
    // `auto&& nom = std::move(x)` ne fait que nommer x autrement.
    const CXTypeKind kind = clang_getCursorType(*user).kind;
    const bool isAlias = user->kind == CXCursor_VarDecl &&
                         (kind == CXType_RValueReference || kind == CXType_LValueReference);
    if (!isAlias) pending_.insert_or_assign(key, Move{use, false});
}

void MoveTracker::endCall(CXCursor call, const std::string& name) {
    if (name != "operator=" || (pending_.empty() && moved_.empty())) return;
    const auto operands = argumentsOf(call);
    if (operands.empty()) return;
    const CXCursor target = strip(operands.front());
    if (target.kind != CXCursor_DeclRefExpr) return;
    const DeclKey key = keyOf(clang_getCursorReferenced(target));
    pending_.erase(key);
    moved_.erase(key);
}

void MoveTracker::endStatement() {
    for (const auto& [key, move] : pending_) moved_.insert_or_assign(key, move);
    pending_.clear();
}

// --- Blocs --------------------------------------------------------------------------

MoveTracker::Saved MoveTracker::enterBlock(CXCursor parent) {
    if (isIsolated(parent)) return {std::exchange(moved_, {}), std::exchange(pending_, {})};
    endStatement();
    if (parent.kind == CXCursor_SwitchStmt) switches_.push_back(moved_);
    return {moved_, {}};
}

void MoveTracker::leaveBlock(CXCursor parent, Saved before, bool leaves) {
    endStatement();
    const bool isSwitch = parent.kind == CXCursor_SwitchStmt;
    if (isSwitch) switches_.pop_back();
    if (isSwitch || leaves || isIsolated(parent)) {
        moved_ = std::move(before.moved);
        pending_ = std::move(before.pending);
        return;
    }
    if (parent.kind != CXCursor_IfStmt) return;
    for (auto& [key, move] : moved_) move.conditional |= !before.moved.contains(key);
}

MoveTracker::Moved MoveTracker::nextBranch(const Moved& before) {
    return std::exchange(moved_, before);
}

void MoveTracker::joinBranches(const Moved& before, const Moved& first) {
    // Déplacé avant le if, et rempli de nouveau dans la première branche.
    std::erase_if(moved_, [&](const auto& entry) {
        return before.contains(entry.first) && !first.contains(entry.first);
    });
    for (const auto& [key, move] : first) {
        if (!before.contains(key)) moved_.try_emplace(key, move);
    }
}

void MoveTracker::startCase() {
    if (switches_.empty()) return;
    pending_.clear();
    moved_ = switches_.back();
}

void MoveTracker::endLoop(const Moved& before) {
    for (const auto& [key, move] : moved_) {
        const bool isOuter = variables_.at(key).loopDepth < state_.loopDepth;
        if (isOuter && !move.conditional && !before.contains(key)) {
            loopMoves_.emplace_back(key, move.where);
        }
    }
}

void MoveTracker::finish() {
    for (const auto& [key, where] : loopMoves_) {
        if (variables_.at(key).refilledInLoop) continue;
        state_.addFact(FactKind::UseAfterMove, where,
                       "« " + spelling(where) + " », vide à partir du deuxième tour de boucle");
    }
}

}  // namespace dragon_eyes
