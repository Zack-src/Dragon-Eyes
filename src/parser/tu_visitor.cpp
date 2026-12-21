#include "parser/tu_visitor.hpp"

#include <algorithm>
#include <functional>
#include <optional>
#include <regex>

#include "parser/body_analyzer.hpp"
#include "parser/expressions.hpp"
#include "util/files.hpp"

namespace dragon_eyes {

namespace {

/// Vrai si la fonction peut servir sans qu'aucun appel ne soit visible dans le projet.
/// `__attribute__((constructor))` et semblables : appelée par le système, jamais par le code.
bool isCalledBySystem(CXCursor function, TuContext& context) {
    return std::ranges::any_of(childrenOf(function), [&](CXCursor child) {
        if (clang_isAttribute(child.kind) == 0) return false;
        const std::string_view text = context.source().text(child);
        return text.find("constructor") != std::string_view::npos ||
               text.find("destructor") != std::string_view::npos || text == "used";
    });
}

bool isReachableFromOutside(CXCursor function, TuContext& context) {
    if (isCalledBySystem(function, context)) return true;
    CXCursor* overridden = nullptr;
    unsigned count = 0;
    clang_getOverriddenCursors(function, &overridden, &count);
    clang_disposeOverriddenCursors(overridden);
    if (count > 0 || context.macros().covers(function)) return true;
    for (const CXCursor child : childrenOf(function)) {
        const bool exported = child.kind == CXCursor_DLLExport ||
                              child.kind == CXCursor_VisibilityAttr ||
                              child.kind == CXCursor_AnnotateAttr;
        if (exported) return true;
    }
    // extern "C" : souvent appelée depuis un autre langage ou par dlsym().
    for (CXCursor parent = clang_getCursorLexicalParent(function);
         clang_Cursor_isNull(parent) == 0 && clang_isTranslationUnit(parent.kind) == 0 &&
         clang_isInvalid(parent.kind) == 0;
         parent = clang_getCursorLexicalParent(parent)) {
        if (parent.kind != CXCursor_LinkageSpec) continue;
        if (context.source().text(parent).starts_with("extern \"C\"")) return true;
    }
    return false;
}

/// Constructeur de déplacement qui peut lever une exception, dans une classe copiable : en
/// grandissant, std::vector préférera copier. Sans copie possible, il déplace malgré tout.
std::optional<CXCursor> throwingMove(CXCursor type) {
    std::optional<CXCursor> move;
    bool copyable = false;
    for (const CXCursor child : childrenOf(type)) {
        const bool deleted = clang_CXXMethod_isDeleted(child) != 0;
        copyable |= clang_CXXConstructor_isCopyConstructor(child) != 0 && !deleted;
        // Pour `= default`, le compilateur déduit noexcept lui-même.
        const bool handwritten = !deleted && clang_CXXMethod_isDefaulted(child) == 0;
        if (handwritten && clang_CXXConstructor_isMoveConstructor(child) != 0 &&
            clang_getCursorExceptionSpecificationType(child) ==
                CXCursor_ExceptionSpecificationKind_None) {
            move = child;
        }
    }
    return copyable ? move : std::nullopt;
}

long long alignUp(long long offset, long long alignment) {
    return (offset + alignment - 1) / alignment * alignment;
}

bool isLayoutAttribute(CXCursor cursor) {
    return cursor.kind == CXCursor_AlignedAttr || cursor.kind == CXCursor_PackedAttr;
}

/// Taille de la classe, et celle qu'elle aurait avec ses champs triés par alignement.
void measureLayout(CXCursor cursor, ClassInfo& info) {
    const CXType type = clang_getCursorType(cursor);
    const long long size = clang_Type_getSizeOf(type);
    const long long alignment = clang_Type_getAlignOf(type);
    if (info.isTemplate || info.kind == "union" || size <= 0 || alignment <= 0) return;

    long long offset = -1;  // Début des champs, après classes de base et table virtuelle.
    std::vector<std::pair<long long, long long>> fields;  // Alignement, taille.
    for (const CXCursor child : childrenOf(cursor)) {
        if (isLayoutAttribute(child)) return;
        if (child.kind != CXCursor_FieldDecl) continue;
        const CXType fieldType = clang_getCursorType(child);
        fields.emplace_back(clang_Type_getAlignOf(fieldType), clang_Type_getSizeOf(fieldType));
        const bool imposed = clang_Cursor_isBitField(child) != 0 ||
                             std::ranges::any_of(childrenOf(child), isLayoutAttribute);
        if (imposed || fields.back().first <= 0 || fields.back().second < 0) return;
        constexpr long long kBits = 8;
        if (offset < 0) offset = clang_Cursor_getOffsetOfField(child) / kBits;
    }
    if (offset < 0) return;
    std::ranges::sort(fields, std::greater{});
    for (const auto& [fieldAlignment, fieldSize] : fields) {
        offset = alignUp(offset, fieldAlignment) + fieldSize;
    }
    info.size = static_cast<unsigned>(size);
    info.packedSize = static_cast<unsigned>(std::min(size, alignUp(offset, alignment)));
}

}  // namespace

TuResult TuVisitor::run() {
    const auto top = childrenOf(clang_getTranslationUnitCursor(context_.unit()));
    // Les macros d'abord : le parcours des corps a besoin de leurs emplacements.
    for (const CXCursor cursor : top) {
        if (clang_isPreprocessing(cursor.kind) == 0) continue;
        if (cursor.kind == CXCursor_InclusionDirective) usage_.inclusion(cursor);
        if (context_.inProject(cursor)) preprocessing(cursor);
    }
    for (const CXCursor cursor : top) {
        if (clang_isPreprocessing(cursor.kind) == 0 && context_.inProject(cursor)) {
            usage_.visit(cursor);
            declaration(cursor);
        }
    }
    diagnostics();
    // Avec une erreur, des symboles manquent à l'AST : on ne peut rien conclure.
    if (result_.errors == 0) usage_.markUnused(top, result_.includes);
    result_.visitedFiles = context_.visitedFiles();
    return std::move(result_);
}

void TuVisitor::fileFact(FactKind kind, CXCursor cursor, std::string detail) {
    const Location location = context_.locate(cursor);
    result_.facts[location.file].push_back({kind, location, std::move(detail), 0});
}

void TuVisitor::preprocessing(CXCursor cursor) {
    if (cursor.kind == CXCursor_MacroExpansion) {
        context_.macros().add(cursor);
        usage_.visit(cursor);
        if (context_.isCpp() && spelling(cursor) == "NULL") {
            fileFact(FactKind::NullMacro, cursor, {});
        }
    } else if (cursor.kind == CXCursor_InclusionDirective) {
        const Location location = context_.locate(cursor);
        Include include;
        include.spelling = spelling(cursor);
        include.line = location.line;
        include.system = context_.source().text(cursor).find('<') != std::string_view::npos;
        if (const CXFile target = clang_getIncludedFile(cursor)) {
            include.target = context_.projectPath(target);
        }
        result_.includes[location.file].push_back(std::move(include));
    }
}

void TuVisitor::declaration(CXCursor cursor) {
    if (isFunctionKind(cursor.kind)) {
        functionDeclaration(cursor);
    } else if (isClassKind(cursor.kind)) {
        classDeclaration(cursor);
    } else if (cursor.kind == CXCursor_VarDecl) {
        globalVariable(cursor);
    } else if (cursor.kind == CXCursor_TypedefDecl) {
        if (context_.isCpp() && context_.source().text(cursor).starts_with("typedef")) {
            fileFact(FactKind::Typedef, cursor, spelling(cursor));
        }
    } else if (cursor.kind == CXCursor_UsingDirective) {
        if (isHeaderFile(fromUtf8(context_.locate(cursor).file))) {
            fileFact(FactKind::UsingNamespaceInHeader, cursor, {});
        }
    } else if (cursor.kind == CXCursor_Namespace || cursor.kind == CXCursor_LinkageSpec ||
               cursor.kind == CXCursor_UnexposedDecl) {
        for (const CXCursor child : childrenOf(cursor)) declaration(child);
    }
}

void TuVisitor::functionDeclaration(CXCursor cursor) {
    FunctionInfo info;
    info.name = spelling(cursor);
    info.location = context_.locate(cursor);
    info.id = usr(cursor);
    if (info.id.empty() || info.location.file.empty()) return;
    const CXCursor parent = clang_getCursorSemanticParent(cursor);
    if (isClassKind(parent.kind)) info.classId = usr(parent);
    // Chaque exécutable d'une solution a son propre main().
    if (info.name == "main" && info.classId.empty()) info.id += "@" + info.location.file;

    info.isDefinition = clang_isCursorDefinition(cursor) != 0;
    const auto known = functionIndex_.find(info.id);
    if (known != functionIndex_.end() &&
        (result_.functions[known->second].isDefinition || !info.isDefinition)) {
        return;
    }

    const CXSourceRange extent = clang_getCursorExtent(cursor);
    const Position start = positionOf(clang_getRangeStart(extent));
    const Position end = positionOf(clang_getRangeEnd(extent));
    info.qualifiedName = qualifiedName(cursor);
    info.signature = take(clang_getCursorDisplayName(cursor));
    info.endLine = end.line;
    info.startOffset = start.offset;
    info.endOffset = end.offset;
    const CXCursorKind kind = cursor.kind == CXCursor_FunctionTemplate
                                  ? clang_getTemplateCursorKind(cursor)
                                  : cursor.kind;
    info.isTemplate = cursor.kind == CXCursor_FunctionTemplate;
    info.isConstructor = kind == CXCursor_Constructor;
    info.isDestructor = kind == CXCursor_Destructor;
    info.isVirtual = clang_CXXMethod_isVirtual(cursor) != 0;
    info.isStatic = clang_Cursor_getStorageClass(cursor) == CX_SC_Static;
    for (const CXCursor child : childrenOf(cursor)) {
        if (child.kind == CXCursor_ParmDecl) {
            info.parameters.push_back({spelling(child), typeName(clang_getCursorType(child))});
        }
    }
    info.metrics.lines = end.line - start.line + 1;
    info.isReachableFromOutside = isReachableFromOutside(cursor, context_);

    if (info.isDefinition) {
        BodyAnalyzer analyzer(context_, info);
        analyzer.run(cursor);
        for (const CXCursor local : analyzer.localClasses()) classDeclaration(local);
    }
    // Les classes locales ont pu agrandir l'index : on cherche de nouveau.
    const auto [slot, inserted] = functionIndex_.try_emplace(info.id, result_.functions.size());
    if (inserted) {
        result_.functions.push_back(std::move(info));
    } else {
        result_.functions[slot->second] = std::move(info);
    }
}

void TuVisitor::mentionFunctions(CXCursor expression) {
    const CXCursor target = clang_getCursorReferenced(expression);
    if (clang_Cursor_isNull(target) == 0 && isFunctionKind(target.kind)) {
        const CXCursor generic = templateOrSelf(target);
        if (context_.inProject(generic)) {
            result_.references[context_.locate(expression).file].insert(usr(generic));
        }
    }
    for (const CXCursor child : childrenOf(expression)) mentionFunctions(child);
}

void TuVisitor::field(CXCursor cursor, ClassInfo& info) {
    mentionFunctions(cursor);  // Initialiseur par défaut.
    Field entry;
    entry.id = usr(cursor);
    entry.name = spelling(cursor);
    const CXType type = clang_getCursorType(cursor);
    entry.type = typeName(type);
    const CXType canonical = clang_getCanonicalType(type);
    entry.isRawPointer = canonical.kind == CXType_Pointer;
    entry.location = context_.locate(cursor);
    entry.isPrivate = clang_getCXXAccessSpecifier(cursor) == CX_CXXPrivate;
    const bool isMarked =
        context_.source().text(cursor).find("maybe_unused") != std::string_view::npos ||
        std::ranges::any_of(childrenOf(cursor),
                            [](CXCursor child) { return clang_isAttribute(child.kind) != 0; });
    entry.isPlainValue = (entry.isRawPointer || isArithmetic(type) || isText(type)) &&
                         canonical.kind != CXType_LValueReference && !isMarked &&
                         clang_isVolatileQualifiedType(canonical) == 0;
    // La classe visée est mentionnée telle quelle, ou en argument d'un conteneur.
    for (const CXCursor child : childrenOf(cursor)) {
        if (child.kind != CXCursor_TypeRef) continue;
        const CXCursor target =
            clang_getTypeDeclaration(clang_getCanonicalType(clang_getCursorType(child)));
        if (isClassKind(target.kind) && context_.inProject(target)) {
            entry.classId = usr(templateOrSelf(target));
            break;
        }
    }
    info.fields.push_back(std::move(entry));
}

void TuVisitor::classMember(CXCursor cursor, ClassInfo& info) {
    if (cursor.kind == CXCursor_CXXBaseSpecifier) {
        baseClass(cursor, info);
    } else if (cursor.kind == CXCursor_FieldDecl) {
        field(cursor, info);
    } else if (cursor.kind == CXCursor_FriendDecl) {
        const std::string_view text = context_.source().text(cursor);
        info.hasDefaultedComparison |= text.find("operator") != std::string_view::npos &&
                                       text.find("default") != std::string_view::npos;
    } else if (isFunctionKind(cursor.kind)) {
        method(cursor, info);
    } else if (cursor.kind == CXCursor_VarDecl) {
        globalVariable(cursor);
    } else if (isClassKind(cursor.kind)) {
        classDeclaration(cursor);
    }
}

void TuVisitor::baseClass(CXCursor cursor, ClassInfo& info) {
    const CXType type = clang_getCursorType(cursor);
    const CXCursor base = clang_getTypeDeclaration(clang_getCanonicalType(type));
    const bool internal = context_.inProject(base);
    info.bases.push_back({internal ? usr(templateOrSelf(base)) : std::string{}, typeName(type),
                          clang_isVirtualBase(cursor) != 0});
    // Un destructeur virtuel hérité suffit.
    const auto members = childrenOf(base);
    info.hasVirtualDestructor |= std::ranges::any_of(members, [](CXCursor member) {
        return member.kind == CXCursor_Destructor && clang_CXXMethod_isVirtual(member) != 0;
    });
}

void TuVisitor::method(CXCursor cursor, ClassInfo& info) {
    const bool isVirtual = clang_CXXMethod_isVirtual(cursor) != 0;
    // `= delete` interdit une opération : ce n'est pas une méthode de plus.
    if (clang_CXXMethod_isDeleted(cursor) == 0) info.methodIds.push_back(usr(cursor));
    info.hasVirtualMethods |= isVirtual;
    if (cursor.kind == CXCursor_Destructor) {
        info.hasDestructor = true;
        info.hasVirtualDestructor |= isVirtual;
        info.hasNonPublicDestructor = clang_getCXXAccessSpecifier(cursor) != CX_CXXPublic;
    }
    const std::string name = spelling(cursor);
    info.hasDefaultedComparison |=
        (name == "operator==" || name == "operator<=>") && clang_CXXMethod_isDefaulted(cursor) != 0;
    info.hasCopyConstructor |= clang_CXXConstructor_isCopyConstructor(cursor) != 0;
    info.hasCopyAssignment |= clang_CXXMethod_isCopyAssignmentOperator(cursor) != 0;
    functionDeclaration(cursor);
}

void TuVisitor::classDeclaration(CXCursor cursor) {
    if (clang_isCursorDefinition(cursor) == 0) return;
    ClassInfo info;
    info.id = usr(cursor);
    info.location = context_.locate(cursor);
    if (info.id.empty() || info.location.file.empty() || !seenClasses_.insert(info.id).second) {
        return;
    }
    info.name = clang_Cursor_isAnonymous(cursor) != 0 ? "(anonyme)" : spelling(cursor);
    info.qualifiedName = info.name == "(anonyme)" ? info.name : qualifiedName(cursor);
    info.isTemplate = cursor.kind == CXCursor_ClassTemplate ||
                      cursor.kind == CXCursor_ClassTemplatePartialSpecialization;
    const CXCursorKind kind = info.isTemplate ? clang_getTemplateCursorKind(cursor) : cursor.kind;
    info.kind = kind == CXCursor_StructDecl  ? "struct"
                : kind == CXCursor_UnionDecl ? "union"
                                             : "class";
    info.isAbstract = clang_CXXRecord_isAbstract(cursor) != 0;
    info.endLine = positionOf(clang_getRangeEnd(clang_getCursorExtent(cursor))).line;

    for (const CXCursor child : childrenOf(cursor)) classMember(child, info);
    measureLayout(cursor, info);
    if (const auto move = throwingMove(cursor)) {
        fileFact(FactKind::ThrowingMove, *move, info.name);
    }
    result_.classes.push_back(std::move(info));
}

void TuVisitor::globalVariable(CXCursor cursor) {
    if (!isGlobalVariable(cursor)) return;
    mentionFunctions(cursor);
    GlobalInfo info;
    info.id = usr(cursor);
    info.location = context_.locate(cursor);
    if (info.id.empty() || info.location.file.empty()) return;
    info.name = spelling(cursor);
    info.qualifiedName = qualifiedName(cursor);
    CXType type = clang_getCursorType(cursor);
    info.type = typeName(type);
    while (clang_getArrayElementType(type).kind != CXType_Invalid) {
        type = clang_getArrayElementType(type);
    }
    info.isConst = clang_isConstQualifiedType(clang_getCanonicalType(type)) != 0;
    info.isStatic = clang_getCursorLinkage(cursor) == CXLinkage_Internal;
    const auto [slot, inserted] = globalIndex_.try_emplace(info.id, result_.globals.size());
    if (inserted) {
        result_.globals.push_back(std::move(info));
    } else if (clang_isCursorDefinition(cursor) != 0) {
        result_.globals[slot->second] = std::move(info);  // Préférée à la déclaration extern.
    }
}

void TuVisitor::diagnostics() {
    static const std::regex missing("'([^']+)' file not found");
    const unsigned count = clang_getNumDiagnostics(context_.unit());
    for (unsigned i = 0; i < count; ++i) {
        CXDiagnostic diagnostic = clang_getDiagnostic(context_.unit(), i);
        const CXDiagnosticSeverity severity = clang_getDiagnosticSeverity(diagnostic);
        CompilerDiagnostic entry;
        entry.location = context_.locate(clang_getDiagnosticLocation(diagnostic));
        entry.message = take(clang_getDiagnosticSpelling(diagnostic));
        entry.flag = take(clang_getDiagnosticOption(diagnostic, nullptr));
        entry.isError = severity >= CXDiagnostic_Error;
        clang_disposeDiagnostic(diagnostic);

        // « <fichier> » trouvé à côté de l'appelant : clang s'en plaint, mais le lit.
        const bool recovered = entry.message.find("with <angled> include") != std::string::npos;
        if (entry.isError && !recovered) {
            ++result_.errors;
            if (result_.firstError.empty()) {
                result_.firstError = entry.location.file + ":" +
                                     std::to_string(entry.location.line) + " : " + entry.message;
            }
            std::smatch match;
            if (!entry.location.file.empty() && std::regex_search(entry.message, match, missing)) {
                result_.includes[entry.location.file].push_back(
                    {match[1], {}, entry.location.line, false, false});
            }
        } else if (severity == CXDiagnostic_Warning && !entry.location.file.empty()) {
            result_.diagnostics.push_back(std::move(entry));
        }
    }
    if (result_.errors == 0) return;
    // Un code mal compris donne des types faux : « a<b, c>(d) » devient un opérateur virgule.
    std::erase_if(result_.diagnostics, [](const CompilerDiagnostic& d) {
        return d.flag == "-Wunused-value" || d.flag == "-Wshorten-64-to-32";
    });
}

}  // namespace dragon_eyes
