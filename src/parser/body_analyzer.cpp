#include "parser/body_analyzer.hpp"

#include <algorithm>
#include <tuple>
#include <unordered_map>
#include <utility>

#include "parser/expressions.hpp"

namespace dragon_eyes {

namespace {

/// Vue « octets » d'un objet : la seule réinterprétation toujours permise par la norme.
bool isByteView(CXType type) {
    const CXTypeKind kind = clang_getCanonicalType(clang_getPointeeType(type)).kind;
    return kind == CXType_Char_S || kind == CXType_Char_U || kind == CXType_UChar;
}

bool removesConst(CXType target) {
    const CXType pointee = clang_getPointeeType(clang_getCanonicalType(target));
    return clang_isConstQualifiedType(pointee.kind == CXType_Invalid ? target : pointee) == 0;
}

/// Appel dont on ne revient pas : exit(), abort(), fonction [[noreturn]]...
bool neverReturns(CXCursor call, const SourceText& source) {
    static const NameSet names{"exit", "_exit", "_Exit", "quick_exit", "abort", "terminate"};
    std::string name = simpleName(call);
    if (name.empty()) {  // Appel dépendant d'un template : seul le texte le nomme.
        const std::string_view text = source.text(call);
        name = text.substr(0, text.find('('));
    }
    if (names.contains(name) || name.starts_with("throw")) return true;
    const CXCursor callee = clang_getCursorReferenced(call);
    return clang_Cursor_isNull(callee) == 0 &&
           std::ranges::any_of(childrenOf(callee), [&](CXCursor child) {
               return clang_isAttribute(child.kind) != 0 &&
                      source.text(child).find("noreturn") != std::string_view::npos;
           });
}

/// Vrai si l'exécution ne continue pas après cette instruction.
bool leavesFunction(CXCursor statement, const SourceText& source) {
    if (statement.kind == CXCursor_UnexposedExpr) statement = strip(statement);
    if (statement.kind == CXCursor_CallExpr) return neverReturns(statement, source);
    return statement.kind == CXCursor_ReturnStmt || statement.kind == CXCursor_BreakStmt ||
           statement.kind == CXCursor_ContinueStmt || statement.kind == CXCursor_CXXThrowExpr ||
           statement.kind == CXCursor_GotoStmt;
}

/// Dernière instruction d'un bloc, ou l'instruction elle-même.
CXCursor lastStatement(CXCursor body) {
    if (body.kind != CXCursor_CompoundStmt) return body;
    const auto children = childrenOf(body);
    return children.empty() ? body : children.back();
}

void checkCast(BodyState& state, CXCursor cast) {
    if (state.context.macros().covers(cast)) return;
    const CXType target = clang_getCursorType(cast);
    const CXTypeKind kind = clang_getCanonicalType(target).kind;
    const std::string detail = typeName(target);
    if (cast.kind == CXCursor_CXXReinterpretCastExpr) {
        if (!isByteView(target)) state.addFact(FactKind::ReinterpretCast, cast, detail);
    } else if (cast.kind == CXCursor_CXXConstCastExpr) {
        if (removesConst(target)) state.addFact(FactKind::ConstCast, cast, detail);
    } else if (state.context.isCpp() && kind != CXType_Void) {  // (void)x est volontaire.
        state.addFact(kind == CXType_Pointer ? FactKind::CStylePointerCast : FactKind::CStyleCast,
                      cast, detail);
    }
}

}  // namespace

namespace {

void declareParameters(CXCursor definition, BodyState& state, TaintTracker& taint,
                       ValueTracker& values, MoveTracker& moves) {
    const auto arguments = argumentsOf(definition);
    for (unsigned index = 0; index < arguments.size(); ++index) {
        const CXCursor parameter = arguments[index];
        taint.addParameter(parameter, index);
        moves.declare(parameter);
        const CXType type = clang_getCursorType(parameter);
        const std::string name = spelling(parameter);
        if (!name.empty() && isExpensiveToCopy(type)) {
            values.addCopy(keyOf(parameter), state.makeFact(FactKind::ExpensiveParam, parameter,
                                                            typeName(type) + " " + name));
        }
    }
    // La ligne de commande est la première entrée non fiable d'un programme.
    if (state.function.name == "main" && state.function.classId.empty() && arguments.size() > 1) {
        taint.markLaunch(keyOf(arguments[1]));
    }
}

/// Fonction citée sans être appelée : pointeur, rappel...
void mentionFunction(BodyState& state, CXCursor function) {
    const CXCursor target = templateOrSelf(function);
    if (!state.context.inProject(target)) return;
    const std::string id = usr(target);
    auto& references = state.function.references;
    if (std::ranges::find(references, id) == references.end()) references.push_back(id);
}

void recordField(BodyState& state, CXCursor use, CXCursor field, bool isWrite) {
    const std::string id = usr(field);
    if (isWrite) {
        state.function.fieldWrites.push_back({id, state.context.locate(use)});
        return;
    }
    auto& fields = state.function.fieldsRead;
    if (std::ranges::find(fields, id) == fields.end()) fields.push_back(id);
}

/// Structure de contrôle : d'autant plus coûteuse à lire qu'elle est imbriquée.
void countStructure(Metrics& metrics, unsigned nesting) {
    ++metrics.cyclomatic;
    metrics.cognitive += 1 + nesting;
}

bool isLoop(CXCursor statement) {
    return statement.kind == CXCursor_ForStmt || statement.kind == CXCursor_CXXForRangeStmt;
}

}  // namespace

void BodyAnalyzer::run(CXCursor definition) {
    declareParameters(definition, state_, taint_, values_, moves_);
    stack_.push_back(definition);
    for (const CXCursor child : childrenOf(definition)) {
        const bool isBody = clang_isStatement(child.kind) != 0;
        const bool isInitializer = clang_isExpression(child.kind) != 0;
        if (isBody || isInitializer) visit(child);
        moves_.endStatement();
        if (child.kind != CXCursor_MemberRef) continue;  // Champ initialisé par le constructeur.
        const CXCursor field = clang_getCursorReferenced(child);
        state_.function.fieldWrites.push_back({usr(field), state_.context.locate(child)});
    }
    stack_.pop_back();

    values_.finish();
    taint_.finish();
    moves_.finish();
    threads_.finish();
    std::ranges::sort(state_.function.facts, [](const Fact& a, const Fact& b) {
        return std::tie(a.location.line, a.location.column, a.kind) <
               std::tie(b.location.line, b.location.column, b.kind);
    });
}

void BodyAnalyzer::visitAll(CXCursor parent, const std::vector<CXCursor>& children,
                            std::size_t first, std::size_t last) {
    stack_.push_back(parent);
    for (std::size_t i = first; i < last; ++i) {
        visit(children[i]);
        if (parent.kind == CXCursor_CompoundStmt) moves_.endStatement();
    }
    stack_.pop_back();
}

void BodyAnalyzer::visitChildren(CXCursor cursor) {
    const auto children = childrenOf(cursor);
    visitAll(cursor, children, 0, children.size());
}

void BodyAnalyzer::visit(CXCursor cursor) {
    using Handler = void (BodyAnalyzer::*)(CXCursor);
    static const std::unordered_map<int, Handler> handlers{
        {CXCursor_IfStmt, &BodyAnalyzer::ifStatement},
        {CXCursor_ForStmt, &BodyAnalyzer::forStatement},
        {CXCursor_CXXForRangeStmt, &BodyAnalyzer::rangeFor},
        {CXCursor_WhileStmt, &BodyAnalyzer::whileLoop},
        {CXCursor_DoStmt, &BodyAnalyzer::whileLoop},
        {CXCursor_SwitchStmt, &BodyAnalyzer::switchStatement},
        {CXCursor_CXXCatchStmt, &BodyAnalyzer::catchStatement},
        {CXCursor_ConditionalOperator, &BodyAnalyzer::conditional},
        {CXCursor_BinaryOperator, &BodyAnalyzer::binaryOperator},
        {CXCursor_CompoundAssignOperator, &BodyAnalyzer::visitChildren},
        {CXCursor_CompoundStmt, &BodyAnalyzer::compound},
        {CXCursor_ReturnStmt, &BodyAnalyzer::returnStatement},
        {CXCursor_LambdaExpr, &BodyAnalyzer::lambda},
        {CXCursor_VarDecl, &BodyAnalyzer::localVariable},
        {CXCursor_DeclRefExpr, &BodyAnalyzer::reference},
        {CXCursor_MemberRefExpr, &BodyAnalyzer::memberReference},
        {CXCursor_CallExpr, &BodyAnalyzer::call},
    };
    if (isClassKind(cursor.kind)) {
        if (clang_isCursorDefinition(cursor) != 0) localClasses_.push_back(cursor);
        return;
    }
    const bool isCase = cursor.kind == CXCursor_CaseStmt || cursor.kind == CXCursor_DefaultStmt;
    if (isCase) moves_.startCase();
    const auto handler = handlers.find(cursor.kind);
    if (handler != handlers.end()) {
        (this->*handler->second)(cursor);
        return;
    }
    visitChildren(cursor);
    inspect(cursor);
}

void BodyAnalyzer::inspect(CXCursor cursor) {
    auto& metrics = state_.function.metrics;
    switch (cursor.kind) {
        case CXCursor_CaseStmt: ++metrics.cyclomatic; break;
        case CXCursor_ContinueStmt:
        case CXCursor_BreakStmt: skipsRest_ = true; break;
        case CXCursor_GotoStmt:
            metrics.cognitive += 1 + nesting_;
            state_.addFact(FactKind::Goto, cursor);
            break;
        case CXCursor_CStyleCastExpr:
        case CXCursor_CXXReinterpretCastExpr:
        case CXCursor_CXXConstCastExpr: checkCast(state_, cursor); break;
        case CXCursor_ArraySubscriptExpr: calls_.indexes().checkArray(cursor); break;
        case CXCursor_CXXDeleteExpr: state_.addFact(FactKind::ManualDelete, cursor); break;
        case CXCursor_CXXNewExpr: {
            const bool placement = state_.context.source().text(cursor).starts_with("new (");
            if (inSmartPointer_ || placement) break;
            const CXType pointee = clang_getPointeeType(clang_getCursorType(cursor));
            state_.addFact(FactKind::RawNew, cursor, typeName(pointee));
            break;
        }
        default: break;
    }
}

// --- Structures de contrôle ---------------------------------------------------------

void BodyAnalyzer::condition(CXCursor parent, const std::vector<CXCursor>& children,
                             std::size_t first, std::size_t last) {
    const bool previous = std::exchange(inCondition_, true);
    visitAll(parent, children, first, last);
    inCondition_ = previous;
    if (!previous) taint_.endCheck();
}

void BodyAnalyzer::block(CXCursor parent, CXCursor body) {
    const CXSourceRange extent = clang_getCursorExtent(body);
    const unsigned start = positionOf(clang_getRangeStart(extent)).line;
    const unsigned end = positionOf(clang_getRangeEnd(extent)).line;
    auto& metrics = state_.function.metrics;
    // Extraire un bloc qui couvre presque toute la fonction n'apporterait rien.
    const bool partial = (end - start + 1) * 10 <= metrics.lines * 7;
    if (partial && end - start > metrics.largestBlockEnd - metrics.largestBlockStart) {
        metrics.largestBlockStart = start;
        metrics.largestBlockEnd = end;
    }
    ++nesting_;
    metrics.maxNesting = std::max(metrics.maxNesting, nesting_);
    stack_.push_back(parent);
    // Une branche n'est pas prise à chaque tour de la boucle qui l'entoure.
    const bool steady = state_.steadyLoop;
    state_.steadyLoop = steady && isLoop(parent);
    auto moves = moves_.enterBlock(parent);
    visit(body);
    moves_.leaveBlock(parent, std::move(moves),
                      leavesFunction(lastStatement(body), state_.context.source()));
    state_.steadyLoop = steady && !skipsRest_;
    stack_.pop_back();
    --nesting_;
}

void BodyAnalyzer::ifStatement(CXCursor cursor) {
    const bool elseIf = std::exchange(isElseIf_, false);
    ++state_.function.metrics.cyclomatic;
    state_.function.metrics.cognitive += elseIf ? 1 : 1 + nesting_;

    const auto children = childrenOf(cursor);
    if (children.size() < 2) {
        visitChildren(cursor);
        return;
    }
    // libclang n'indique pas la présence d'un `else` : on le cherche entre les branches.
    const std::size_t count = children.size();
    const Position thenEnd =
        positionOf(clang_getRangeEnd(clang_getCursorExtent(children[count - 2])));
    const Position lastStart =
        positionOf(clang_getRangeStart(clang_getCursorExtent(children[count - 1])));
    const bool hasElse =
        count >= 3 && state_.context.source()
                              .textBetween(thenEnd.file, thenEnd.offset, lastStart.offset)
                              .find("else") != std::string_view::npos;
    const std::size_t thenIndex = count - (hasElse ? 2 : 1);

    condition(cursor, children, 0, thenIndex);
    const auto movesBefore = moves_.moved();
    block(cursor, children[thenIndex]);
    if (!hasElse) return;
    const auto movesThen = moves_.nextBranch(movesBefore);
    if (children.back().kind == CXCursor_IfStmt) {
        isElseIf_ = true;
        visitAll(cursor, children, count - 1, count);
    } else {
        ++state_.function.metrics.cognitive;
        block(cursor, children.back());
    }
    moves_.joinBranches(movesBefore, movesThen);
}

void BodyAnalyzer::loopBody(CXCursor parent, CXCursor body, DeclKey variable, bool counted) {
    const bool steady = std::exchange(state_.steadyLoop, counted);
    const bool skips = std::exchange(skipsRest_, false);
    ++state_.loopDepth;
    state_.loopVariables.push_back(variable);
    const auto movesBefore = moves_.moved();
    block(parent, body);
    moves_.endLoop(movesBefore);
    state_.loopVariables.pop_back();
    --state_.loopDepth;
    skipsRest_ = skips;
    state_.steadyLoop = steady;
}

void BodyAnalyzer::forStatement(CXCursor cursor) {
    countStructure(state_.function.metrics, nesting_);
    const auto children = childrenOf(cursor);
    if (children.empty()) return;

    // Les trois parties étant facultatives, seuls les ';' de l'en-tête les départagent.
    const Position start = positionOf(clang_getRangeStart(clang_getCursorExtent(cursor)));
    const Position bodyStart =
        positionOf(clang_getRangeStart(clang_getCursorExtent(children.back())));
    const auto header =
        state_.context.source().textBetween(start.file, start.offset, bodyStart.offset);
    const auto firstSemicolon = header.find(';');
    const auto secondSemicolon = header.find(';', std::min(firstSemicolon, header.size() - 1) + 1);

    DeclKey variable = nullptr;
    bool counted = false;
    for (std::size_t i = 0; i + 1 < children.size(); ++i) {
        const unsigned offset =
            positionOf(clang_getRangeStart(clang_getCursorExtent(children[i]))).offset -
            start.offset;
        if (offset < firstSemicolon) {
            if (children[i].kind == CXCursor_DeclStmt) {
                const auto declared = childrenOf(children[i]);
                if (!declared.empty()) variable = keyOf(declared.front());
            }
            visitAll(cursor, children, i, i + 1);
        } else {
            const bool isCondition = offset < secondSemicolon;
            ++state_.loopDepth;
            state_.inForCondition = isCondition;
            if (isCondition) {
                condition(cursor, children, i, i + 1);
                counted = isCountedCondition(children[i], variable, state_.context.source());
            } else {
                visitAll(cursor, children, i, i + 1);
            }
            state_.inForCondition = false;
            --state_.loopDepth;
        }
    }
    loopBody(cursor, children.back(), variable, counted);
}

void BodyAnalyzer::rangeFor(CXCursor cursor) {
    countStructure(state_.function.metrics, nesting_);
    const auto children = childrenOf(cursor);
    if (children.empty()) return;
    DeclKey variable = nullptr;
    bool counted = false;  // Vrai si l'on parcourt une variable, dont la taille est accessible.
    for (std::size_t i = 0; i + 1 < children.size(); ++i) {
        if (children[i].kind != CXCursor_VarDecl) {
            const CXCursorKind range = strip(children[i]).kind;
            counted = range == CXCursor_DeclRefExpr || range == CXCursor_MemberRefExpr;
            visitAll(cursor, children, i, i + 1);
            continue;
        }
        variable = keyOf(children[i]);
        const CXType type = clang_getCursorType(children[i]);
        if (isExpensiveToCopy(type)) {
            ++state_.loopDepth;
            values_.addCopy(
                variable, state_.makeFact(FactKind::RangeCopy, children[i], spelling(children[i])));
            --state_.loopDepth;
        }
    }
    loopBody(cursor, children.back(), variable, counted);
}

void BodyAnalyzer::whileLoop(CXCursor cursor) {
    const bool bodyFirst = cursor.kind == CXCursor_DoStmt;
    countStructure(state_.function.metrics, nesting_);
    const auto children = childrenOf(cursor);
    if (children.size() < 2) {
        visitChildren(cursor);
        return;
    }
    const std::size_t body = bodyFirst ? 0 : children.size() - 1;
    if (bodyFirst) loopBody(cursor, children[body], nullptr, false);
    ++state_.loopDepth;
    condition(cursor, children, bodyFirst ? 1 : 0, bodyFirst ? children.size() : body);
    --state_.loopDepth;
    if (!bodyFirst) loopBody(cursor, children[body], nullptr, false);
}

void BodyAnalyzer::switchStatement(CXCursor cursor) {
    state_.function.metrics.cognitive += 1 + nesting_;
    const auto children = childrenOf(cursor);
    if (children.empty()) return;
    condition(cursor, children, 0, children.size() - 1);
    block(cursor, children.back());
}

void BodyAnalyzer::catchStatement(CXCursor cursor) {
    countStructure(state_.function.metrics, nesting_);
    for (const CXCursor child : childrenOf(cursor)) {
        if (child.kind == CXCursor_VarDecl) {
            const CXType type = clang_getCursorType(child);
            if (clang_getCanonicalType(type).kind == CXType_Record) {
                state_.addFact(FactKind::CatchByValue, child, typeName(type));
            }
        } else {
            const bool documented =
                state_.context.source().text(child).find_first_of("/") != std::string_view::npos;
            if (childrenOf(child).empty() && !documented)
                state_.addFact(FactKind::EmptyCatch, cursor);
            block(cursor, child);
        }
    }
}

void BodyAnalyzer::conditional(CXCursor cursor) {
    countStructure(state_.function.metrics, nesting_);
    const auto children = childrenOf(cursor);
    if (children.empty()) return;
    condition(cursor, children, 0, 1);
    visitAll(cursor, children, 1, children.size());
}

void BodyAnalyzer::binaryOperator(CXCursor cursor) {
    const CXBinaryOperatorKind op = clang_getCursorBinaryOperatorKind(cursor);
    if (op == CXBinaryOperator_LAnd || op == CXBinaryOperator_LOr) {
        ++state_.function.metrics.cyclomatic;
        const bool continued = !stack_.empty() && stack_.back().kind == CXCursor_BinaryOperator &&
                               clang_getCursorBinaryOperatorKind(stack_.back()) == op;
        if (!continued) ++state_.function.metrics.cognitive;
    }
    const auto operands = childrenOf(cursor);
    if (operands.size() != 2) return;
    visitAll(cursor, operands, 0, 1);
    // `i < 16 && t[i]` : la partie gauche protège déjà la droite.
    const bool isLogical = op == CXBinaryOperator_LAnd || op == CXBinaryOperator_LOr;
    if (inCondition_ && isLogical) taint_.endCheck();
    visitAll(cursor, operands, 1, 2);
    if (op != CXBinaryOperator_Assign) return;

    const CXCursor target = strip(operands[0]);
    if (target.kind == CXCursor_DeclRefExpr) {
        taint_.assign(clang_getCursorReferenced(target), operands[1]);
    } else if (target.kind == CXCursor_UnaryOperator &&
               clang_getCursorUnaryOperatorKind(target) == CXUnaryOperator_Deref) {
        const CXCursor pointer = strip(childrenOf(target).front());
        if (pointer.kind == CXCursor_DeclRefExpr) {
            taint_.store(keyOf(clang_getCursorReferenced(pointer)), operands[1]);
        }
    }
}

void BodyAnalyzer::compound(CXCursor cursor) {
    const auto children = childrenOf(cursor);
    const auto scope = threads_.enterScope();
    visitAll(cursor, children, 0, children.size());
    threads_.leaveScope(
        scope, !children.empty() && leavesFunction(children.back(), state_.context.source()));
}

void BodyAnalyzer::returnStatement(CXCursor cursor) {
    visitChildren(cursor);
    if (lambdaDepth_ > 0) return;  // Le résultat est celui de la lambda.
    threads_.checkReleased();
    for (const CXCursor child : childrenOf(cursor)) taint_.returns(child);
}

void BodyAnalyzer::lambda(CXCursor cursor) {
    const auto threads = threads_.enterLambda(cursor);
    // Une lambda s'exécute plus tard : elle n'est pas « dans » la boucle englobante.
    const unsigned loops = std::exchange(state_.loopDepth, 0U);
    const bool wasCondition = std::exchange(inCondition_, false);
    auto variables = std::exchange(state_.loopVariables, {});
    const bool steady = std::exchange(state_.steadyLoop, false);
    const bool skips = skipsRest_;
    ++lambdaDepth_;
    stack_.push_back(cursor);
    for (const CXCursor child : childrenOf(cursor)) {
        if (child.kind == CXCursor_VariableRef) {
            // Une capture peut modifier la variable ou en conserver le pointeur.
            values_.use(keyOf(clang_getCursorReferenced(child)), {true, true, false, false});
        } else if (child.kind == CXCursor_CompoundStmt) {
            block(cursor, child);
        } else if (child.kind != CXCursor_ParmDecl) {
            visit(child);
        }
    }
    stack_.pop_back();
    --lambdaDepth_;
    threads_.leaveLambda(threads);
    state_.loopDepth = loops;
    inCondition_ = wasCondition;
    state_.loopVariables = std::move(variables);
    state_.steadyLoop = steady;
    skipsRest_ = skips;
}

// --- Variables ----------------------------------------------------------------------

void BodyAnalyzer::localVariable(CXCursor cursor) {
    visitChildren(cursor);
    const CXType type = clang_getCursorType(cursor);
    const bool isStatic = clang_Cursor_getStorageClass(cursor) == CX_SC_Static;

    for (const CXCursor child : childrenOf(cursor)) taint_.assign(cursor, child);
    threads_.guard(cursor);
    if (isStatic) return;

    if (state_.loopDepth > 0 && isExpensiveToBuild(type)) {
        state_.addFact(FactKind::ConstructInLoop, cursor, typeName(type) + " " + spelling(cursor));
    }
    if (state_.context.isCpp() && clang_getCanonicalType(type).kind == CXType_ConstantArray &&
        clang_isConstQualifiedType(clang_getArrayElementType(type)) == 0) {
        state_.addFact(FactKind::CArray, cursor, spelling(cursor));
    }
    values_.addAllocation(cursor);
    growth_.declare(cursor);
    moves_.declare(cursor);
}

void BodyAnalyzer::reference(CXCursor cursor) {
    if (state_.loopDepth > 0 && spelling(cursor) == "endl")
        state_.addFact(FactKind::EndlInLoop, cursor);

    const CXCursor declaration = clang_getCursorReferenced(cursor);
    if (isFunctionKind(declaration.kind)) mentionFunction(state_, declaration);
    if (declaration.kind != CXCursor_VarDecl && declaration.kind != CXCursor_ParmDecl) return;
    const DeclKey variable = keyOf(declaration);
    const Usage usage = classifyUsage(cursor, stack_, state_.context);
    values_.use(variable, usage);
    // Une valeur examinée dans une condition est considérée comme validée ensuite.
    if (inCondition_ && usage.compared) taint_.check(variable);
    moves_.reference(cursor, declaration, stack_, usage.mutated);

    if (isGlobalVariable(declaration) && state_.context.inProject(declaration)) {
        state_.function.globals.push_back(
            {usr(declaration), state_.context.locate(cursor), usage.mutated});
    }
    threads_.access(declaration, cursor, stack_, usage.mutated);
}

void BodyAnalyzer::memberReference(CXCursor cursor) {
    const CXCursor member = clang_getCursorReferenced(cursor);
    if (member.kind == CXCursor_FieldDecl && state_.context.inProject(member)) {
        recordField(state_, cursor, member, isPlainWrite(cursor, stack_, inCondition_));
    }
    if (member.kind == CXCursor_FieldDecl && !state_.function.classId.empty() &&
        usr(clang_getCursorSemanticParent(member)) == state_.function.classId) {
        const std::string id = usr(member);
        auto& fields = state_.function.fieldsUsed;
        if (std::ranges::find(fields, id) == fields.end()) fields.push_back(id);
        threads_.access(member, cursor, stack_,
                        classifyUsage(cursor, stack_, state_.context).mutated);
    } else if (member.kind == CXCursor_VarDecl && state_.context.inProject(member)) {
        state_.function.globals.push_back({usr(member), state_.context.locate(cursor),
                                           classifyUsage(cursor, stack_, state_.context).mutated});
    } else if (isFunctionKind(member.kind)) {
        mentionFunction(state_, member);
    }
    visitChildren(cursor);
}

void BodyAnalyzer::call(CXCursor cursor) {
    const std::string name = simpleName(cursor);
    const bool wasSmart = inSmartPointer_;
    if (name == "unique_ptr" || name == "shared_ptr" || name == "reset") inSmartPointer_ = true;
    const bool starting = threads_.beginCall(cursor, name);
    visitChildren(cursor);
    threads_.endCall(starting);
    inSmartPointer_ = wasSmart;
    growth_.checkCall(cursor, name);
    moves_.endCall(cursor, name);
    calls_.check(cursor, name, isStatement(stack_, inCondition_));
}

}  // namespace dragon_eyes
