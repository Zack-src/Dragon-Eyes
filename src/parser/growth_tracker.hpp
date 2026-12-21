// Vecteurs locaux remplis en boucle sans avoir réservé leur place.
#pragma once

#include <string>
#include <unordered_map>

#include "parser/body_state.hpp"

namespace dragon_eyes {

class GrowthTracker {
public:
    explicit GrowthTracker(BodyState& state) : state_(state) {}

    void declare(CXCursor variable);
    void checkCall(CXCursor call, const std::string& name);

private:
    BodyState& state_;
    std::unordered_map<DeclKey, unsigned> empty_;  ///< Vecteur vide -> boucles à sa déclaration.
};

/// Vrai pour `variable < limite` : le nombre de tours est connu d'avance, et non négligeable.
bool isCountedCondition(CXCursor condition, DeclKey variable, const SourceText& source);

}  // namespace dragon_eyes
