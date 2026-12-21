#include "generic/reader.hpp"

#include <algorithm>
#include <cctype>
#include <set>
#include <utility>

#include "generic/checks.hpp"
#include "web/syntax.hpp"
#include "web/web_lexer.hpp"

namespace dragon_eyes::generic {

using web::childrenOf;
using web::field;
using web::lineOf;
using web::textOf;
using web::typeOf;

namespace {

constexpr unsigned kMaxDepth = 1500;
constexpr std::size_t kNone = static_cast<std::size_t>(-1);

struct Unit {
    std::size_t index = kNone;  ///< Dans Module::functions ; kNone au niveau du fichier.
    std::size_t owner = kNone;  ///< Classe dont `self` désigne les membres.
    bool directMember = false;  ///< Les fonctions rencontrées sont des méthodes de `owner`.
    bool decorated = false;
    unsigned nesting = 0;
    unsigned loopDepth = 0;
};

/// Imports d'un fichier : une inclusion par module.
class Imports {
public:
    Imports(const Language& language, std::string_view source, web::Module& module)
        : language_(language), source_(source), module_(module) {}

    /// Vrai si le nœud était un import, alors entièrement traité.
    bool take(TSNode node) {
        const auto form = std::ranges::find(language_.imports, typeOf(node), &ImportForm::node);
        if (form == language_.imports.end()) return false;
        const TSNode from = form->module.empty() ? TSNode{} : field(node, form->module);
        if (form->module.empty()) {
            for (const TSNode child : childrenOf(node)) wholeModule(child);
        } else if (!ts_node_is_null(from)) {
            someNames(node, from);
        }
        return true;
    }

private:
    std::string text(TSNode node) const { return std::string(textOf(node, source_)); }

    /// Nom importé et nom sous lequel il est connu ici ; faux si le nœud n'est pas un nom.
    bool named(TSNode node, std::string& imported, std::string& local) const {
        const std::string_view type = typeOf(node);
        if (type == language_.importedName) {
            imported = local = text(node);
            return true;
        }
        if (type != language_.aliasedName) return false;
        imported = text(field(node, "name"));
        local = text(field(node, "alias"));
        return true;
    }

    /// Marqué comme voulu, ou essayé pour savoir si le module existe.
    bool isDeliberate(TSNode node) const {
        for (TSNode up = ts_node_parent(node); !ts_node_is_null(up); up = ts_node_parent(up)) {
            if (language_.guards.contains(typeOf(up))) return true;
        }
        if (language_.keepImport.empty()) return false;
        const std::size_t end = source_.find('\n', ts_node_end_byte(node));
        const std::size_t start = ts_node_start_byte(node);
        return source_.substr(start, std::min(end, source_.size()) - start)
                   .find(language_.keepImport) != std::string_view::npos;
    }

    void add(TSNode node, std::string module, std::vector<std::string> names) {
        Include include;
        // Provisoire : « used » vaut ici « à ne pas signaler ».
        include.used = isDeliberate(node);
        include.spelling = std::move(module);
        include.line = lineOf(node);
        module_.file.includes.push_back(std::move(include));
        module_.bindings.push_back(std::move(names));
    }

    /// `import a.b` ou `import a.b as c`.
    void wholeModule(TSNode node) {
        std::string imported;
        std::string local;
        if (!named(node, imported, local)) return;
        // « import a.b » ne fait connaître que « a ».
        local = local.substr(0, local.find('.'));
        module_.imports[local] = {imported, "*"};
        add(node, imported, {local});
    }

    /// `from a import b, c as d`.
    void someNames(TSNode node, TSNode from) {
        const std::string module = text(from);
        std::vector<std::string> names;
        for (const TSNode child : childrenOf(node)) {
            std::string imported;
            std::string local;
            if (ts_node_eq(child, from) || !named(child, imported, local)) continue;
            module_.imports[local] = {module, imported};
            names.push_back(local);
        }
        add(node, module, std::move(names));
    }

