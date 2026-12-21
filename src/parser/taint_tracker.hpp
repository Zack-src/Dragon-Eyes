// Suivi, dans une fonction, des valeurs qui ne viennent pas d'elle : entrées extérieures,
// paramètres, résultats d'autres fonctions. Les liens entre fonctions sont résolus ensuite par
// l'analyse (analysis/taint_flow.cpp).
#pragma once

#include <map>
#include <set>
#include <string>
#include <unordered_map>

#include "parser/body_state.hpp"

namespace dragon_eyes {

class TaintTracker {
public:
    using Origins = std::set<ValueOrigin>;

    explicit TaintTracker(BodyState& state) : state_(state) {}

    void addParameter(CXCursor parameter, unsigned index);
    /// Argument de main() : choisi par qui lance le programme.
    void markLaunch(DeclKey variable);
    /// La variable est examinée dans la condition en cours. Elle ne sera sûre qu'ensuite :
    /// `if (system(commande) != 0)` l'utilise avant tout contrôle.
    void check(DeclKey variable) { checked_.insert(variable); }
    void endCheck();

    /// La variable reçoit la valeur de `expression`.
    void assign(CXCursor variable, CXCursor expression);
    /// `*pointer = expression`.
    void store(DeclKey pointer, CXCursor expression);
    void returns(CXCursor expression);

    /// Signale l'appel s'il consomme une valeur non validée, et marque celles qu'il produit.
    void checkCall(CXCursor call, const std::string& name);

    /// Signale un accès indexé par une valeur non validée.
    void checkIndex(CXCursor access, CXCursor index);

    /// Enregistre dans la fonction ce qu'elle écrit dans ses paramètres.
    void finish();

private:
    Origins originsOf(CXCursor expression) const;
    Origins originsOfField(CXCursor access) const;
    Origins originsOfCall(CXCursor call) const;
    Origins originsOfChildren(CXCursor expression) const;
    void write(DeclKey variable, const Origins& origins);
    void writeReferences(CXCursor expression, const Origins& origins);
    void recordSink(CXCursor where, FlowSink::Kind kind, std::string detail,
                    const Origins& origins);
    void checkSink(CXCursor call, const std::string& name, const std::vector<CXCursor>& arguments);
    /// Contenu recopié d'une variable à une autre : strcpy, snprintf, +=, flux...
    void propagate(CXCursor call, const std::string& name, const std::vector<CXCursor>& arguments);
    void appendTo(CXCursor target, const std::vector<CXCursor>& sources);
    void recordCall(CXCursor call, CXCursor callee, const std::vector<CXCursor>& arguments);

    BodyState& state_;
    std::unordered_map<DeclKey, Origins> variables_;
    std::unordered_map<DeclKey, Origins> written_;  ///< À travers une référence ou un pointeur.
    std::map<unsigned, CXCursor> parameters_;
    std::set<DeclKey> checked_;
    std::unordered_map<const void*, unsigned> calls_;  ///< Expression d'appel -> flow.calls.
};

}  // namespace dragon_eyes
