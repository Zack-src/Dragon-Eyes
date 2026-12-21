// Verrous oubliés, accès concurrents et interblocages.
//
// Pour chaque accès à une donnée partagée, on calcule les verrous tenus, y compris par les
// appelants, et les fils qui peuvent l'exécuter. Deux accès en conflit sans verrou commun forment
// une course probable. L'analyse ignore les synchronisations autres que verrous et join() : c'est
// une heuristique, pas une preuve.
#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>

#include "analysis/rules.hpp"
#include "graph/graph.hpp"
#include "util/files.hpp"

namespace dragon_eyes {

namespace {

using Names = std::set<std::string>;

std::string place(const Location& location) {
    return location.file + ":" + std::to_string(location.line);
}

/// Identifiant du verrou sans l'objet qui le porte.
std::string baseOf(const std::string& mutex) {
    return mutex.substr(0, mutex.find('#'));
}

/// Verrou porté par un objet, par opposition à une variable globale.
bool isMember(const std::string& mutex) {
    return mutex.find("@FI@") != std::string::npos;
}

struct Access {
    const SharedAccess* info = nullptr;
    const FunctionInfo* function = nullptr;
    Names locks;
    std::map<std::string, bool> threads;  ///< Fil exécutant -> lancé plusieurs fois.
};

/// Appels qui mènent à une fonction, avec la fonction où ils se trouvent.
using Callers = std::vector<std::pair<const FunctionInfo*, const Call*>>;

class SharingAnalysis {
public:
    explicit SharingAnalysis(const RuleContext& context) : context_(context) {
        for (const auto& function : context.project().functions) {
            if (function.isDefinition) functions_.emplace(function.id, &function);
        }
        findSharedFields();
        findCallers();
        findEntryLocks();
        findThreads();
        findAcquired();
        collectAccesses();
    }

    void reportRaces() const {
        for (const auto& [id, accesses] : accesses_) {
            if (const auto race = findRace(accesses)) describeRace(*race);
        }
    }

    void reportMissingLocks() const {
        for (const auto& [id, accesses] : accesses_) {
            if (!findRace(accesses)) checkDiscipline(accesses);
        }
    }

    void reportDeadlocks() const {
        reportRelocks();
        reportInversions();
    }

private:
    using Race = std::pair<const Access*, const Access*>;

    /// Un champ n'est partagé que si son objet l'est. On le suppose quand sa classe possède un
    /// verrou ou lance un fil sur elle-même ; sinon, chaque fil a sans doute son propre objet.
    void findSharedFields() {
        Names guarded;  // Classes qui se protègent elles-mêmes.
        for (const auto& info : context_.project().classes) {
            const bool hasMutex = std::ranges::any_of(info.fields, [](const Field& field) {
                return lowercase(field.type).find("mutex") != std::string::npos;
            });
            if (hasMutex) guarded.insert(info.id);
        }
        const Names owners = threadOwners();
        for (const auto& info : context_.project().classes) {
            if (!guarded.contains(info.id) && !owners.contains(info.id)) continue;
            for (const Field& field : info.fields) {
                if (!guarded.contains(field.classId)) sharedFields_.insert(field.id);
            }
        }
    }

    void findCallers() {
        for (const auto& [id, function] : functions_) {
            for (const auto& call : function->calls) {
                callers_[call.calleeId].push_back({function, &call});
            }
            for (const auto& start : function->concurrency.threads) {
                openEntry_.insert(start.functionId);
            }
            if (function->isReachableFromOutside) openEntry_.insert(id);
        }
    }

    /// Verrous toujours tenus à l'entrée d'une fonction : ceux communs à tous ses appels.
    void findEntryLocks() {
        bool changed = true;
        for (int round = 0; changed && round < kMaxRounds; ++round) {
            changed = false;
            for (const auto& [id, callers] : callers_) {
                if (openEntry_.contains(id) || !functions_.contains(id)) continue;
                auto common = commonLocks(callers);
                if (!common) continue;
                const auto [known, inserted] = entryLocks_.try_emplace(id);
                changed |= inserted || known->second != *common;
                known->second = std::move(*common);
            }
        }
    }

