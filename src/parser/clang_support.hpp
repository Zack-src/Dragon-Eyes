// Petite couche C++ au-dessus de l'API C de libclang.
#pragma once

#include <clang-c/Index.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "dragon_eyes/model.hpp"
#include "project/config.hpp"

namespace dragon_eyes {

std::string take(CXString text);  ///< Copie puis libère.
std::string spelling(CXCursor cursor);
std::string usr(CXCursor cursor);
std::string typeName(CXType type);
std::vector<CXCursor> childrenOf(CXCursor cursor);

/// Retire parenthèses et conversions implicites autour d'une expression.
CXCursor strip(CXCursor cursor);

/// Nom qualifié, sans les espaces de noms internes (`std::__1::`) ni anonymes.
std::string qualifiedName(CXCursor cursor);

/// Ramène une instance de template (fonction ou méthode) à sa définition générique.
CXCursor templateOrSelf(CXCursor cursor);

bool isClassKind(CXCursorKind kind);
bool isFunctionKind(CXCursorKind kind);

/// Identité d'une déclaration à l'intérieur d'une unité de traduction.
using DeclKey = const void*;
inline DeclKey keyOf(CXCursor declaration) {
    return declaration.data[0];
}

struct Position {
    CXFile file = nullptr;
    unsigned line = 0;
    unsigned column = 0;
    unsigned offset = 0;
};
Position positionOf(CXSourceLocation location);

/// Texte source d'une unité de traduction.
class SourceText {
public:
    explicit SourceText(CXTranslationUnit unit) : unit_(unit) {}

    /// Texte couvert par un curseur.
    std::string_view text(CXCursor cursor) const;
    std::string_view textBetween(CXFile file, unsigned start, unsigned end) const;

private:
    CXTranslationUnit unit_;
};

/// Zones issues d'une macro : leur style n'est pas du fait de l'utilisateur.
class MacroRanges {
public:
    void add(CXCursor expansion);
    bool covers(CXCursor cursor) const;

private:
    std::unordered_map<CXFile, std::vector<std::pair<unsigned, unsigned>>> ranges_;
};

/// Correspondance entre une unité de traduction et les fichiers du projet analysé.
class TuContext {
public:
    TuContext(CXTranslationUnit unit, const std::filesystem::path& root, const Config& config,
              bool isCpp)
        : unit_(unit), source_(unit), root_(root), config_(config), isCpp_(isCpp) {}

    CXTranslationUnit unit() const { return unit_; }
    bool isCpp() const { return isCpp_; }
    const std::filesystem::path& root() const { return root_; }
    const SourceText& source() const { return source_; }
    MacroRanges& macros() { return macros_; }

    /// Chemin relatif dans le projet, vide si le fichier n'en fait pas partie.
    const std::string& projectPath(CXFile file);
    bool inProject(CXCursor cursor);

    Location locate(CXSourceLocation location);
    Location locate(CXCursor cursor) { return locate(clang_getCursorLocation(cursor)); }

    /// Fichiers du projet rencontrés dans cette unité.
    const std::unordered_set<std::string>& visitedFiles() const { return visited_; }

private:
    CXTranslationUnit unit_;
    SourceText source_;
    MacroRanges macros_;
    const std::filesystem::path& root_;
    const Config& config_;
    bool isCpp_;
    std::unordered_map<CXFile, std::string> paths_;
    std::unordered_set<std::string> visited_;
};

}  // namespace dragon_eyes
