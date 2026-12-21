// État du parcours d'une fonction, partagé par les analyses qui s'y greffent.
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "parser/clang_support.hpp"

namespace dragon_eyes {

struct BodyState {
    TuContext& context;
    FunctionInfo& function;
    unsigned loopDepth = 0;
    bool inForCondition = false;
    bool steadyLoop = false;  ///< Dans une boucle au nombre de tours connu, et à chaque tour.
    std::vector<DeclKey> loopVariables{};  ///< De la boucle externe à la plus interne.

    Fact makeFact(FactKind kind, CXCursor where, std::string detail) const {
        return {kind, context.locate(where), std::move(detail), loopDepth};
    }
    void addFact(FactKind kind, CXCursor where, std::string detail = {}) {
        function.facts.push_back(makeFact(kind, where, std::move(detail)));
    }
};

}  // namespace dragon_eyes
