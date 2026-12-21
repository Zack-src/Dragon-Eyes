#include "web/api_check.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <optional>
#include <set>

#include "web/api_table.hpp"

namespace dragon_eyes::web {

namespace {

/// Ce qu'un appel envoie, avant de savoir s'il s'agit d'une enveloppe.
struct Sent {
    UrlParts url;
    std::string method;  ///< Vide ou « ? » : inconnue.
    ApiBody body;
    int options = -1;  ///< Paramètre qui apporte la méthode et le corps.
    unsigned offset = 0;
};

/// Fonction du projet qui envoie la requête à l'adresse qu'on lui donne.
struct Wrapper {
    UrlParts prefix;
    int url = 0;
    std::string method;
    int body = -1;
    int options = -1;
};

struct Request {
    std::size_t module = 0;
    const ApiCall* call = nullptr;
    std::string base;
    std::string path;
    Segments segments;
    std::string method;
    std::optional<std::set<std::string>> keys;
};

const ApiArg* at(const ApiCall& call, int position) {
    return position >= 0 && position < static_cast<int>(call.args.size())
               ? &call.args[static_cast<std::size_t>(position)]
               : nullptr;
}

/// Méthode et corps apportés par un argument d'options.
void applyOptions(const ApiArg* options, Sent& sent) {
    if (options == nullptr) return;
    if (options->param >= 0) {
        sent.options = options->param;
        return;
    }
    if (!options->object) {
        sent.method = "?";
        return;
    }
    if (!options->method.empty()) sent.method = options->method;
    sent.options = options->spread;
    sent.body = options->body;
}

std::optional<Sent> fetched(const ApiCall& call) {
    Sent sent{call.args.front().url, "get", {}, -1, call.args.front().offset};
    applyOptions(at(call, 1), sent);
    return sent;
}

void sendBody(const ApiArg* argument, Sent& sent) {
    if (argument == nullptr) return;
    sent.body.keys = argument->keys;
    sent.body.param = argument->param;
}

/// L'adresse finit par un paramètre qui en apporte tout le chemin.
bool forwards(const UrlParts& url) {
    if (url.empty() || url.back().kind != UrlPart::Kind::Param) return false;
    return std::none_of(url.begin(), url.end() - 1, [](const UrlPart& part) {
        return part.kind == UrlPart::Kind::Text && part.text.ends_with('/');
    });
}

std::string upper(std::string text) {
    std::ranges::transform(text, text.begin(), [](char c) {
        return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    });
    return text;
}

std::string list(const std::set<std::string>& names) {
    std::string text;
    for (const auto& name : names) text += (text.empty() ? "" : ", ") + name;
    return text;
}

std::string shown(const Request& request) {
    std::string path = request.path;
    std::ranges::replace(path, kAny, '*');
    const bool known = !request.method.empty() && request.method != "?";
    return (known ? upper(request.method) + " " : std::string{}) + path;
}

class Api {
public:
    Api(std::vector<Module>& modules, const ModuleOf& moduleOf)
        : modules_(modules), table_(modules, moduleOf) {}

    void run() {
        if (table_.empty()) return;
        collectWrappers();
        collectRequests();
        judge();
    }

private:
    const ApiFacts& facts(std::size_t module) const { return modules_[module].api; }

    /// `axios.post(url, corps)`, `client.get(url)`, `axios(url, options)` ou `axios({url})`.
    std::optional<Sent> axios(std::size_t module, const ApiCall& call) const {
        const std::string& client = call.object.empty() ? call.name : call.object;
        const Key key = table_.resolve(module, client);
        const auto created = facts(key.first).clients.find(key.second);
        if (client != "axios" && created == facts(key.first).clients.end()) return std::nullopt;
        const ApiArg& first = call.args.front();
        Sent sent{first.url, call.object.empty() ? "get" : call.name, {}, -1, first.offset};
        if (call.object.empty()) {
            if (first.object) sent.url = first.target;
            applyOptions(first.object ? &first : at(call, 1), sent);
        } else if (call.name == "post" || call.name == "put" || call.name == "patch") {
            sendBody(at(call, 1), sent);
        }
        if (created != facts(key.first).clients.end() && !sent.url.empty()) {
            sent.url.insert(sent.url.begin(), created->second.begin(), created->second.end());
        }
        return sent;
    }

    std::optional<Sent> wrapped(std::size_t module, const ApiCall& call) const {
        if (!call.object.empty()) return std::nullopt;
        const auto found = wrappers_.find(table_.resolve(module, call.name));
        if (found == wrappers_.end()) return std::nullopt;
        const Wrapper& wrapper = found->second;
        const ApiArg* target = at(call, wrapper.url);
        if (target == nullptr || target->url.empty()) return std::nullopt;
        Sent sent{wrapper.prefix, wrapper.method, {}, -1, target->offset};
        sent.url.insert(sent.url.end(), target->url.begin(), target->url.end());
        sendBody(at(call, wrapper.body), sent);
        applyOptions(at(call, wrapper.options), sent);
        return sent;
    }

    std::optional<Sent> sentBy(std::size_t module, const ApiCall& call) const {
        if (call.args.empty()) return std::nullopt;
        const bool own = modules_[module].imports.contains(call.name);
        if (call.name == "fetch" && !own) return fetched(call);
        if (auto sent = axios(module, call)) return sent;
        return wrapped(module, call);
    }