    const Language& language_;
    std::string_view source_;
    web::Module& module_;
};

class Reader {
public:
    Reader(const Language& language, const std::string& path, std::string_view source)
        : language_(language), source_(source), imports_(language, source, module_) {
        module_.file.path = path;
    }

    web::Module run() {
        const LexedFile lexed = lexFile(module_.file.path, source_);
        module_.file.lines = lexed.lines;
        module_.file.codeLines = lexed.codeLines;
        module_.file.commentLines = lexed.commentLines;
        const web::Tree tree = web::parseWith(language_.grammar, source_);
        if (!tree) {
            module_.broken = true;
            return std::move(module_);
        }
        const TSNode root = ts_tree_root_node(tree.get());
        module_.broken = ts_node_has_error(root);
        Unit top;
        visit(root, top, 0);
        markUnusedImports();
        return std::move(module_);
    }

private:
    std::string text(TSNode node) const { return std::string(textOf(node, source_)); }

    Location at(TSNode node) const {
        return {module_.file.path, lineOf(node), ts_node_start_point(node).column + 1};
    }

    std::string idOf(const std::string& name, TSNode node) const {
        return module_.file.path + "#" + name + "@" + std::to_string(lineOf(node)) + ":" +
               std::to_string(ts_node_start_point(node).column);
    }

    void visitChildren(TSNode node, Unit& unit, unsigned depth) {
        for (const TSNode child : childrenOf(node)) visit(child, unit, depth + 1);
    }

    void visit(TSNode node, Unit& unit, unsigned depth) {
        if (depth > kMaxDepth) {
            module_.broken = true;
            return;
        }
        if (!ts_node_is_named(node)) return;
        const std::string_view type = typeOf(node);
        if (language_.comments.contains(type) || imports_.take(node)) return;
        if (language_.functions.contains(type)) return function(node, unit, depth);
        if (language_.classes.contains(type)) return classDefinition(node, unit, depth);
        if (language_.decorated.contains(type)) return decorated(node, unit, depth);
        if (type == "identifier") return reference(node, unit);
        if (language_.strings.contains(type)) mentions(node);
        record(node, type, unit);
        if (!control(node, type, unit, depth)) visitChildren(node, unit, depth);
    }

    /// « __all__ » et les annotations écrites en texte nomment des imports.
    void mentions(TSNode node) {
        const std::string_view value = textOf(node, source_);
        std::string word;
        for (const char c : value) {
            const auto byte = static_cast<unsigned char>(c);
            if (std::isalnum(byte) != 0 || c == '_') {
                word += c;
            } else if (!word.empty()) {
                used_.insert(std::exchange(word, {}));
            }
        }
        if (!word.empty()) used_.insert(word);
    }

    void decorated(TSNode node, Unit& unit, unsigned depth) {
        const bool before = unit.decorated;
        unit.decorated = true;
        visitChildren(node, unit, depth);
        unit.decorated = before;
    }

    /// Ce qu'un nœud apporte par lui-même.
    void record(TSNode node, std::string_view type, const Unit& unit) {
        if (type == language_.callNode) call(node, unit);
        if (type == language_.memberNode) member(node, unit);
        for (Finding& finding : inspect(node, language_, source_)) {
            Fact fact{finding.kind, at(node), std::move(finding.detail), unit.loopDepth};
            if (unit.index == kNone) {
                module_.file.facts.push_back(std::move(fact));
            } else {
                module_.functions[unit.index].facts.push_back(std::move(fact));
            }
        }
    }

    void addReference(const Unit& unit, TSNode node, std::string object, std::string name,
                      bool called) {
        auto& list = unit.index == kNone ? module_.topLevel : module_.references[unit.index];
        list.push_back({std::move(object), std::move(name), at(node), unit.loopDepth, called});
    }

    void reference(TSNode node, const Unit& unit) {
        used_.insert(text(node));
        addReference(unit, node, {}, text(node), false);
    }

