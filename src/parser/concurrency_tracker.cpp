#include "parser/concurrency_tracker.hpp"

#include <algorithm>
#include <optional>
#include <set>
#include <utility>

#include "parser/expressions.hpp"
#include "util/files.hpp"

namespace dragon_eyes {

namespace {

const NameSet kAcquire{"EnterCriticalSection",  "AcquireSRWLockExclusive",
                       "AcquireSRWLockShared",  "pthread_mutex_lock",
                       "pthread_rwlock_rdlock", "pthread_rwlock_wrlock",
                       "pthread_spin_lock",     "mtx_lock"};
const NameSet kRelease{"LeaveCriticalSection",
                       "ReleaseSRWLockExclusive",
                       "ReleaseSRWLockShared",
                       "pthread_mutex_unlock",
                       "pthread_rwlock_unlock",
                       "pthread_spin_unlock",
                       "mtx_unlock"};
const NameSet kThreadStarters{"thread",
                              "jthread",
                              "async",
                              "pthread_create",
                              "CreateThread",
                              "_beginthreadex",
                              "_beginthread",
                              "CreateRemoteThread",
                              "QueueUserWorkItem",
                              "thrd_create"};

bool containsAny(const std::string& text, std::initializer_list<std::string_view> words) {
    return std::ranges::any_of(
        words, [&](std::string_view word) { return text.find(word) != std::string::npos; });
}

bool isGuardType(const std::string& type) {
    return containsAny(type, {"lock_guard<", "unique_lock<", "scoped_lock<", "shared_lock<",
                              "MutexLocker", "ReadLocker", "WriteLocker"});
}

bool isMutexType(const std::string& type) {
    return containsAny(lowercase(type), {"mutex", "critical_section", "srwlock", "spinlock"});
}

/// Types conçus pour être partagés sans verrou, ou qui servent à synchroniser.
bool isSynchronized(const std::string& type) {
    return isGuardType(type) || isMutexType(type) ||
           containsAny(lowercase(type),
                       {"atomic", "condition_variable", "thread", "latch", "barrier", "semaphore",
                        "promise", "future", "once_flag", "stop_source", "stop_token"});
}

/// `x`, `this->x`, `objet.x` ou `&x` : la déclaration et l'objet qui la contient.
struct Reference {
    CXCursor declaration;
    std::string object;  ///< Vide pour une variable ou un champ de this.
};

std::optional<Reference> referenceOf(CXCursor expression, const TuContext& context) {
    expression = strip(expression);
    if (expression.kind == CXCursor_UnaryOperator) {
        const auto operands = childrenOf(expression);
        if (operands.empty()) return std::nullopt;
        expression = strip(operands.front());
    }
    if (expression.kind != CXCursor_DeclRefExpr && expression.kind != CXCursor_MemberRefExpr) {
        return std::nullopt;
    }
    Reference reference{clang_getCursorReferenced(expression), {}};
    if (clang_Cursor_isNull(reference.declaration) != 0) return std::nullopt;
    const auto object = childrenOf(expression);
    if (expression.kind == CXCursor_MemberRefExpr && !object.empty() &&
        object[0].kind != CXCursor_CXXThisExpr) {
        reference.object = context.source().text(object[0]);
    }
    return reference;
}

std::string mutexId(const Reference& reference) {
    const std::string id = usr(reference.declaration);
    return reference.object.empty() ? id : id + "#" + reference.object;
}

std::vector<CXCursor> constructorArguments(CXCursor variable) {
    for (const CXCursor child : childrenOf(variable)) {
        const CXCursor value = strip(child);
        if (value.kind == CXCursor_CallExpr) return argumentsOf(value);
    }
    return {};
}

/// Écrire à un indice, ou demander un itérateur, ne modifie pas le conteneur lui-même : c'est
/// aussi la façon correcte de répartir un tableau entre plusieurs fils.
bool modifiesObject(CXCursor reference, const std::vector<CXCursor>& ancestors) {
    static const NameSet accessors{"begin", "end", "data", "front", "back", "find", "at", "get"};
    CXCursor child = reference;
    for (auto parent = ancestors.rbegin(); parent != ancestors.rend(); ++parent) {
        if (parent->kind == CXCursor_UnexposedExpr || parent->kind == CXCursor_ParenExpr) {
            child = *parent;
            continue;
        }
        if (parent->kind == CXCursor_MemberRefExpr) return !accessors.contains(spelling(*parent));
        if (parent->kind == CXCursor_ArraySubscriptExpr) return false;
        return parent->kind != CXCursor_CallExpr || spelling(*parent) != "operator[]" ||
               isMapType(clang_getCursorType(child));
    }
    return true;
}

unsigned offsetOf(CXCursor cursor) {
    return positionOf(clang_getRangeStart(clang_getCursorExtent(cursor))).offset;
}

/// Vrai si la variable survit à l'appel et peut donc être vue par plusieurs fils.
bool isPersistent(CXCursor declaration) {
    return declaration.kind == CXCursor_FieldDecl || isGlobalVariable(declaration) ||
           clang_Cursor_getStorageClass(declaration) == CX_SC_Static;
}

}  // namespace

std::vector<std::string> ConcurrencyTracker::held() const {
    std::vector<std::string> ids;
    for (const Held& lock : held_) {
        if (lock.active) ids.push_back(lock.mutex);
    }
    return ids;
}

void ConcurrencyTracker::leaveScope(const Scope& before, bool leaves) {
    if (leaves) {
        held_ = before;
        return;
    }
    // Les objets RAII du bloc sont détruits ; un verrou pris à la main lui survit.
    std::erase_if(held_, [&](const Held& lock) {
        return lock.guard != nullptr &&
               std::ranges::none_of(before, [&](const Held& b) { return b.guard == lock.guard; });
    });
}

ConcurrencyTracker::Suspended ConcurrencyTracker::enterLambda(CXCursor lambda) {
    Suspended previous{held_, context_, lambdaStart_, sharesLocals_, starting_};
    if (starting_) {
        held_.clear();
        lambdaStart_ = offsetOf(lambda);
        const std::string_view text = state_.context.source().text(lambda);
        sharesLocals_ = text.substr(0, text.find(']')).find('&') != std::string_view::npos;
        context_ = state_.loopDepth > 0 ? ThreadContext::Repeated : ThreadContext::Single;
        state_.function.concurrency.threads.push_back(
            {{}, state_.context.locate(lambda), context_ == ThreadContext::Repeated});
        starting_ = false;
    }
    return previous;
}

void ConcurrencyTracker::leaveLambda(Suspended previous) {
    held_ = std::move(previous.held);
    context_ = previous.context;
    lambdaStart_ = previous.lambdaStart;
    sharesLocals_ = previous.sharesLocals;
    starting_ = previous.starting;
}

bool ConcurrencyTracker::beginCall(CXCursor call, const std::string& name) {
    const bool previous = starting_;
    starting_ = kThreadStarters.contains(name);
    if (name == "emplace_back" || name == "push_back") {
        const auto container = receiverOf(call);
        starting_ = container && plainTypeName(clang_getCursorType(*container)).find("thread") !=
                                     std::string::npos;
    }
    // Un appel intermédiaire (std::ref, constructeur implicite...) ne change rien.
    if (previous && name != "operator()") starting_ = true;
    return previous;
}

void ConcurrencyTracker::acquire(CXCursor mutex, DeclKey guard,
                                 const std::vector<std::string>& before, bool active) {
    const auto reference = referenceOf(mutex, state_.context);
    if (!reference) return;
    const std::string type = plainTypeName(clang_getCursorType(reference->declaration));
    const bool recursive = type.find("ecursive") != std::string::npos ||
                           type.find("CRITICAL_SECTION") != std::string::npos;
    const std::string id = mutexId(*reference);
    auto& locks = state_.function.concurrency.locks;
    held_.push_back({id, guard, locks.size(), active, recursive});
    locks.push_back({id, std::string(state_.context.source().text(mutex)),
                     state_.context.locate(mutex), active ? before : std::vector<std::string>{},
                     recursive, false});
}

void ConcurrencyTracker::release(const std::string& mutex) {
    const auto lock = std::ranges::find_if(
        held_, [&](const Held& h) { return h.mutex == mutex && h.guard == nullptr; });
    if (lock != held_.end()) held_.erase(lock);
}

void ConcurrencyTracker::guard(CXCursor variable) {
    if (!isGuardType(plainTypeName(clang_getCursorType(variable)))) return;
    const auto arguments = constructorArguments(variable);
    const bool deferred = std::ranges::any_of(arguments, [](CXCursor argument) {
        return plainTypeName(clang_getCursorType(argument)).find("defer_lock") != std::string::npos;
    });
    const auto before = held();
    for (const CXCursor argument : arguments) {
        if (isMutexType(plainTypeName(clang_getCursorType(argument)))) {
            acquire(argument, keyOf(variable), before, !deferred);
        }
    }
}

void ConcurrencyTracker::startThread(CXCursor call, const std::vector<CXCursor>& arguments) {
    for (const CXCursor argument : arguments) {
        const auto reference = referenceOf(argument, state_.context);
        if (!reference || !isFunctionKind(reference->declaration.kind)) continue;
        const CXCursor target = templateOrSelf(reference->declaration);
        if (!state_.context.inProject(target)) continue;
        state_.function.concurrency.threads.push_back(
            {usr(target), state_.context.locate(call), state_.loopDepth > 0});
    }
}

void ConcurrencyTracker::checkCall(CXCursor call, const std::string& name) {
    const auto arguments = argumentsOf(call);
    const auto receiver = receiverOf(call);
    static const std::set<std::string, std::less<>> kLockMethods{"lock", "unlock", "lock_shared",
                                                                 "unlock_shared"};
    if (kAcquire.contains(name) && !arguments.empty()) {
        acquire(arguments[0], nullptr, held());
    } else if (kRelease.contains(name) && !arguments.empty()) {
        const auto reference = referenceOf(arguments[0], state_.context);
        if (reference) release(mutexId(*reference));
    } else if (receiver && kLockMethods.contains(name)) {
        lockMethod(*receiver, name.starts_with("lock"));
    }
    const bool startsThread = starting_ || kThreadStarters.contains(name);
    if (startsThread && name != "operator()") startThread(call, arguments);
    updateOverlap(receiver, name);
}

/// `objet.lock()` ou `objet.unlock()`, sur un mutex ou sur un std::unique_lock.
void ConcurrencyTracker::lockMethod(CXCursor receiver, bool locks) {
    const std::string type = plainTypeName(clang_getCursorType(receiver));
    const auto reference = referenceOf(receiver, state_.context);
    if (!reference) return;
    if (isGuardType(type)) {
        for (Held& lock : held_) {
            if (lock.guard == keyOf(reference->declaration)) lock.active = locks;
        }
    } else if (isMutexType(type) && locks) {
        acquire(receiver, nullptr, held());
    } else if (isMutexType(type)) {
        release(mutexId(*reference));
    }
}

/// Entre le lancement d'un fil et join(), la suite de la fonction s'exécute en même temps que lui.
void ConcurrencyTracker::updateOverlap(const std::optional<CXCursor>& receiver,
                                       const std::string& name) {
    if (context_ != ThreadContext::None && context_ != ThreadContext::Overlap) return;
    static const std::set<std::string, std::less<>> kWaits{
        "join", "get", "wait", "pthread_join", "WaitForSingleObject", "WaitForMultipleObjects"};
    const std::string type =
        receiver ? plainTypeName(clang_getCursorType(*receiver)) : std::string{};
    const bool stores = name == "emplace_back" && type.find("thread") != std::string::npos;
    const bool started = !state_.function.concurrency.threads.empty();
    if (started && (kThreadStarters.contains(name) || stores)) {
        context_ = ThreadContext::Overlap;
    } else if (kWaits.contains(name) && (!receiver || isSynchronized(type))) {
        context_ = ThreadContext::None;
    }
}

void ConcurrencyTracker::access(CXCursor declaration, CXCursor reference,
                                const std::vector<CXCursor>& ancestors, bool mutated) {
    const CXType type = clang_getCanonicalType(clang_getCursorType(declaration));
    if (clang_isConstQualifiedType(type) != 0 ||
        clang_getCursorTLSKind(declaration) != CXTLS_None || isSynchronized(plainTypeName(type))) {
        return;
    }
    SharedAccess entry{usr(declaration),
                       spelling(declaration),
                       state_.context.locate(reference),
                       mutated && modifiesObject(reference, ancestors),
                       context_,
                       held()};
    if (isPersistent(declaration)) {
        if (state_.context.inProject(declaration)) {
            state_.function.concurrency.accesses.push_back(std::move(entry));
        }
        return;
    }
    const bool inThread = context_ == ThreadContext::Single || context_ == ThreadContext::Repeated;
    if (inThread && (!sharesLocals_ || offsetOf(declaration) > lambdaStart_)) return;
    entry.variableId = "local:" + entry.location.file + ":" + std::to_string(offsetOf(declaration));
    locals_.push_back(std::move(entry));
}

void ConcurrencyTracker::checkReleased() {
    for (const Held& lock : held_) {
        if (lock.guard == nullptr) state_.function.concurrency.locks[lock.use].unreleased = true;
    }
}

void ConcurrencyTracker::finish() {
    checkReleased();
    std::set<std::string> shared;
    for (const auto& access : locals_) {
        if (access.thread == ThreadContext::Single || access.thread == ThreadContext::Repeated) {
            shared.insert(access.variableId);
        }
    }
    for (auto& access : locals_) {
        if (shared.contains(access.variableId)) {
            state_.function.concurrency.accesses.push_back(std::move(access));
        }
    }
}

}  // namespace dragon_eyes
