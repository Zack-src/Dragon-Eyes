// Indexation des déclarations d'une unité de traduction.
#pragma once

#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "parser/clang_support.hpp"
#include "parser/include_usage.hpp"

namespace dragon_eyes {

/// Résultat partiel, fusionné ensuite avec celui des autres unités.
struct TuResult {
    std::vector<FunctionInfo> functions;
    std::vector<ClassInfo> classes;
    std::vector<GlobalInfo> globals;
    std::map<std::string, std::vector<Include>> includes;  ///< Par fichier du projet.
    std::map<std::string, std::vector<Fact>> facts;        ///< Faits de niveau fichier.
    std::vector<CompilerDiagnostic> diagnostics;
    std::map<std::string, std::set<std::string>> references;  ///< Hors de toute fonction.
    std::unordered_set<std::string> visitedFiles;
    std::size_t errors = 0;
    std::string firstError;
    bool newerStandard = false;  ///< Relue avec une norme plus récente que demandée.
    bool failed = false;  ///< libclang n'a produit aucun AST.
};

class TuVisitor {
public:
    explicit TuVisitor(TuContext& context) : context_(context), usage_(context) {}
    TuResult run();

private:
    void preprocessing(CXCursor cursor);
    void declaration(CXCursor cursor);
    void functionDeclaration(CXCursor cursor);
    void classDeclaration(CXCursor cursor);
    void globalVariable(CXCursor cursor);
    void classMember(CXCursor cursor, ClassInfo& info);
    void baseClass(CXCursor cursor, ClassInfo& info);
    void field(CXCursor cursor, ClassInfo& info);
    void method(CXCursor cursor, ClassInfo& info);
    void diagnostics();
    void mentionFunctions(CXCursor expression);
    void fileFact(FactKind kind, CXCursor cursor, std::string detail);

    TuContext& context_;
    IncludeUsage usage_;
    TuResult result_;
    std::unordered_map<std::string, std::size_t> functionIndex_;
    std::unordered_set<std::string> seenClasses_;
    std::unordered_map<std::string, std::size_t> globalIndex_;
};

}  // namespace dragon_eyes
