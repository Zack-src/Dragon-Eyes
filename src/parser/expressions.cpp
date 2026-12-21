#include "parser/expressions.hpp"

#include <algorithm>

namespace dragon_eyes {

namespace {

constexpr std::string_view kHeavyTypes[] = {"std::basic_regex",
                                            "std::basic_stringstream",
                                            "std::basic_ostringstream",
                                            "std::basic_istringstream",
                                            "std::random_device",
                                            "std::mersenne_twister_engine",
                                            "std::locale"};
constexpr std::string_view kCopyHeavyTypes[] = {
    "std::basic_string<",  "std::vector<", "std::map<",   "std::unordered_map<", "std::set<",
    "std::unordered_set<", "std::list<",   "std::deque<", "std::multimap<",      "std::multiset<"};

template <std::size_t N>
bool startsWithAny(const std::string& name, const std::string_view (&prefixes)[N]) {
    return std::ranges::any_of(prefixes, [&](auto prefix) { return name.starts_with(prefix); });
}

bool isRecord(CXType type) {
    return clang_getCanonicalType(type).kind == CXType_Record;
}

}  // namespace

std::string simpleName(CXCursor call) {
    std::string name = spelling(call);
    constexpr std::string_view builtin = "__builtin_";
    if (name.starts_with(builtin)) name.erase(0, builtin.size());
    return name;
}

std::vector<CXCursor> argumentsOf(CXCursor call) {
    std::vector<CXCursor> arguments;
    const int count = clang_Cursor_getNumArguments(call);  // -1 si ce n'est pas un appel.
    if (count > 0) arguments.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        arguments.push_back(clang_Cursor_getArgument(call, static_cast<unsigned>(i)));
    }
    return arguments;
}

std::optional<CXCursor> receiverOf(CXCursor call) {
    const auto children = childrenOf(call);
    if (children.empty() || children[0].kind != CXCursor_MemberRefExpr) return std::nullopt;
    const auto object = childrenOf(children[0]);
    if (object.empty()) return std::nullopt;
    return object.front();
}

std::string plainTypeName(CXType type) {
    std::string name = typeName(clang_getCanonicalType(type));
    for (const std::string_view prefix : {"const ", "class ", "struct "}) {
        if (name.starts_with(prefix)) name.erase(0, prefix.size());
    }
    for (const std::string_view hidden : {"__cxx11::", "__1::"}) {
        for (auto at = name.find(hidden); at != std::string::npos; at = name.find(hidden)) {
            name.erase(at, hidden.size());
        }
    }
    return name;
}

bool isText(CXType type) {
    type = clang_getCanonicalType(clang_getNonReferenceType(type));
    CXType character;
    if (type.kind == CXType_Pointer) {
        character = clang_getCanonicalType(clang_getPointeeType(type));
    } else if (clang_getArrayElementType(type).kind != CXType_Invalid) {
        character = clang_getCanonicalType(clang_getArrayElementType(type));
    } else {
        const std::string name = plainTypeName(type);
        return name.starts_with("std::basic_string<") ||
               name.starts_with("std::basic_string_view<") || name == "QString";
    }
    return character.kind == CXType_Char_S || character.kind == CXType_Char_U ||
           character.kind == CXType_UChar || character.kind == CXType_WChar;
}

bool isArithmetic(CXType type) {
    const CXTypeKind kind = clang_getCanonicalType(clang_getNonReferenceType(type)).kind;
    return (kind >= CXType_Bool && kind <= CXType_LongDouble) || kind == CXType_Enum;
}

bool isMapType(CXType type) {
    return plainTypeName(type).find("map<") != std::string::npos;
}

bool isExpensiveToCopy(CXType type) {
    if (!isRecord(type)) return false;
    const std::string name = plainTypeName(type);
    if (startsWithAny(name, kCopyHeavyTypes)) return true;
    constexpr long long kLargeObject = 64;
    return !name.starts_with("std::") &&
           clang_Type_getSizeOf(clang_getCanonicalType(type)) > kLargeObject;
}

bool isExpensiveToBuild(CXType type) {
    return isRecord(type) && startsWithAny(plainTypeName(type), kHeavyTypes);
}

bool isGlobalVariable(CXCursor declaration) {
    if (declaration.kind != CXCursor_VarDecl) return false;
    const CXCursorKind parent = clang_getCursorSemanticParent(declaration).kind;
    return clang_isTranslationUnit(parent) != 0 || parent == CXCursor_Namespace ||
           parent == CXCursor_LinkageSpec || parent == CXCursor_UnexposedDecl ||
           isClassKind(parent);
}

bool refersTo(CXCursor expression, DeclKey variable) {
    expression = strip(expression);
    return variable != nullptr && expression.kind == CXCursor_DeclRefExpr &&
           keyOf(clang_getCursorReferenced(expression)) == variable;
}

}  // namespace dragon_eyes