    void collectWrappers() {
        // Une enveloppe peut en appeler une autre : quelques passes suffisent.
        for (int pass = 0; pass < 3; ++pass) {
            for (std::size_t i = 0; i < modules_.size(); ++i) {
                for (const ApiCall& call : facts(i).calls) wrap(i, call);
            }
        }
    }

    void wrap(std::size_t module, const ApiCall& call) {
        const auto sent = sentBy(module, call);
        if (!sent || call.function.empty() || !forwards(sent->url)) return;
        Wrapper wrapper;
        wrapper.prefix.assign(sent->url.begin(), sent->url.end() - 1);
        wrapper.url = sent->url.back().param;
        wrapper.method = sent->method;
        wrapper.body = sent->body.param;
        wrapper.options = sent->options;
        wrappers_.emplace(Key{module, call.function}, std::move(wrapper));
    }

    void collectRequests() {
        for (std::size_t i = 0; i < modules_.size(); ++i) {
            if (isTest(modules_[i].file.path)) continue;
            for (const ApiCall& call : facts(i).calls) {
                const auto sent = sentBy(i, call);
                if (!sent || forwards(sent->url)) continue;
                table_.consume(i, sent->offset);
                collect(i, call, *sent);
            }
        }
    }

    /// Ne garde que les requêtes dont le chemin se lit, vers ce qui peut être ce serveur.
    void collect(std::size_t module, const ApiCall& call, const Sent& sent) {
        Request request{module, &call, {}, {}, {}, sent.method, sent.body.keys};
        std::size_t first = 0;
        while (first < sent.url.size() && sent.url[first].kind != UrlPart::Kind::Text) {
            request.base += sent.url[first++].text;
        }
        request.path = joined({sent.url.begin() + static_cast<std::ptrdiff_t>(first),
                               sent.url.end()});
        if (!request.path.starts_with('/') || request.path.starts_with("//")) return;
        request.path.erase(std::min(request.path.find_first_of("?#"), request.path.size()));
        request.segments = split(request.path);
        if (!request.segments.empty()) requests_.push_back(std::move(request));
    }

    static bool known(const Pattern* pattern) { return !pattern->anywhere; }

    /// Une adresse de base n'est la nôtre que si la plupart de ses chemins existent ici.
    std::set<std::string> ownBases() const {
        std::map<std::string, std::pair<std::size_t, std::size_t>> counts;
        for (const Request& request : requests_) {
            auto& [served, total] = counts[request.base];
            served += std::ranges::any_of(table_.serving(request.segments), known) ? 1 : 0;
            ++total;
        }
        std::set<std::string> own;
        for (const auto& [base, count] : counts) {
            if (count.first > 0 && 2 * count.first >= count.second) own.insert(base);
        }
        return own;
    }

    void judge() {
        const auto own = ownBases();
        for (const Request& request : requests_) {
            if (!own.contains(request.base) || !table_.knownPrefix(request.segments) ||
                table_.hidden(request.segments)) continue;
            judge(request, table_.serving(request.segments));
        }
    }

    void judge(const Request& request, const std::vector<const Pattern*>& found) {
        const bool sure = !request.method.empty() && request.method != "?" &&
                          request.method != "head" && request.method != "options";
        const std::string label = shown(request);
        if (found.empty()) {
            if (!table_.listed(request.segments)) report(request, FactKind::UnknownRoute, label);
            return;
        }
        // Une route au préfixe inconnu peut être ailleurs : sa méthode ne prouve rien.
        if (!sure || !std::ranges::all_of(found, known)) return;
        std::set<std::string> accepted;
        std::vector<const Pattern*> exact;
        for (const Pattern* pattern : found) {
            accepted.insert(upper(pattern->method));
            if (pattern->method == request.method || pattern->method == "all") {
                exact.push_back(pattern);
            }
        }
        if (exact.empty()) {
            // Le chemin existe déjà : seul un fichier de routes peut l'ajouter ailleurs.
            if (!table_.listed(request.segments, true)) {
                report(request, FactKind::WrongMethod,
                       label + " (la route attend " + list(accepted) + ")");
            }
        } else if (exact.size() == 1) {
            compareBody(request, *exact.front(), label);
        }
    }

    /// Un champ envoyé sous un nom et lu sous un autre : les deux écarts à la fois.
    void compareBody(const Request& request, const Pattern& pattern, const std::string& label) {
        if (!request.keys || pattern.route == nullptr || !pattern.route->reads) return;
        const auto& read = *pattern.route->reads;
        std::set<std::string> ignored;
        std::set<std::string> missing;
        std::ranges::set_difference(*request.keys, read, std::inserter(ignored, ignored.end()));
        std::ranges::set_difference(read, *request.keys, std::inserter(missing, missing.end()));
        if (ignored.empty() || missing.empty()) return;
        report(request, FactKind::BodyMismatch,
               label + " : " + list(ignored) + " envoyé mais jamais lu, " + list(missing) +
                   " lu mais jamais envoyé");
    }

    void report(const Request& request, FactKind kind, const std::string& detail) {
        FileInfo& file = modules_[request.module].file;
        file.facts.push_back({kind, {file.path, request.call->line, request.call->column}, detail, 0});
    }

    std::vector<Module>& modules_;
    RouteTable table_;
    std::map<Key, Wrapper> wrappers_;
    std::vector<Request> requests_;
};

}  // namespace

void checkApi(std::vector<Module>& modules, const ModuleOf& moduleOf) {
    Api(modules, moduleOf).run();
}

}  // namespace dragon_eyes::web
