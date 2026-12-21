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

    /// `import a.b.C;` : le nom connu ici est le dernier.
    void qualifiedName(TSNode node) {
        for (const TSNode child : childrenOf(node)) {
            // « import a.b.* » ne dit pas ce qui sert.
            if (typeOf(child) == "asterisk") return;
        }
        for (const TSNode child : childrenOf(node)) {
            if (typeOf(child) != language_.importedName) continue;
            const std::string module = text(child);
            const std::string local = module.substr(module.rfind('.') + 1);
            module_.imports[local] = {module, "*"};
            add(node, module, {local});
        }
    }

    /// Vrai si le nœud était un import, alors entièrement traité.
    bool take(TSNode node) {
        const auto form = std::ranges::find(language_.imports, typeOf(node), &ImportForm::node);
        if (form == language_.imports.end()) return false;
        const TSNode from = form->module.empty() ? TSNode{} : field(node, form->module);
        if (language_.resolve == "suffix") {
            qualifiedName(node);
        } else if (form->module.empty()) {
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

/// Ce que la déclaration d'une fonction dit de ceux qui peuvent l'appeler.
class Visibility {
public:
    Visibility(const Language& language, std::string_view source)
        : language_(language), source_(source) {}

    /// Texte des modificateurs d'une déclaration : « private », « partial »...
    std::string modifiers(TSNode node) const {
        std::string words;
        for (const TSNode child : childrenOf(node)) {
            if (typeOf(child).find("modifier") != std::string_view::npos) {
                words += text(child) + " ";
            }
        }
        return words;
    }

    /// Vrai si la déclaration seule prouve qu'aucun autre fichier n'appelle la fonction.
    bool isPrivate(TSNode node, const std::string& name) const {
        const Privacy& rule = language_.privacy;
        if (rule.kind == "prefix") {
            return name.starts_with(rule.prefix) && !name.starts_with(rule.prefix + rule.prefix);
        }
        if (rule.kind == "lowercase") {
            return std::islower(static_cast<unsigned char>(name.front())) != 0;
        }
        if (rule.kind == "unexported") {
            return std::ranges::none_of(childrenOf(node), [&](TSNode child) {
                return typeOf(child) == rule.word;
            });
        }
        if (rule.kind != "modifier") return false;
        if (!rule.unless.empty()) {
            for (TSNode up = ts_node_parent(node); !ts_node_is_null(up); up = ts_node_parent(up)) {
                const bool cancels = language_.classes.contains(typeOf(up)) &&
                                     modifiers(up).find(rule.unless) != std::string::npos;
                if (cancels) return false;
            }
        }
        return modifiers(node).find(rule.word) != std::string::npos;
    }

    /// Une annotation inscrit souvent la fonction ailleurs : route, test, rappel.
    bool isAnnotated(TSNode node) const {
        const auto annotation = [&](TSNode child) {
            return language_.annotations.contains(typeOf(child));
        };
        // Un commentaire peut s'intercaler entre l'annotation et la fonction.
        for (TSNode before = ts_node_prev_named_sibling(node); !ts_node_is_null(before);
             before = ts_node_prev_named_sibling(before)) {
            if (annotation(before)) return true;
            if (!language_.comments.contains(typeOf(before))) break;
        }
        for (const TSNode child : childrenOf(node)) {
            if (annotation(child)) return true;
            for (const TSNode inner : childrenOf(child)) {
                if (annotation(inner)) return true;
            }
        }
        return false;
    }

    /// En Rust, « _nom » annonce une fonction volontairement inutilisée.
    bool isWaived(const std::string& name) const {
        return !language_.ignoredPrefix.empty() && name.starts_with(language_.ignoredPrefix);
    }

private:
    std::string text(TSNode node) const { return std::string(textOf(node, source_)); }

    const Language& language_;
    std::string_view source_;
};

class Reader {
public:
    Reader(const Language& language, const std::string& path, std::string_view source)
        : language_(language),
          source_(source),
          imports_(language, source, module_),
          visibility_(language, source) {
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
        if (language_.functions.contains(type) || language_.methods.contains(type)) {
            return function(node, unit, depth);
        }
        if (language_.classes.contains(type)) return classDefinition(node, unit, depth);
        if (language_.decorated.contains(type)) return decorated(node, unit, depth);
        if (language_.identifiers.contains(type)) return reference(node, unit);
        if (language_.strings.contains(type)) mentions(node, unit);
        record(node, type, unit);
        if (!control(node, type, unit, depth)) visitChildren(node, unit, depth);
    }

    /// « __all__ » et les annotations écrites en texte nomment des imports ; en PHP,
    /// « [$this, 'nom'] » appelle une méthode.
    void mentions(TSNode node, const Unit& unit) {
        const std::string_view value = textOf(node, source_);
        std::string word;
        const auto flush = [&] {
            if (word.empty()) return;
            used_.insert(word);
            if (language_.stringReferences) addReference(unit, node, {}, word, false);
            word.clear();
        };
        for (const char c : value) {
            const auto byte = static_cast<unsigned char>(c);
            if (std::isalnum(byte) != 0 || c == '_') {
                word += c;
            } else {
                flush();
            }
        }
        flush();
    }

    void decorated(TSNode node, Unit& unit, unsigned depth) {
        const bool before = unit.decorated;
        unit.decorated = true;
        visitChildren(node, unit, depth);
        unit.decorated = before;
    }

    /// Ce qu'un nœud apporte par lui-même.
    void record(TSNode node, std::string_view type, const Unit& unit) {
        CallSite site;
        if (asCall(node, language_, source_, site)) {
            addReference(unit, node, site.object, site.name, true);
        }
        const auto form = std::ranges::find(language_.members, type, &MemberForm::node);
        if (form != language_.members.end()) member(node, *form, unit);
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

    bool isCalled(TSNode node) const {
        const TSNode parent = ts_node_parent(node);
        const auto form = std::ranges::find(language_.calls, typeOf(parent), &CallForm::node);
        return form != language_.calls.end() && !form->callee.empty() &&
               ts_node_eq(field(parent, form->callee), node);
    }

    bool isSelf(TSNode node) const { return language_.self.contains(textOf(node, source_)); }

    /// `self.x` : un champ de la classe, sauf s'il est appelé.
    void member(TSNode node, const MemberForm& form, const Unit& unit) {
        module_.attributes.insert(text(field(node, form.name)));
        if (unit.index == kNone || unit.owner == kNone) return;
        if (!isSelf(field(node, form.object)) || isCalled(node)) return;
        ClassInfo& owner = module_.classes[unit.owner];
        const std::string name = text(field(node, form.name));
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

    void addParameter(TSNode node, FunctionInfo& info) const {
        const std::size_t before = info.parameters.size();
        if (language_.groupedParameters.contains(typeOf(node))) {
            for (const TSNode child : childrenOf(node)) {
                if (typeOf(child) == "identifier") info.parameters.push_back({text(child), {}});
            }
        }
        // Un paramètre sans nom (« func f(int) ») compte aussi.
        if (info.parameters.size() == before) info.parameters.push_back({text(node), {}});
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
            addParameter(child, info);
        }
        info.signature = name + "(";
        for (std::size_t i = 0; i < info.parameters.size(); ++i) {
            info.signature += (i == 0 ? "" : ", ") + info.parameters[i].name;
        }
        info.signature += ")";
        return info;
    }

    void function(TSNode node, Unit& outer, unsigned depth) {
        const std::string name = text(field(node, "name"));
        if (name.empty()) return visitChildren(node, outer, depth);
        FunctionInfo info = describe(node, name);
        const bool member = outer.directMember && outer.owner != kNone;
        const bool method = member || language_.methods.contains(typeOf(node));
        if (member) {
            ClassInfo& owner = module_.classes[outer.owner];
            info.classId = owner.id;
            info.qualifiedName = owner.name + "." + name;
            owner.methodIds.push_back(info.id);
        }
        // Une méthode au nom public peut être appelée sur n'importe quel objet ; seule une
        // déclaration « private » le dément.
        const bool hidden = visibility_.isPrivate(node, name) &&
                            (!method || language_.privacy.kind == "modifier");
        info.isReachableFromOutside = !hidden || outer.decorated || visibility_.isAnnotated(node) ||
                                      language_.entryNames.contains(name) || visibility_.isWaived(name);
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
        for (const auto& named : language_.classNames) {
            if (info.name.empty()) info.name = text(field(node, named));
        }
        info.qualifiedName = info.name;
        info.kind = "class";
        info.id = idOf(info.name, node);
        info.location = at(node);
        info.endLine = web::endLineOf(node);
        const std::size_t index = module_.classes.size();
        for (const TSNode base : childrenOf(field(node, language_.bases))) {
            if (language_.identifiers.contains(typeOf(base))) {
                module_.bases.emplace_back(index, text(base));
            }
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
        countFlat(node, type, metrics);
        const bool loop = language_.loops.contains(type);
        const bool ternary = language_.ternaries.contains(type);
        if (!loop && !ternary && !language_.branches.contains(type)) return false;
        // « else if » : la suite d'une même chaîne, sans imbrication de plus.
        const bool chained = isElseIf(node, type);
        if (!language_.switches.contains(type)) ++metrics.cyclomatic;
        metrics.cognitive += chained ? 1 : 1 + unit.nesting;
        if (ternary || chained) return false;
        metrics.maxNesting = std::max(metrics.maxNesting, ++unit.nesting);
        largestBlock(node, metrics);
        unit.loopDepth += loop ? 1 : 0;
        visitChildren(node, unit, depth);
        unit.loopDepth -= loop ? 1 : 0;
        --unit.nesting;
        return true;
    }

    /// Ce qui compte sans creuser l'imbrication.
    void countFlat(TSNode node, std::string_view type, Metrics& metrics) const {
        if (language_.cases.contains(type)) ++metrics.cyclomatic;
        if (isLogical(node, type)) {
            ++metrics.cyclomatic;
            ++metrics.cognitive;
        }
        if (language_.flatBranches.contains(type)) {
            ++metrics.cyclomatic;
            ++metrics.cognitive;
        }
        if (language_.elses.contains(type)) ++metrics.cognitive;
    }

    bool isElseIf(TSNode node, std::string_view type) const {
        const TSNode parent = ts_node_parent(node);
        if (language_.elses.contains(typeOf(parent))) return language_.branches.contains(type);
        return typeOf(parent) == type && ts_node_eq(field(parent, "alternative"), node);
    }

    bool isLogical(TSNode node, std::string_view type) const {
        if (!language_.logical.contains(type)) return false;
        return language_.logicalOperators.empty() ||
               language_.logicalOperators.contains(textOf(field(node, "operator"), source_));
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
    Visibility visibility_;
    std::set<std::string> used_;
};

}  // namespace

web::Module readFile(const Language& language, const std::string& path, std::string_view source) {
    return Reader(language, path, source).run();
}

}  // namespace dragon_eyes::generic
