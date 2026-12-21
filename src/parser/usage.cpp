#include "parser/usage.hpp"

#include <algorithm>
#include <unordered_map>

#include "parser/expressions.hpp"

namespace dragon_eyes {

namespace {

const NameSet kReleasers{"free", "fclose", "realloc", "pclose", "_pclose"};
/// Fonctions qui utilisent un pointeur sans en prendre possession.
const NameSet kBorrowers{"memcpy",  "memmove", "memset", "memcmp",  "strcpy",  "strncpy",
                         "strcat",  "strncat", "strlen", "strcmp",  "strncmp", "strchr",
                         "strrchr", "strstr",  "printf", "fprintf", "sprintf", "snprintf",
                         "puts",    "fputs",   "fgets",  "fread",   "fwrite",  "scanf",
                         "fscanf",  "sscanf",  "fseek",  "ftell",   "rewind",  "feof",
                         "ferror",  "fflush",  "fgetc",  "fputc",   "getc",    "putc",
                         "atoi",    "atof",    "strtol", "strtod",  "assert",  "operator<<"};
const NameSet kMovers{"move", "forward", "swap"};

/// Remontée depuis la variable vers les expressions qui la contiennent.
struct Walk {
    const TuContext& context;
    CXCursor reference;
    CXCursor child;           ///< Sous-expression d'où l'on vient.
    bool ownsPointer = true;  ///< Faux dès qu'on lit *à travers* le pointeur.
    Usage usage;
};

/// Chaque étape renvoie vrai s'il faut continuer à remonter.
using Step = bool (*)(Walk&, CXCursor);

bool isFirstChild(CXCursor parent, CXCursor child) {
    const auto children = childrenOf(parent);
    return !children.empty() && clang_equalCursors(children.front(), child) != 0;
}

bool passThrough(Walk&, CXCursor) {
    return true;
}
bool stop(Walk&, CXCursor) {
    return false;
}

bool escape(Walk& walk, CXCursor) {
    walk.usage.escaped = walk.ownsPointer;
    return false;
}

bool deletion(Walk& walk, CXCursor) {
    walk.usage.freed = walk.ownsPointer;
    return false;
}

bool returned(Walk& walk, CXCursor parent) {
    walk.usage.mutated = true;  // Renvoyer une copie locale bénéficie du déplacement.
    return escape(walk, parent);
}

bool memberAccess(Walk& walk, CXCursor parent) {
    const CXCursor member = clang_getCursorReferenced(parent);
    walk.ownsPointer = false;
    if (member.kind == CXCursor_FieldDecl) return true;
    walk.usage.mutated = clang_CXXMethod_isConst(member) == 0;
    walk.usage.compared = true;  // Appel de méthode : la valeur est examinée.
    return false;
}

bool arrayAccess(Walk& walk, CXCursor parent) {
    if (!isFirstChild(parent, walk.child)) return false;
    walk.ownsPointer = false;
    return true;
}

bool unaryOperator(Walk& walk, CXCursor parent) {
    const auto op = clang_getCursorUnaryOperatorKind(parent);
    if (op == CXUnaryOperator_Deref) {
        walk.ownsPointer = false;
        return true;
    }
    if (op == CXUnaryOperator_AddrOf) {
        walk.usage.mutated = true;
        return escape(walk, parent);
    }
    walk.usage.mutated = op >= CXUnaryOperator_PostInc && op <= CXUnaryOperator_PreDec;
    return false;
}

bool isNullLiteral(std::string_view text) {
    return text == "nullptr" || text == "NULL" || text == "0";
}

bool binaryOperator(Walk& walk, CXCursor parent) {
    const auto op = clang_getCursorBinaryOperatorKind(parent);
    const bool isLeft = isFirstChild(parent, walk.child);
    if (op >= CXBinaryOperator_Assign && op <= CXBinaryOperator_OrAssign) {
        walk.usage.mutated = isLeft;
        walk.usage.escaped = !isLeft && walk.ownsPointer;
        return false;
    }
    if (op >= CXBinaryOperator_LT && op <= CXBinaryOperator_NE) {
        const auto operands = childrenOf(parent);
        const CXCursor other = isLeft ? operands.back() : operands.front();
        walk.usage.compared = !isNullLiteral(walk.context.source().text(strip(other)));
        return false;
    }
    // Arithmétique : la valeur continue de circuler.
    return op != CXBinaryOperator_LAnd && op != CXBinaryOperator_LOr;
}

bool callArgument(Walk& walk, CXCursor parent) {
    const std::string name = simpleName(parent);
    // Sans conversion intermédiaire, l'argument est lié à une référence non constante.
    const bool direct = clang_equalCursors(walk.child, walk.reference) != 0;
    walk.usage.mutated = direct || kMovers.contains(name);
    walk.usage.compared = true;
    walk.usage.freed = walk.ownsPointer && kReleasers.contains(name);
    walk.usage.escaped = walk.ownsPointer && !walk.usage.freed && !kBorrowers.contains(name);
    return false;
}

bool conditionalOperator(Walk& walk, CXCursor parent) {
    return !isFirstChild(parent, walk.child);
}

bool initializer(Walk& walk, CXCursor parent) {
    const CXType type = clang_getCursorType(parent);
    walk.usage.mutated = type.kind == CXType_LValueReference &&
                         clang_isConstQualifiedType(clang_getPointeeType(type)) == 0;
    return escape(walk, parent);
}

Step stepFor(CXCursorKind kind) {
    static const std::unordered_map<int, Step> steps{
        {CXCursor_UnexposedExpr, passThrough},
        {CXCursor_ParenExpr, passThrough},
        {CXCursor_CStyleCastExpr, passThrough},
        {CXCursor_CXXStaticCastExpr, passThrough},
        {CXCursor_CXXReinterpretCastExpr, passThrough},
        {CXCursor_CXXConstCastExpr, passThrough},
        {CXCursor_CXXDeleteExpr, deletion},
        {CXCursor_MemberRefExpr, memberAccess},
        {CXCursor_ArraySubscriptExpr, arrayAccess},
        {CXCursor_UnaryOperator, unaryOperator},
        {CXCursor_BinaryOperator, binaryOperator},
        {CXCursor_CompoundAssignOperator, binaryOperator},
        {CXCursor_CallExpr, callArgument},
        {CXCursor_ConditionalOperator, conditionalOperator},
        {CXCursor_VarDecl, initializer},
        {CXCursor_ReturnStmt, returned},
        {CXCursor_IfStmt, stop},
        {CXCursor_WhileStmt, stop},
        {CXCursor_ForStmt, stop},
        {CXCursor_DoStmt, stop},
        {CXCursor_SwitchStmt, stop},
        {CXCursor_CXXForRangeStmt, stop},
        {CXCursor_CompoundStmt, stop},
    };
    const auto step = steps.find(kind);
    return step == steps.end() ? escape : step->second;
}

}  // namespace

Usage classifyUsage(CXCursor reference, const std::vector<CXCursor>& ancestors,
                    const TuContext& context) {
    Walk walk{context, reference, reference, true, {}};
    for (auto parent = ancestors.rbegin(); parent != ancestors.rend(); ++parent) {
        if (!stepFor(parent->kind)(walk, *parent)) break;
        walk.child = *parent;
    }
    return walk.usage;
}

bool isStatement(std::span<const CXCursor> ancestors, bool inCondition) {
    const auto parent = std::ranges::find_if_not(
        ancestors.rbegin(), ancestors.rend(),
        [](CXCursor ancestor) { return ancestor.kind == CXCursor_UnexposedExpr; });
    if (parent == ancestors.rend()) return false;
    switch (parent->kind) {
        case CXCursor_CompoundStmt:
        case CXCursor_CaseStmt:
        case CXCursor_DefaultStmt: return true;
        case CXCursor_IfStmt:
        case CXCursor_ForStmt:
        case CXCursor_WhileStmt:
        case CXCursor_DoStmt:
        case CXCursor_CXXForRangeStmt: return !inCondition;
        default: return false;
    }
}

bool isPlainWrite(CXCursor reference, std::span<const CXCursor> ancestors, bool inCondition) {
    const auto parent =
        std::ranges::find_if_not(ancestors.rbegin(), ancestors.rend(), [](CXCursor ancestor) {
            return ancestor.kind == CXCursor_UnexposedExpr || ancestor.kind == CXCursor_ParenExpr;
        });
    if (parent == ancestors.rend()) return false;
    bool writes = false;
    if (parent->kind == CXCursor_UnaryOperator) {
        const auto op = clang_getCursorUnaryOperatorKind(*parent);
        writes = op >= CXUnaryOperator_PostInc && op <= CXUnaryOperator_PreDec;
    } else if (parent->kind == CXCursor_CompoundAssignOperator ||
               (parent->kind == CXCursor_BinaryOperator &&
                clang_getCursorBinaryOperatorKind(*parent) == CXBinaryOperator_Assign)) {
        const auto operands = childrenOf(*parent);
        writes = !operands.empty() && clang_equalCursors(strip(operands[0]), reference) != 0;
    } else if (parent->kind == CXCursor_CallExpr && spelling(*parent) == "operator=") {
        const auto operands = argumentsOf(*parent);
        writes = !operands.empty() && clang_equalCursors(strip(operands[0]), reference) != 0;
    }
    const auto above = static_cast<std::size_t>(ancestors.rend() - parent) - 1;
    return writes && isStatement(ancestors.first(above), inCondition);
}

}  // namespace dragon_eyes