    void call(TSNode node, const Unit& unit) {
        const TSNode callee = field(node, language_.callee);
        if (typeOf(callee) == "identifier") {
            addReference(unit, node, {}, text(callee), true);
        } else if (typeOf(callee) == language_.memberNode) {
            const TSNode object = field(callee, language_.memberObject);
            if (typeOf(object) == "identifier") {
                addReference(unit, node, text(object), text(field(callee, language_.memberName)),
                             true);
            }
        }
    }

    bool isSelf(TSNode node) const { return language_.self.contains(textOf(node, source_)); }

    /// `self.x` : un champ de la classe, sauf s'il est appelé.
    void member(TSNode node, const Unit& unit) {
        module_.attributes.insert(text(field(node, language_.memberName)));
        if (unit.index == kNone || unit.owner == kNone) return;
        if (!isSelf(field(node, language_.memberObject))) return;
        const TSNode parent = ts_node_parent(node);
        if (typeOf(parent) == language_.callNode &&
            ts_node_eq(field(parent, language_.callee), node)) {
            return;
        }
        ClassInfo& owner = module_.classes[unit.owner];
        const std::string name = text(field(node, language_.memberName));
        const std::string id = owner.id + "." + name;
        if (std::ranges::find(owner.fields, name, &Field::name) == owner.fields.end()) {
            Field entry;
            entry.id = id;
            entry.name = name;
            entry.location = at(node);
            owner.fields.push_back(std::move(entry));
        }
        module_.functions[unit.index].fieldsUsed.push_back(id);
        module_.functions[unit.index].fieldsRead.push_back(id);
    }

    FunctionInfo describe(TSNode node, const std::string& name) const {
        FunctionInfo info;
        info.name = info.qualifiedName = name;
        info.id = idOf(name, node);
        info.location = at(node);
        info.endLine = web::endLineOf(node);
        info.startOffset = ts_node_start_byte(node);
        info.endOffset = ts_node_end_byte(node);
        info.isDefinition = true;
        info.metrics.lines = info.endLine - info.location.line + 1;
        for (const TSNode child : childrenOf(field(node, "parameters"))) {
            const bool implicit = info.parameters.empty() && isSelf(child);
            if (!ts_node_is_named(child) || implicit ||
                language_.comments.contains(typeOf(child))) {
                continue;
            }
            info.parameters.push_back({text(child), {}});
        }
        info.signature = name + "(";
        for (std::size_t i = 0; i < info.parameters.size(); ++i) {
            info.signature += (i == 0 ? "" : ", ") + info.parameters[i].name;
        }
        info.signature += ")";
        return info;
    }

    /// Seul un nom marqué privé prouve qu'aucun autre code n'est censé appeler la fonction.
    bool isPrivate(const std::string& name) const {
        const std::string& prefix = language_.privatePrefix;
        return !prefix.empty() && name.starts_with(prefix) && !name.starts_with(prefix + prefix);
    }

    void function(TSNode node, Unit& outer, unsigned depth) {
        const std::string name = text(field(node, "name"));
        if (name.empty()) return visitChildren(node, outer, depth);
        FunctionInfo info = describe(node, name);
        const bool method = outer.directMember && outer.owner != kNone;
        if (method) {
            ClassInfo& owner = module_.classes[outer.owner];
            info.classId = owner.id;
            info.qualifiedName = owner.name + "." + name;
            owner.methodIds.push_back(info.id);
        }
        // Un décorateur inscrit souvent la fonction ailleurs : route, commande, rappel.
        info.isReachableFromOutside = method || outer.decorated || !isPrivate(name);
        info.isStatic = !info.isReachableFromOutside;

        Unit inner;
        inner.index = module_.functions.size();
        inner.owner = outer.owner;
        module_.functions.push_back(std::move(info));
        module_.references.emplace_back();
        for (const TSNode child : childrenOf(node)) {
            if (!ts_node_eq(child, field(node, "name"))) visit(child, inner, depth + 1);
        }
    }