    /// Absent tant qu'aucun appelant n'est connu.
    std::optional<Names> commonLocks(const Callers& callers) const {
        std::optional<Names> common;
        for (const auto& [caller, call] : callers) {
            const auto inherited = entryLocks_.find(caller->id);
            const bool known = inherited != entryLocks_.end();
            if (!known && callers_.contains(caller->id) && !openEntry_.contains(caller->id)) {
                continue;  // Son propre état n'est pas encore calculé.
            }
            Names held(call->held.begin(), call->held.end());
            if (known) held.insert(inherited->second.begin(), inherited->second.end());
            if (common) {
                std::erase_if(*common, [&](const auto& mutex) { return !held.contains(mutex); });
            } else {
                common = std::move(held);
            }
        }
        return common;
    }

    /// Fils pouvant exécuter chaque fonction. La clé est le lieu de lancement, ou "principal"
    /// pour le code qui continue pendant qu'un fil tourne.
    void findThreads() {
        std::vector<std::string> pending;
        const auto reach = [&](const std::string& id, const std::string& thread, bool repeated) {
            if (!functions_.contains(id)) return;
            const auto [known, inserted] = threads_[id].try_emplace(thread, repeated);
            const bool changed = inserted || (repeated && !known->second);
            known->second |= repeated;
            if (changed) pending.push_back(id);
        };
        for (const auto& [id, function] : functions_) {
            const auto& starts = function->concurrency.threads;
            for (const auto& start : starts)
                reach(start.functionId, place(start.location), start.repeated);
            for (const auto& call : function->calls) {
                if (call.thread == ThreadContext::Overlap) reach(call.calleeId, "principal", false);
                if (inThread(call.thread)) {
                    reach(call.calleeId, lambdaName(*function, call.location),
                          call.thread == ThreadContext::Repeated);
                }
            }
        }
        while (!pending.empty()) {
            const FunctionInfo& function = *functions_.at(pending.back());
            pending.pop_back();
            const auto threads = threads_.at(function.id);
            for (const auto& call : function.calls) {
                for (const auto& [thread, repeated] : threads)
                    reach(call.calleeId, thread, repeated);
            }
        }
    }

    static bool inThread(ThreadContext context) {
        return context == ThreadContext::Single || context == ThreadContext::Repeated;
    }

    /// Lambda qui contient une instruction : le dernier fil lancé avant elle.
    static std::string lambdaName(const FunctionInfo& function, const Location& location) {
        std::string name = place(function.location);
        for (const auto& start : function.concurrency.threads) {
            const bool before = std::pair(start.location.line, start.location.column) <=
                                std::pair(location.line, location.column);
            if (start.functionId.empty() && before) name = place(start.location);
        }
        return name;
    }

    /// Verrous qu'une fonction prend, directement ou non.
    void findAcquired() {
        for (const auto& [id, function] : functions_) {
            for (const auto& lock : function->concurrency.locks) {
                acquired_[id].try_emplace(baseOf(lock.mutexId), &lock);
            }
        }
        bool changed = true;
        for (int round = 0; changed && round < kMaxRounds; ++round) {
            changed = false;
            for (const auto& [id, function] : functions_) {
                for (const auto& call : function->calls) {
                    const auto callee = acquired_.find(call.calleeId);
                    if (callee == acquired_.end() || inThread(call.thread)) continue;
                    const auto inherited = callee->second;
                    for (const auto& [mutex, lock] : inherited) {
                        changed |= acquired_[id].try_emplace(mutex, lock).second;
                    }
                }
            }
        }
    }

