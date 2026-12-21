// Parcours du corps d'une fonction : métriques, et coordination des analyses spécialisées.
#pragma once

#include <vector>

#include "parser/body_state.hpp"
#include "parser/call_analyzer.hpp"
#include "parser/concurrency_tracker.hpp"
#include "parser/growth_tracker.hpp"
#include "parser/move_tracker.hpp"
#include "parser/taint_tracker.hpp"
#include "parser/value_tracker.hpp"

namespace dragon_eyes {

class BodyAnalyzer {
public:
    BodyAnalyzer(TuContext& context, FunctionInfo& function)
        : state_{context, function},
          taint_(state_),
          values_(state_),
          growth_(state_),
          moves_(state_),
          threads_(state_),
          calls_(state_, taint_, threads_) {}
    // Les analyses gardent une référence sur `state_`.
    BodyAnalyzer(const BodyAnalyzer&) = delete;
    BodyAnalyzer& operator=(const BodyAnalyzer&) = delete;

    /// `definition` : curseur de la fonction, dont le corps est présent.
    void run(CXCursor definition);

    /// Classes locales rencontrées, à indexer par l'appelant.
    const std::vector<CXCursor>& localClasses() const { return localClasses_; }

private:
    void visit(CXCursor cursor);
    void visitChildren(CXCursor cursor);
    void visitAll(CXCursor parent, const std::vector<CXCursor>& children, std::size_t first,
                  std::size_t last);
    /// Constructions sans effet sur le parcours : casts, new, goto...
    void inspect(CXCursor cursor);

    void ifStatement(CXCursor cursor);
    void forStatement(CXCursor cursor);
    void rangeFor(CXCursor cursor);
    void whileLoop(CXCursor cursor);
    void switchStatement(CXCursor cursor);
    void catchStatement(CXCursor cursor);
    void conditional(CXCursor cursor);
    void binaryOperator(CXCursor cursor);
    void compound(CXCursor cursor);
    void returnStatement(CXCursor cursor);
    void lambda(CXCursor cursor);
    void localVariable(CXCursor cursor);
    void reference(CXCursor cursor);
    void memberReference(CXCursor cursor);
    void call(CXCursor cursor);

    void condition(CXCursor parent, const std::vector<CXCursor>& children, std::size_t first,
                   std::size_t last);
    void block(CXCursor parent, CXCursor body);
    /// `counted` : le nombre de tours est connu avant d'entrer dans la boucle.
    void loopBody(CXCursor parent, CXCursor body, DeclKey variable, bool counted);

    BodyState state_;
    TaintTracker taint_;
    ValueTracker values_;
    GrowthTracker growth_;
    MoveTracker moves_;
    ConcurrencyTracker threads_;
    CallAnalyzer calls_;
    std::vector<CXCursor> stack_;  ///< Expressions et instructions englobantes.
    std::vector<CXCursor> localClasses_;
    unsigned nesting_ = 0;
    bool isElseIf_ = false;
    bool inCondition_ = false;
    bool skipsRest_ = false;  ///< Un continue ou break a été vu dans la boucle courante.
    bool inSmartPointer_ = false;
    unsigned lambdaDepth_ = 0;
};

}  // namespace dragon_eyes
