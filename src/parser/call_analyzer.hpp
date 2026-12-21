// Enregistrement des appels et motifs suspects qui s'y rattachent.
#pragma once

#include <set>
#include <string>

#include "parser/body_state.hpp"
#include "parser/concurrency_tracker.hpp"
#include "parser/taint_tracker.hpp"

namespace dragon_eyes {

/// Accès indexés : tableaux C et operator[].
class IndexChecker {
public:
    IndexChecker(BodyState& state, TaintTracker& taint) : state_(state), taint_(taint) {}

    void checkArray(CXCursor subscript);
    void checkOperator(CXCursor call);

private:
    /// Parcours `t[j][i]` alors que la boucle interne fait varier j.
    void checkOrder(CXCursor array, CXCursor innerIndex, CXCursor outerIndex);

    BodyState& state_;
    TaintTracker& taint_;
    std::set<std::string> reported_;
};

class CallAnalyzer {
public:
    CallAnalyzer(BodyState& state, TaintTracker& taint, ConcurrencyTracker& threads)
        : state_(state), taint_(taint), threads_(threads), indexes_(state, taint) {}

    /// `discarded` : le résultat de l'appel n'est pas utilisé.
    void check(CXCursor call, const std::string& name, bool discarded);
    IndexChecker& indexes() { return indexes_; }

private:
    void record(CXCursor call, const std::string& name, bool discarded);
    void checkScanf(CXCursor call, const std::string& name);
    void checkAppend(CXCursor call);
    void checkLookup(CXCursor call, const std::string& name);

    BodyState& state_;
    TaintTracker& taint_;
    ConcurrencyTracker& threads_;
    IndexChecker indexes_;
    std::set<std::string> lookups_;  ///< Recherches déjà faites : conteneur et clé.
};

}  // namespace dragon_eyes