    /// Fils et verrous d'un accès, ceux hérités des appelants compris.
    Access contextOf(const FunctionInfo& function, const SharedAccess& access) const {
        Access entry{&access, &function, {access.held.begin(), access.held.end()}, {}};
        if (inThread(access.thread)) {
            entry.threads[lambdaName(function, access.location)] =
                access.thread == ThreadContext::Repeated;
            return entry;
        }
        const auto inherited = entryLocks_.find(function.id);
        if (inherited != entryLocks_.end()) {
            entry.locks.insert(inherited->second.begin(), inherited->second.end());
        }
        const auto known = threads_.find(function.id);
        if (known != threads_.end()) entry.threads = known->second;
        if (access.thread == ThreadContext::Overlap) entry.threads["principal"];
        return entry;
    }

    void collectAccesses() {
        for (const auto& [id, function] : functions_) {
            // Pendant sa construction ou sa destruction, un objet n'est pas encore partagé.
            const bool exclusive = function->isConstructor || function->isDestructor;
            for (const auto& access : function->concurrency.accesses) {
                const bool member = access.variableId.find("@FI@") != std::string::npos;
                if (member && !sharedFields_.contains(access.variableId)) continue;
                if (exclusive && member && !inThread(access.thread)) continue;
                Access entry = contextOf(*function, access);
                accesses_[access.variableId].push_back(std::move(entry));
            }
        }
        addOwnerThreads();
    }

    /// Classes qui lancent un fil sur elles-mêmes.
    Names threadOwners() const {
        Names owners;
        for (const auto& [id, function] : functions_) {
            if (function->classId.empty()) continue;
            for (const auto& start : function->concurrency.threads) {
                const auto entry = functions_.find(start.functionId);
                const bool onSelf =
                    start.functionId.empty() ||
                    (entry != functions_.end() && entry->second->classId == function->classId);
                if (onSelf) owners.insert(function->classId);
            }
        }
        return owners;
    }

    /// Les autres méthodes d'une telle classe s'exécutent en parallèle de son fil.
    void addOwnerThreads() {
        const Names owners = threadOwners();
        for (auto& [id, accesses] : accesses_) {
            for (Access& access : accesses) {
                const FunctionInfo& function = *access.function;
                const bool outside = access.threads.empty() && function.concurrency.threads.empty();
                if (outside && owners.contains(function.classId)) access.threads["principal"];
            }
        }
    }

    static bool conflict(const Access& a, const Access& b) {
        if (!a.info->write && !b.info->write) return false;
        const bool shareLock = std::ranges::any_of(
            a.locks, [&](const auto& mutex) { return b.locks.contains(mutex); });
        if (shareLock) return false;
        return std::ranges::any_of(a.threads, [&](const auto& thread) {
            return std::ranges::any_of(b.threads, [&](const auto& other) {
                return thread.first != other.first || thread.second || other.second;
            });
        });
    }

    static std::optional<Race> findRace(const std::vector<Access>& accesses) {
        std::optional<Race> found;
        for (const Access& a : accesses) {
            if (!a.info->write || a.threads.empty()) continue;
            for (const Access& b : accesses) {
                if (b.threads.empty() || !conflict(a, b)) continue;
                // Deux lieux distincts sont plus parlants qu'un accès en conflit avec lui-même.
                if (&a != &b) return Race{&a, &b};
                if (!found) found = Race{&a, &b};
            }
        }
        return found;
    }

    void describeRace(const Race& race) const {
        const auto& [a, b] = race;
        const Access& culprit = a->locks.empty() ? *a : b->locks.empty() ? *b : *a;
        const Access& other = &culprit == a ? *b : *a;
        const std::string action = culprit.info->write ? "modifié" : "lu";
        const std::string where =
            a == b ? "par plusieurs fils à la fois"
                   : "alors qu'un autre fil y accède (" + place(other.info->location) + ")";
        context_.report(
            culprit.info->location,
            "« " + culprit.info->name + " » est " + action + " sans verrou commun " + where,
            "Protéger tous les accès par le même verrou, ou utiliser std::atomic",
            culprit.function->id);
    }