    void classDefinition(TSNode node, const Unit& outer, unsigned depth) {
        ClassInfo info;
        info.name = info.qualifiedName = text(field(node, "name"));
        info.kind = "class";
        info.id = idOf(info.name, node);
        info.location = at(node);
        info.endLine = web::endLineOf(node);
        const std::size_t index = module_.classes.size();
        for (const TSNode base : childrenOf(field(node, language_.bases))) {
            if (typeOf(base) == "identifier") module_.bases.emplace_back(index, text(base));
        }
        module_.classes.push_back(std::move(info));
        Unit body = outer;
        body.owner = index;
        body.directMember = true;
        for (const TSNode child : childrenOf(node)) {
            if (!ts_node_eq(child, field(node, "name"))) visit(child, body, depth + 1);
        }
    }

    /// Complexité. Vrai si le nœud est une structure de contrôle, alors entièrement visitée ici.
    bool control(TSNode node, std::string_view type, Unit& unit, unsigned depth) {
        if (unit.index == kNone) return false;
        Metrics& metrics = module_.functions[unit.index].metrics;
        countFlat(type, metrics);
        const bool loop = language_.loops.contains(type);
        const bool ternary = language_.ternaries.contains(type);
        if (!loop && !ternary && !language_.branches.contains(type)) return false;
        if (type.find("match") == std::string_view::npos) ++metrics.cyclomatic;
        metrics.cognitive += 1 + unit.nesting;
        if (ternary) return false;
        metrics.maxNesting = std::max(metrics.maxNesting, ++unit.nesting);
        largestBlock(node, metrics);
        unit.loopDepth += loop ? 1 : 0;
        visitChildren(node, unit, depth);
        unit.loopDepth -= loop ? 1 : 0;
        --unit.nesting;
        return true;
    }

    /// Ce qui compte sans creuser l'imbrication.
    void countFlat(std::string_view type, Metrics& metrics) const {
        if (language_.cases.contains(type)) ++metrics.cyclomatic;
        if (language_.logical.contains(type)) {
            ++metrics.cyclomatic;
            ++metrics.cognitive;
        }
        if (language_.flatBranches.contains(type)) {
            ++metrics.cyclomatic;
            ++metrics.cognitive;
        }
        if (language_.elses.contains(type)) ++metrics.cognitive;
    }

    static void largestBlock(TSNode node, Metrics& metrics) {
        const unsigned start = lineOf(node);
        const unsigned end = web::endLineOf(node);
        const bool partial = end - start + 1 < metrics.lines * 3 / 4;
        if (partial && end - start > metrics.largestBlockEnd - metrics.largestBlockStart) {
            metrics.largestBlockStart = start;
            metrics.largestBlockEnd = end;
        }
    }

    /// Un fichier de paquet réexporte ce qu'il importe.
    void markUnusedImports() {
        const std::string marker = "/" + language_.packageFile + ".";
        const bool package = !language_.packageFile.empty() &&
                             ("/" + module_.file.path).find(marker) != std::string::npos;
        for (std::size_t i = 0; i < module_.bindings.size(); ++i) {
            const auto& names = module_.bindings[i];
            // « __future__ » agit par sa seule présence.
            const bool implicit = package || names.empty() || module_.file.includes[i].used ||
                                  module_.file.includes[i].spelling.starts_with("__");
            module_.file.includes[i].used =
                implicit || std::ranges::any_of(names, [&](const std::string& name) {
                    return used_.contains(name);
                });
        }
    }

    const Language& language_;
    std::string_view source_;
    web::Module module_;
    Imports imports_;
    std::set<std::string> used_;
};

}  // namespace

web::Module readFile(const Language& language, const std::string& path, std::string_view source) {
    return Reader(language, path, source).run();
}

}  // namespace dragon_eyes::generic
