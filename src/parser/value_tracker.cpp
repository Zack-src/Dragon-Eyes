#include "parser/value_tracker.hpp"

#include "parser/expressions.hpp"

namespace dragon_eyes {

namespace {

const NameSet kAllocators{"malloc", "calloc", "strdup", "_strdup", "fopen", "wcsdup"};

/// Nom de l'allocateur utilisé, vide si l'expression n'alloue rien.
std::string allocatorOf(CXCursor value, const TuContext& context) {
    value = strip(value);
    while (value.kind == CXCursor_CStyleCastExpr || value.kind == CXCursor_CXXStaticCastExpr) {
        value = strip(childrenOf(value).back());
    }
    if (value.kind == CXCursor_CXXNewExpr) {
        const std::string_view text = context.source().text(value);
        const bool placement =
            text.starts_with("new (") || text.starts_with("new(") || text.starts_with("::new");
        return placement ? "" : "new";
    }
    const std::string name = value.kind == CXCursor_CallExpr ? simpleName(value) : "";
    return kAllocators.contains(name) ? name : "";
}

}  // namespace

void ValueTracker::addAllocation(CXCursor variable) {
    if (clang_getCanonicalType(clang_getCursorType(variable)).kind != CXType_Pointer) return;
    const auto children = childrenOf(variable);
    if (children.empty()) return;
    const std::string allocator = allocatorOf(children.back(), state_.context);
    if (allocator.empty()) return;
    allocations_[keyOf(variable)] = {state_.makeFact(FactKind::LeakedAllocation, variable,
                                                     spelling(variable) + " (" + allocator + ")"),
                                     false};
}

void ValueTracker::use(DeclKey variable, const Usage& usage) {
    if (usage.mutated) mutated_.insert(variable);
    const auto allocation = allocations_.find(variable);
    if (allocation != allocations_.end() && (usage.freed || usage.escaped)) {
        allocation->second.handled = true;
    }
}

void ValueTracker::finish() {
    auto& facts = state_.function.facts;
    for (auto& [variable, allocation] : allocations_) {
        if (!allocation.handled) facts.push_back(std::move(allocation.fact));
    }
    for (auto& [variable, fact] : copies_) {
        if (!mutated_.contains(variable)) facts.push_back(std::move(fact));
    }
}

}  // namespace dragon_eyes
