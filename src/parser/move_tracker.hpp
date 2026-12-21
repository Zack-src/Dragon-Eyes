// Objets relus après std::move().
//
// Le parcours suit l'ordre du texte ; l'état est sauvé à l'entrée de chaque bloc, et réuni à sa
// sortie selon que l'exécution continue ou non.
#pragma once

#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "parser/body_state.hpp"

namespace dragon_eyes {

class MoveTracker {
public:
    struct Move {
        CXCursor where;
        bool conditional = false;  ///< Dans une branche : n'a peut-être pas eu lieu.
    };
    using Moved = std::map<DeclKey, Move>;
    struct Saved {
        Moved moved;
        Moved pending;
    };

    explicit MoveTracker(BodyState& state) : state_(state) {}

    /// Paramètre ou variable locale.
    void declare(CXCursor variable);
    /// `ancestors` : expressions englobantes. `mutated` : la variable peut recevoir une valeur.
    void reference(CXCursor use, CXCursor variable, const std::vector<CXCursor>& ancestors,
                   bool mutated);
    /// Après un appel : `x = f(std::move(x))` redonne une valeur à x.
    void endCall(CXCursor call, const std::string& name);
    /// Un déplacement ne compte qu'une fois l'instruction terminée.
    void endStatement();

    Saved enterBlock(CXCursor parent);
    /// `leaves` : le bloc se termine par return, break, throw...
    void leaveBlock(CXCursor parent, Saved before, bool leaves);
    /// Entre les deux branches d'un if : revient à l'état `before`, et rend celui de la première.
    Moved nextBranch(const Moved& before);
    void joinBranches(const Moved& before, const Moved& first);
    void startCase();
    void endLoop(const Moved& before);
    const Moved& moved() const { return moved_; }

    void finish();

private:
    struct Variable {
        unsigned loopDepth = 0;
        bool isSmartPointer = false;
        bool refilledInLoop = false;  ///< Reçoit une valeur dans une boucle plus profonde.
    };

    void recordMove(CXCursor use, DeclKey key, const std::vector<CXCursor>& ancestors);
    void report(CXCursor use, DeclKey key);
    /// Vrai si `parent` lit vraiment le contenu de la variable.
    bool isRead(const Variable& variable, CXCursor parent) const;

    BodyState& state_;
    std::unordered_map<DeclKey, Variable> variables_;
    Moved moved_;
    Moved pending_;                ///< Dans l'instruction en cours.
    std::vector<Moved> switches_;  ///< État à l'entrée de chaque switch ouvert.
    std::set<std::pair<DeclKey, unsigned>> reported_;      ///< Variable, ligne du déplacement.
    std::vector<std::pair<DeclKey, CXCursor>> loopMoves_;  ///< Déplacés à chaque tour.
};

}  // namespace dragon_eyes
