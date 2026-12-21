// Verrous pris, fils lancés et données partagées, dans l'ordre d'exécution d'une fonction.
#pragma once

#include <string>
#include <vector>

#include "parser/body_state.hpp"

namespace dragon_eyes {

class ConcurrencyTracker {
public:
    explicit ConcurrencyTracker(BodyState& state) : state_(state) {}

    /// Verrou tenu à un instant donné.
    struct Held {
        std::string mutex;
        DeclKey guard = nullptr;  ///< Objet RAII, nul si le verrou est pris à la main.
        std::size_t use = 0;      ///< Indice dans Concurrency::locks.
        bool active = true;
        bool recursive = false;
    };
    using Scope = std::vector<Held>;

    /// Contexte à restaurer après une lambda.
    struct Suspended {
        Scope held;
        ThreadContext context = ThreadContext::None;
        unsigned lambdaStart = 0;
        bool sharesLocals = false;
        bool starting = false;
    };

    Scope enterScope() const { return held_; }
    /// `leaves` : le bloc se termine par return, throw... La suite du code part donc de l'état
    /// d'avant ce bloc.
    void leaveScope(const Scope& before, bool leaves);

    Suspended enterLambda(CXCursor lambda);
    void leaveLambda(Suspended previous);

    /// À encadrer autour des arguments d'un appel : une lambda donnée à un fil s'y exécute.
    bool beginCall(CXCursor call, const std::string& name);
    void endCall(bool previous) { starting_ = previous; }

    /// Déclaration d'un std::lock_guard ou équivalent.
    void guard(CXCursor variable);
    void checkCall(CXCursor call, const std::string& name);
    void access(CXCursor declaration, CXCursor reference, const std::vector<CXCursor>& ancestors,
                bool mutated);

    /// Sortie de fonction : les verrous pris à la main devraient être rendus.
    void checkReleased();
    void finish();

    ThreadContext context() const { return context_; }
    std::vector<std::string> held() const;

private:
    void acquire(CXCursor mutex, DeclKey guard, const std::vector<std::string>& before,
                 bool active = true);
    void release(const std::string& mutex);
    void lockMethod(CXCursor receiver, bool locks);
    void updateOverlap(const std::optional<CXCursor>& receiver, const std::string& name);
    void startThread(CXCursor call, const std::vector<CXCursor>& arguments);

    BodyState& state_;
    Scope held_;
    ThreadContext context_ = ThreadContext::None;
    unsigned lambdaStart_ = 0;   ///< Début de la lambda exécutée par un fil.
    bool sharesLocals_ = false;  ///< Cette lambda capture par référence.
    bool starting_ = false;
    std::vector<SharedAccess> locals_;  ///< Retenus seulement si un fil y accède.
};

}  // namespace dragon_eyes