    /// Donnée habituellement protégée par un verrou : les accès sans lui sont sans doute des
    /// oublis.
    void checkDiscipline(const std::vector<Access>& accesses) const {
        std::map<std::string, std::pair<std::size_t, bool>> guards;  // Verrou -> (accès, écriture).
        for (const Access& access : accesses) {
            for (const auto& mutex : access.locks) {
                ++guards[mutex].first;
                guards[mutex].second |= access.info->write;
            }
        }
        const auto best = std::ranges::max_element(
            guards, {}, [](const auto& guard) { return guard.second.first; });
        if (best == guards.end() || best->second.first < 2) return;
        std::vector<const Access*> unlocked;
        for (const Access& access : accesses) {
            // Avant de lancer les fils ou après les avoir attendus, le verrou est inutile.
            const bool sequential = !access.function->concurrency.threads.empty() &&
                                    access.info->thread == ThreadContext::None;
            if (access.locks.empty() && !sequential) unlocked.push_back(&access);
        }
        if (unlocked.size() > best->second.first) return;
        for (const Access* access : unlocked) {
            if (!access->info->write && !best->second.second) continue;
            context_.report(access->info->location,
                            "Accès à « " + access->info->name + " » sans le verrou « " +
                                nameOf(best->first) + " », pris par " +
                                std::to_string(best->second.first) + " autres accès",
                            "Prendre le verrou ici aussi, ou documenter pourquoi c'est inutile",
                            access->function->id);
        }
    }

    std::string nameOf(const std::string& mutex) const {
        for (const auto& [id, function] : functions_) {
            for (const auto& lock : function->concurrency.locks) {
                if (lock.mutexId == mutex) return lock.name;
            }
        }
        return "?";
    }

    /// Verrou non récursif repris alors qu'il est déjà tenu.
    void reportRelocks() const {
        for (const auto& [id, function] : functions_) {
            for (const auto& lock : function->concurrency.locks) {
                for (const auto& held : lock.held) {
                    if (lock.recursive || baseOf(held) != baseOf(lock.mutexId)) continue;
                    const bool same = held == lock.mutexId;
                    context_.report(
                        same ? Severity::Error : Severity::Warning, lock.location,
                        same ? "« " + lock.name + " » est déjà verrouillé ici : blocage certain"
                             : "« " + lock.name +
                                   " » est pris après le même verrou d'un autre objet : blocage si "
                                   "un second fil les prend dans l'ordre inverse",
                        same ? "Retirer ce verrouillage, ou utiliser std::recursive_mutex"
                             : "Prendre les deux ensemble avec std::scoped_lock(a, b)",
                        id);
                }
            }
            for (const auto& call : function->calls) reportRelockByCall(*function, call);
        }
    }

    void reportRelockByCall(const FunctionInfo& function, const Call& call) const {
        const auto callee = acquired_.find(call.calleeId);
        if (callee == acquired_.end() || inThread(call.thread)) return;
        for (const auto& held : call.held) {
            const auto again = callee->second.find(held);
            if (again == callee->second.end() || again->second->recursive) continue;
            // Le même champ d'un autre objet est un autre verrou.
            if (isMember(held) && !call.onSelf) continue;
            context_.report(Severity::Error, call.location,
                            call.calleeName + "() reprend « " + again->second->name +
                                " », déjà verrouillé ici : blocage certain (" +
                                place(again->second->location) + ")",
                            "Libérer le verrou avant l'appel, ou séparer une version sans verrou",
                            function.id);
        }
    }

    struct Order {
        Location location;
        const FunctionInfo* function = nullptr;
    };

    using Orders = std::map<std::pair<std::string, std::string>, Order>;

    /// Couples (verrou tenu, verrou pris ensuite), avec un endroit où chacun se produit.
    Orders lockOrders() const {
        Orders orders;
        const auto add = [&](const std::vector<std::string>& held, const std::string& next,
                             const Location& location, const FunctionInfo* function) {
            const std::string second = baseOf(next);
            for (const auto& mutex : held) {
                std::string first = baseOf(mutex);
                if (first == second) continue;
                orders.try_emplace({std::move(first), second}, Order{location, function});
            }
        };
        for (const auto& [id, function] : functions_) {
            for (const auto& lock : function->concurrency.locks) {
                add(lock.held, lock.mutexId, lock.location, function);
            }
            for (const auto& call : function->calls) {
                const auto callee = acquired_.find(call.calleeId);
                if (callee == acquired_.end() || inThread(call.thread)) continue;
                for (const auto& [mutex, lock] : callee->second) {
                    add(call.held, mutex, call.location, function);
                }
            }
        }
        return orders;
    }

