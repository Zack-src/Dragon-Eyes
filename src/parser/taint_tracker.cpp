#include "parser/taint_tracker.hpp"

#include <algorithm>
#include <utility>

#include "parser/expressions.hpp"
#include "parser/taint_catalog.hpp"
#include "util/secret_names.hpp"

namespace dragon_eyes {

namespace {

/// Identité d'une expression dans l'unité de traduction.
const void* expressionKey(CXCursor expression) {
    return expression.data[1];
}

/// Vrai si écrire dans le paramètre modifie une variable de l'appelant.
bool isOutput(CXCursor parameter) {
    const CXType type = clang_getCanonicalType(clang_getCursorType(parameter));
    return (type.kind == CXType_LValueReference || type.kind == CXType_Pointer) &&
           clang_isConstQualifiedType(clang_getPointeeType(type)) == 0;
}

bool isReference(CXCursor variable) {
    return clang_getCanonicalType(clang_getCursorType(variable)).kind == CXType_LValueReference;
}

/// Variable désignée par `x` ou `&x`, nulle sinon.
DeclKey variableOf(CXCursor argument) {
    argument = strip(argument);
    if (argument.kind == CXCursor_UnaryOperator &&
        clang_getCursorUnaryOperatorKind(argument) == CXUnaryOperator_AddrOf) {
        argument = strip(childrenOf(argument).front());
    }
    if (argument.kind != CXCursor_DeclRefExpr) return nullptr;
    const CXCursor target = clang_getCursorReferenced(argument);
    const bool isVariable = target.kind == CXCursor_VarDecl || target.kind == CXCursor_ParmDecl;
    return isVariable ? keyOf(target) : nullptr;
}

ValueOrigin launchOrigin() {
    return {ValueOrigin::Kind::Launch, 0, 0, {}};
}

/// Origine ajoutée par le seul nom : « password », « apiKey »...
void addSecret(TaintTracker::Origins& origins, const std::string& name, CXType type) {
    if (namesCredential(name) && isText(type)) {
        origins.insert({ValueOrigin::Kind::Secret, 0, 0, name});
    }
}

void removeSecrets(TaintTracker::Origins& origins) {
    std::erase_if(origins, [](const ValueOrigin& origin) {
        return origin.kind == ValueOrigin::Kind::Secret;
    });
}

ValueOrigins toVector(const TaintTracker::Origins& origins) {
    return {origins.begin(), origins.end()};
}

}  // namespace

void TaintTracker::addParameter(CXCursor parameter, unsigned index) {
    variables_[keyOf(parameter)] = {{ValueOrigin::Kind::Parameter, 0, index, {}}};
    if (isOutput(parameter)) parameters_[index] = parameter;
}

void TaintTracker::markLaunch(DeclKey variable) {
    variables_[variable].insert(launchOrigin());
}

void TaintTracker::endCheck() {
    for (const DeclKey variable : checked_) {
        variables_.erase(variable);
        written_.erase(variable);
    }
    checked_.clear();
}

void TaintTracker::assign(CXCursor variable, CXCursor expression) {
    Origins origins = originsOf(expression);
    // Un objet qui contient un mot de passe n'en est pas un : ses champs sont jugés à leur nom.
    if (!isText(clang_getCursorType(variable))) removeSecrets(origins);
    if (isReference(variable)) written_[keyOf(variable)] = origins;
    variables_[keyOf(variable)] = std::move(origins);
}

void TaintTracker::store(DeclKey pointer, CXCursor expression) {
    write(pointer, originsOf(expression));
}

void TaintTracker::returns(CXCursor expression) {
    Origins all = originsOf(expression);
    auto& result = state_.function.flow.result;
    all.insert(result.begin(), result.end());
    result = toVector(all);
}

TaintTracker::Origins TaintTracker::originsOfChildren(CXCursor expression) const {
    Origins origins;
    for (const CXCursor child : childrenOf(expression)) origins.merge(originsOf(child));
    return origins;
}

TaintTracker::Origins TaintTracker::originsOfCall(CXCursor call) const {
    const std::string name = simpleName(call);
    if (name == "getenv") return {launchOrigin()};
    if (isSafeResult(name)) return {};
    const CXType type = clang_getCursorType(call);
    const auto known = calls_.find(expressionKey(call));
    if (known == calls_.end()) {
        // fread(), recv()... renvoient un nombre d'octets, borné par la taille demandée.
        if (findSource(name) != nullptr && isArithmetic(type)) return {};
        Origins origins = originsOfChildren(call);
        if (!isText(type)) removeSecrets(origins);
        addSecret(origins, name, type);
        return origins;
    }
    Origins origins{{ValueOrigin::Kind::Result, known->second, 0, {}}};
    addSecret(origins, name, type);
    // Une méthode peut aussi renvoyer le contenu de son objet.
    const auto children = childrenOf(call);
    if (!children.empty() && children[0].kind == CXCursor_MemberRefExpr) {
        origins.merge(originsOf(children[0]));
    }
    return origins;
}

TaintTracker::Origins TaintTracker::originsOfField(CXCursor access) const {
    Origins origins = originsOfChildren(access);
    const CXCursor field = clang_getCursorReferenced(access);
    if (field.kind == CXCursor_FieldDecl) {
        removeSecrets(origins);
        addSecret(origins, spelling(field), clang_getCursorType(field));
    }
    return origins;
}

TaintTracker::Origins TaintTracker::originsOf(CXCursor expression) const {
    switch (expression.kind) {
        case CXCursor_DeclRefExpr: {
            const CXCursor variable = clang_getCursorReferenced(expression);
            const auto known = variables_.find(keyOf(variable));
            Origins origins = known == variables_.end() ? Origins{} : known->second;
            if (variable.kind == CXCursor_VarDecl || variable.kind == CXCursor_ParmDecl) {
                addSecret(origins, spelling(variable), clang_getCursorType(variable));
            }
            return origins;
        }
        case CXCursor_MemberRefExpr: return originsOfField(expression);
        case CXCursor_ConditionalOperator: {
            // La condition choisit la valeur, elle n'en fait pas partie.
            const auto operands = childrenOf(expression);
            Origins origins;
            for (std::size_t i = 1; i < operands.size(); ++i) {
                origins.merge(originsOf(operands[i]));
            }
            return origins;
        }
        case CXCursor_CallExpr: return originsOfCall(expression);
        case CXCursor_UnaryExpr:   // sizeof, alignof.
        case CXCursor_LambdaExpr:  // Corps exécuté plus tard.
            return {};
        default: return originsOfChildren(expression);
    }
}

void TaintTracker::write(DeclKey variable, const Origins& origins) {
    checked_.erase(variable);  // Nouvelle valeur : le contrôle de l'ancienne ne vaut plus.
    variables_[variable].insert(origins.begin(), origins.end());
    written_[variable].insert(origins.begin(), origins.end());
}

void TaintTracker::writeReferences(CXCursor expression, const Origins& origins) {
    if (expression.kind == CXCursor_DeclRefExpr) {
        write(keyOf(clang_getCursorReferenced(expression)), origins);
    }
    for (const CXCursor child : childrenOf(expression)) writeReferences(child, origins);
}

void TaintTracker::recordSink(CXCursor where, FlowSink::Kind kind, std::string detail,
                              const Origins& origins) {
    if (origins.empty()) return;
    const bool isOutside = origins.contains(ValueOrigin{}) || origins.contains(launchOrigin());
    if (kind == FlowSink::Kind::Value && isOutside) {
        state_.addFact(FactKind::TaintedSink, where, std::move(detail));
    } else {
        state_.function.flow.sinks.push_back(
            {kind, state_.context.locate(where), std::move(detail), toVector(origins)});
    }
}

void TaintTracker::recordCall(CXCursor call, CXCursor callee,
                              const std::vector<CXCursor>& arguments) {
    FlowCall entry{usr(templateOrSelf(callee)), state_.context.locate(call), {}};
    for (const CXCursor argument : arguments) {
        entry.arguments.push_back(toVector(originsOf(argument)));
    }
    auto& calls = state_.function.flow.calls;
    const auto index = static_cast<unsigned>(calls.size());
    calls.push_back(std::move(entry));
    if (callee.kind != CXCursor_Constructor) calls_[expressionKey(call)] = index;

    const auto parameters = argumentsOf(callee);
    for (unsigned i = 0; i < std::min(arguments.size(), parameters.size()); ++i) {
        const DeclKey variable = isOutput(parameters[i]) ? variableOf(arguments[i]) : nullptr;
        if (variable != nullptr) write(variable, {{ValueOrigin::Kind::Output, index, i, {}}});
    }
}

void TaintTracker::checkSink(CXCursor call, const std::string& name,
                             const std::vector<CXCursor>& arguments) {
    const auto sink = findSink(call, name, state_.context.source());
    if (!sink) return;
    Origins consumed;
    for (const CXCursor argument : select(arguments, sink->arguments)) {
        // Un nombre ne peut contenir ni SQL, ni chemin, ni secret.
        const bool harmless =
            sink->kind != FlowSink::Kind::Value && isArithmetic(clang_getCursorType(argument));
        if (!harmless) consumed.merge(originsOf(argument));
    }
    recordSink(call, sink->kind, sink->detail, consumed);
}

void TaintTracker::appendTo(CXCursor target, const std::vector<CXCursor>& sources) {
    const DeclKey variable = variableOf(target);
    if (variable == nullptr) return;
    Origins origins;
    for (const CXCursor source : sources) {
        if (!isArithmetic(clang_getCursorType(source))) origins.merge(originsOf(source));
    }
    if (!origins.empty()) write(variable, origins);
}

void TaintTracker::propagate(CXCursor call, const std::string& name,
                             const std::vector<CXCursor>& arguments) {
    if (const ArgumentRange* copied = findCopy(name); copied != nullptr && !arguments.empty()) {
        appendTo(arguments[0], select(arguments, *copied));
    } else if (name == "append") {
        if (const auto object = receiverOf(call)) appendTo(*object, arguments);
    } else if (name == "operator=" && arguments.size() == 2) {
        const CXCursor target = strip(arguments[0]);
        if (target.kind == CXCursor_DeclRefExpr) {
            assign(clang_getCursorReferenced(target), arguments[1]);
        }
    } else if (name == "operator<<" && arguments.size() == 2 &&
               !isLogStream(state_.context.source().text(arguments[0]))) {
        CXCursor stream = strip(arguments[0]);
        while (stream.kind == CXCursor_CallExpr && spelling(stream) == "operator<<") {
            const auto operands = argumentsOf(stream);
            if (operands.empty()) return;
            stream = strip(operands[0]);
        }
        appendTo(stream, {arguments[1]});
    }
}

void TaintTracker::checkCall(CXCursor call, const std::string& name) {
    const auto arguments = argumentsOf(call);
    const CXCursor callee = clang_getCursorReferenced(call);
    if (clang_Cursor_isNull(callee) == 0 && isFunctionKind(callee.kind) &&
        state_.context.inProject(templateOrSelf(callee))) {
        recordCall(call, callee, arguments);
        // Les bibliothèques de base de données sont souvent livrées avec le projet.
        const auto sink = findSink(call, name, state_.context.source());
        if (sink && sink->kind == FlowSink::Kind::Query) checkSink(call, name, arguments);
        return;
    }
    checkSink(call, name, arguments);
    propagate(call, name, arguments);
    if (const ArgumentRange* source = findSource(name)) {
        for (const CXCursor argument : select(arguments, *source)) {
            writeReferences(argument, {ValueOrigin{}});
        }
    }
    if (name == "operator>>" && arguments.size() == 2) {
        const std::string_view stream = state_.context.source().text(arguments[0]);
        if (stream.starts_with("std::cin") || stream.starts_with("cin")) {
            writeReferences(arguments[1], {ValueOrigin{}});
        }
    }
}

void TaintTracker::checkIndex(CXCursor access, CXCursor index) {
    recordSink(access, FlowSink::Kind::Value,
               "indice « " + std::string(state_.context.source().text(index)) + " »",
               originsOf(index));
}

void TaintTracker::finish() {
    auto& outputs = state_.function.flow.outputs;
    for (const auto& [index, parameter] : parameters_) {
        const auto written = written_.find(keyOf(parameter));
        if (written == written_.end()) continue;
        written->second.erase({ValueOrigin::Kind::Parameter, 0, index, {}});
        if (written->second.empty()) continue;
        if (outputs.size() <= index) outputs.resize(index + 1);
        outputs[index] = toVector(written->second);
    }
}

}  // namespace dragon_eyes
