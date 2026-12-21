// Repère les inclusions dont rien ne sert.
//
// Une inclusion est utile si elle est, pour au moins un symbole employé par le fichier, le chemin
// le plus court vers l'en-tête qui le déclare. <regex> inclut <vector>, mais ne justifie pas sa
// présence dans un fichier qui n'emploie que std::vector et inclut déjà <vector>.
#pragma once

#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "parser/clang_support.hpp"

namespace dragon_eyes {

class IncludeUsage {
public:
    explicit IncludeUsage(TuContext& context) : context_(context) {}

    /// Toute directive de l'unité, y compris dans les en-têtes système.
    void inclusion(CXCursor directive);

    /// Déclaration ou expansion de macro située dans un fichier du projet.
    void visit(CXCursor top);

    /// `top` : curseurs de premier niveau de l'unité.
    void markUnused(const std::vector<CXCursor>& top,
                    std::map<std::string, std::vector<Include>>& includes);

private:
    using FileId = std::size_t;
    static constexpr FileId kUnknown = 0;

    struct Directive {
        FileId from = kUnknown;
        FileId target = kUnknown;
        std::string path;
        unsigned line = 0;
    };

    FileId idOf(CXFile file);
    FileId fileOf(CXCursor declaration);
    void use(FileId user, CXCursor declaration);
    void useType(FileId user, CXCursor declaration);
    void declare(CXCursor declaration);
    void useConditions(const std::vector<CXCursor>& top);
    std::unordered_map<FileId, std::size_t> distancesFrom(const Directive& directive) const;
    std::vector<bool> usedDirectives(const std::vector<const Directive*>& directives);
    void markFile(const std::vector<const Directive*>& directives, std::vector<Include>& includes);
    bool isKeptOnPurpose(const Directive& directive, const Include& include) const;

    TuContext& context_;
    std::unordered_map<CXFile, FileId> ids_;
    std::map<std::string, FileId> paths_;
    std::unordered_map<FileId, std::vector<FileId>> included_;
    std::unordered_map<FileId, std::unordered_set<FileId>> needs_;
    std::unordered_map<FileId, std::unordered_set<DeclKey>> seen_;
    std::unordered_set<FileId>
        declaring_;  ///< Fichiers qui contiennent autre chose que des macros.
    /// Noms déclarés par chaque fichier du projet.
    std::unordered_map<FileId, std::unordered_set<std::string>> names_;
    std::vector<Directive> directives_;
};

}  // namespace dragon_eyes