    /// Deux verrous pris dans des ordres différents selon les endroits.
    void reportInversions() const {
        const Orders orders = lockOrders();
        Graph graph;
        std::map<std::string, std::size_t> nodes;
        const auto node = [&](const std::string& mutex) {
            const auto [slot, inserted] = nodes.try_emplace(mutex, graph.nodes.size());
            if (inserted) graph.nodes.push_back({mutex, nameOf(mutex), NodeKind::Global, {}});
            return slot->second;
        };
        for (const auto& [pair, order] : orders) {
            const std::size_t from = node(pair.first);
            graph.edges.push_back({from, node(pair.second), EdgeKind::Call, 1});
        }
        for (const auto& cycle : findCycles(graph)) {
            const std::set<std::size_t> members(cycle.begin(), cycle.end());
            std::string steps;
            const Order* first = nullptr;
            for (const auto& [pair, order] : orders) {
                if (!members.contains(nodes.at(pair.first)) ||
                    !members.contains(nodes.at(pair.second))) {
                    continue;
                }
                if (first == nullptr) first = &order;
                steps += (steps.empty() ? "« " : ", « ") + nameOf(pair.first) + " » puis « " +
                         nameOf(pair.second) + " » (" + place(order.location) + ")";
            }
            context_.report(Severity::Error, first->location,
                            "Verrous pris dans des ordres différents, blocage possible : " + steps,
                            "Toujours prendre ces verrous dans le même ordre, ou ensemble avec "
                            "std::scoped_lock",
                            first->function->id);
        }
    }

    static constexpr int kMaxRounds = 50;

    const RuleContext& context_;
    std::map<std::string, const FunctionInfo*> functions_;
    Names sharedFields_;
    std::unordered_map<std::string, Callers> callers_;
    Names openEntry_;  ///< Appelables d'un endroit inconnu, donc sans verrou.
    std::unordered_map<std::string, Names> entryLocks_;
    std::unordered_map<std::string, std::map<std::string, bool>> threads_;
    std::unordered_map<std::string, std::map<std::string, const LockUse*>> acquired_;
    std::map<std::string, std::vector<Access>> accesses_;
};

void unreleasedLockRule(const RuleContext& context) {
    for (const auto& function : context.project().functions) {
        // Une fonction dont c'est le rôle laisse le déverrouillage à l'appelant.
        const std::string name = lowercase(function.name);
        const bool onPurpose = name.find("lock") != std::string::npos ||
                               name.find("acquire") != std::string::npos ||
                               name.find("enter") != std::string::npos;
        if (onPurpose) continue;
        for (const auto& lock : function.concurrency.locks) {
            if (!lock.unreleased) continue;
            context.report(lock.location,
                           "« " + lock.name + " » reste verrouillé à une sortie de la fonction",
                           "Utiliser std::lock_guard ou std::scoped_lock", function.id);
        }
    }
}

}  // namespace

void addConcurrencyRules(RuleSet& rules) {
    using enum Category;
    using enum Severity;
    addRule(rules, {"bug-unreleased-lock", "Verrou non libéré", Bug, Error}, unreleasedLockRule);
    addRule(rules, {"bug-data-race", "Accès concurrents sans verrou commun", Bug, Warning},
            [](const RuleContext& context) { SharingAnalysis(context).reportRaces(); });
    addRule(rules, {"bug-missing-lock", "Verrou habituel absent", Bug, Warning},
            [](const RuleContext& context) { SharingAnalysis(context).reportMissingLocks(); });
    addRule(rules, {"bug-deadlock", "Interblocage possible", Bug, Error},
            [](const RuleContext& context) { SharingAnalysis(context).reportDeadlocks(); });
}

}  // namespace dragon_eyes
