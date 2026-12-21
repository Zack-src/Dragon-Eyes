// Devenir des allocations et des copies coûteuses faites dans une fonction.
#pragma once

#include <map>
#include <unordered_set>

#include "parser/body_state.hpp"
#include "parser/usage.hpp"

namespace dragon_eyes {

class ValueTracker {
public:
    explicit ValueTracker(BodyState& state) : state_(state) {}

    /// Copie signalée en fin de fonction, sauf si elle est modifiée entre-temps.
    void addCopy(DeclKey variable, Fact fact) { copies_[variable] = std::move(fact); }

    /// Retient la variable si elle reçoit une allocation manuelle.
    void addAllocation(CXCursor variable);

    void use(DeclKey variable, const Usage& usage);

    /// Ajoute à la fonction les fuites et les copies inutiles.
    void finish();

private:
    struct Allocation {
        Fact fact;
        bool handled = false;  ///< Libérée, ou propriété transférée.
    };

    BodyState& state_;
    std::map<DeclKey, Allocation> allocations_;
    std::map<DeclKey, Fact> copies_;
    std::unordered_set<DeclKey> mutated_;
};

}  // namespace dragon_eyes
