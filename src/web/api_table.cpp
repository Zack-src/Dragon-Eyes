#include "web/api_table.hpp"

#include <algorithm>
#include <regex>

#include "util/files.hpp"

namespace dragon_eyes::web {

namespace {

/// Le motif reconnaît-il le texte ? `kAny` vaut n'importe quelle suite, même vide.
bool glob(const std::string& pattern, const std::string& text) {
    std::size_t p = 0;
    std::size_t t = 0;
    std::size_t star = std::string::npos;
    std::size_t mark = 0;
    while (t < text.size()) {
        if (p < pattern.size() && pattern[p] == kAny) {
            star = p++;
            mark = t;
        } else if (p < pattern.size() && pattern[p] == text[t]) {
            ++p;
            ++t;
        } else if (star != std::string::npos) {
            p = star + 1;
            t = ++mark;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == kAny) ++p;
    return p == pattern.size();
}

bool sameSegment(const std::string& route, const std::string& asked) {
    if (route == std::string(1, kAny)) return true;
    return asked.find(kAny) != std::string::npos ? glob(asked, route) : glob(route, asked);
}

constexpr char kRest = '\x02';  ///< « * » : tout ce qui suit.

bool matchesFrom(const Segments& route, const Segments& asked, std::size_t start) {
    std::size_t i = 0;
    for (; i < route.size(); ++i) {
        if (route[i].find(kRest) != std::string::npos) return true;
        if (start + i >= asked.size() || !sameSegment(route[i], asked[start + i])) return false;
    }
    // Un dernier morceau calculé peut être vide : « /api/x/${suffixe} ».
    const std::size_t end = start + i;
    return end == asked.size() ||
           (end + 1 == asked.size() && asked.back() == std::string(1, kAny));
}

bool matches(const Pattern& pattern, const Segments& asked) {
    if (!pattern.anywhere) return matchesFrom(pattern.segments, asked, 0);
    for (std::size_t start = 0; start <= asked.size(); ++start) {
        if (matchesFrom(pattern.segments, asked, start)) return true;
    }
    return false;
}

/// Segments d'un chemin de route : « :id » et « {...} » valent n'importe quoi.
Segments routeSegments(const std::string& path) {
    Segments segments = split(path);
    for (std::string& segment : segments) {
        if (segment.find('*') != std::string::npos || segment.find('(') != std::string::npos) {
            segment = std::string(1, kRest);
        } else if (const auto at = segment.find_first_of(":{"); at != std::string::npos) {
            segment = segment.substr(0, at) + kAny;
        }
    }
    return segments;
}

bool isWildcard(const std::string& segment) { return segment == std::string(1, kAny); }

}  // namespace

Segments split(const std::string& path) {
    Segments segments;
    std::string current;
    for (const char c : path.substr(0, path.find_first_of("?#"))) {
        if (c != '/') {
            current += c;
        } else if (!current.empty()) {
            segments.push_back(lowercase(current));
            current.clear();
        }
    }
    if (!current.empty()) segments.push_back(lowercase(current));
    return segments;
}

std::string joined(const UrlParts& parts) {
    std::string path;
    for (const UrlPart& part : parts) {
        path += part.kind == UrlPart::Kind::Text ? part.text : std::string(1, kAny);
    }
    return path;
}

bool isTest(const std::string& path) {
    return path.find(".test.") != std::string::npos || path.find(".spec.") != std::string::npos ||
           path.find("__tests__/") != std::string::npos ||
           path.find("__mocks__/") != std::string::npos;
}

RouteTable::RouteTable(const std::vector<Module>& modules, const ModuleOf& moduleOf)
    : modules_(modules), moduleOf_(moduleOf) {
    collectMounts();
    for (std::size_t i = 0; i < modules.size(); ++i) {
        if (isTest(modules[i].file.path)) continue;
        for (const ApiRoute& route : facts(i).routes) collectRoute(i, route);
    }
}

Key RouteTable::resolve(std::size_t module, const std::string& name) const {
    const Module& from = modules_[module];
    const auto binding = from.imports.find(name);
    if (binding == from.imports.end()) return {module, name};
    const std::size_t target = moduleOf_(from, name);
    if (target >= modules_.size()) return {module, name};
    std::string local = binding->second.imported;
    const auto exported = modules_[target].exports.find(local);
    if (exported != modules_[target].exports.end()) local = exported->second;
    return {target, local};
}

void RouteTable::collectMounts() {
    for (std::size_t i = 0; i < modules_.size(); ++i) {
        for (const ApiRoute& route : facts(i).routes) {
            if (route.method != "use") continue;
            for (const auto& name : route.mounted) {
                const Key child = resolve(i, name);
                if (facts(child.first).routers.contains(child.second)) {
                    mounts_[child].emplace_back(resolve(i, route.router), joined(route.path));
                }
            }
        }
    }
}

/// Les préfixes sous lesquels un routeur répond ; vide dès que l'un est inconnu.
std::vector<std::string> RouteTable::prefixes(const Key& router, unsigned depth) const {
    if (facts(router.first).applications.contains(router.second)) return {""};
    const auto mounted = mounts_.find(router);
    if (mounted == mounts_.end() || depth > 4) return {};
    std::vector<std::string> found;
    for (const auto& [parent, path] : mounted->second) {
        const auto above = prefixes(parent, depth + 1);
        if (above.empty()) return {};
        for (const auto& prefix : above) found.push_back(prefix + "/" + path);
    }
    return found;
}

/// Un use() sous un préfixe qui n'est ni un routeur compris ni un intermédiaire connu.
bool RouteTable::opaque(std::size_t module, const ApiRoute& route) const {
    if (route.serves) return true;
    return std::ranges::any_of(route.mounted, [&](const std::string& name) {
        const Key key = resolve(module, name);
        const ApiFacts& target = facts(key.first);
        static const std::regex middleware(
            "middleware|guard|auth|require|protect|limit|log|valid|cors|header|csrf|session",
            std::regex::icase);
        return !target.routers.contains(key.second) &&
               !target.middlewares.contains(key.second) &&
               !modules_[key.first].routing.refusers.contains(key.second) &&
               !std::regex_search(name, middleware);
    });
}

void RouteTable::collectRoute(std::size_t module, const ApiRoute& route) {
    const Key router = resolve(module, route.router);
    std::vector<std::string> above = prefixes(router);
    const bool anywhere = above.empty();
    if (anywhere) above = {""};
    if (route.method == "use") {
        if (!opaque(module, route) || route.path.empty()) return;
        for (const auto& prefix : above) {
            opaque_.push_back({anywhere, routeSegments(prefix + joined(route.path)), "", nullptr});
        }
        return;
    }
    if (route.computed) {
        computed_ = true;
        return;
    }
    const std::string path = joined(route.path);
    consumed_.emplace(module, route.offset);  // Déjà lu : n'excuse pas une autre méthode.
    // « ${base}/items » : le début est inconnu, la fin se compare.
    const bool headless = path.starts_with(kAny);
    for (const auto& prefix : above) {
        Pattern pattern{anywhere || headless,
                        routeSegments(headless ? path.substr(1) : prefix + path), route.method,
                        &route};
        // « / » ou « /:id » sous un préfixe inconnu reconnaîtrait tout.
        if (pattern.anywhere && std::ranges::all_of(pattern.segments, isWildcard)) {
            computed_ = true;
        } else {
            patterns_.push_back(std::move(pattern));
        }
    }
}

std::vector<const Pattern*> RouteTable::serving(const Segments& asked) const {
    std::vector<const Pattern*> found;
    for (const Pattern& pattern : patterns_) {
        if (matches(pattern, asked)) found.push_back(&pattern);
    }
    return found;
}

bool RouteTable::knownPrefix(const Segments& asked) const {
    return std::ranges::any_of(patterns_, [&](const Pattern& pattern) {
        return !pattern.anywhere && !pattern.segments.empty() &&
               pattern.segments.front() == asked.front();
    });
}

bool RouteTable::hidden(const Segments& asked) const {
    return std::ranges::any_of(opaque_, [&](const Pattern& pattern) {
        Segments head = asked;
        head.resize(std::min(head.size(), pattern.segments.size()));
        return matches(pattern, head);
    });
}

/// Des routes au chemin calculé existent, et celui-ci est écrit ailleurs : il est
/// peut-être dans leur liste.
bool RouteTable::listed(const Segments& asked, bool amongRoutes) const {
    if (!computed_) return false;
    for (std::size_t i = 0; i < modules_.size(); ++i) {
        if (amongRoutes && facts(i).routes.empty()) continue;
        for (const auto& [path, offset] : facts(i).literals) {
            // Un texte à trous reconnaîtrait trop de chemins pour en excuser un.
            if (consumed_.contains({i, offset}) || path.find(kAny) != std::string::npos) {
                continue;
            }
            if (matches({false, split(path), "", nullptr}, asked)) return true;
        }
    }
    return false;
}

}  // namespace dragon_eyes::web
