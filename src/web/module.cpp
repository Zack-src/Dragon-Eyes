#include "web/module.hpp"

#include <algorithm>
#include <set>

#include "util/files.hpp"
#include "web/habits.hpp"
#include "web/react.hpp"
#include "web/security.hpp"
#include "web/syntax.hpp"
#include "web/web_lexer.hpp"

namespace dragon_eyes::web {

namespace {

/// Au-delà, le code est produit par un outil ou hostile : la pile ne doit pas déborder.
constexpr unsigned kMaxDepth = 1500;
constexpr std::size_t kNone = static_cast<std::size_t>(-1);

bool isFunction(std::string_view type) {
    return type == "function_declaration" || type == "generator_function_declaration" ||
           type == "function_expression" || type == "generator_function" ||
           type == "arrow_function" || type == "method_definition";
}

bool isClass(std::string_view type) {
    return type == "class_declaration" || type == "class" || type == "abstract_class_declaration";
}

bool isLoop(std::string_view type) {
    return type == "for_statement" || type == "for_in_statement" || type == "while_statement" ||
           type == "do_statement";
}

bool isLogical(std::string_view op) {
    return op == "&&" || op == "||" || op == "??";
}

/// Fonctions qui rendent celle qu'on leur passe : elle garde le nom de la variable.
bool isWrapper(std::string_view callee) {
    static const std::set<std::string_view> names{
        "memo",       "forwardRef",       "useCallback",       "asyncHandler",
        "React.memo", "React.forwardRef", "React.useCallback", "catchAsync"};
    return names.contains(callee);
}

/// « console.error(await response.json()) » : l'attente ne sert qu'à écrire un journal.
bool isLogCall(TSNode node, std::string_view source) {
    if (typeOf(node) != "call_expression") return false;
    const std::string_view receiver = textOf(field(field(node, "function"), "object"), source);
    return receiver == "console" || receiver == "logger";
}

/// Vrai si une attente ne sert pas de condition : « if (await run()) » attend un succès ou un
/// échec, ce qui suppose les erreurs déjà rattrapées.
bool awaitsOutsideTests(TSNode function, std::string_view source) {
    std::vector<TSNode> pending{field(function, "body")};
    while (!pending.empty()) {
        const TSNode node = pending.back();
        pending.pop_back();
        if (isLogCall(node, source)) continue;
        if (typeOf(node) == "await_expression") {
            TSNode up = ts_node_parent(node);
            if (typeOf(up) != "parenthesized_expression" ||
                typeOf(ts_node_parent(up)) != "if_statement") {
                return true;
            }
        }
        for (const TSNode child : childrenOf(node)) pending.push_back(child);
    }
    return false;
}

/// Fonction async sans try à la racine de son corps : son échec remonte à l'appelant.
bool leaksErrors(TSNode function, std::string_view source) {
    const bool async = std::ranges::any_of(
        childrenOf(function), [](TSNode child) { return typeOf(child) == "async"; });
    if (!async) return false;
    const bool guarded = std::ranges::any_of(
        childrenOf(field(function, "body")),
        [](TSNode statement) { return typeOf(statement) == "try_statement"; });
    return !guarded && awaitsOutsideTests(function, source);
}

bool isClassMember(std::string_view type, std::string_view parent) {
    return type == "method_definition" || parent == "field_definition" ||
           parent == "public_field_definition";
}

/// L'appel forme à lui seul une instruction : personne ne reçoit sa promesse.
bool isDiscarded(TSNode call) {
    return typeOf(ts_node_parent(call)) == "expression_statement";
}

struct Unit {
    std::size_t index = kNone;  ///< Dans Module::functions ; kNone au niveau du fichier.
    std::size_t owner = kNone;  ///< Classe dont `this` désigne les membres.
    unsigned nesting = 0;
    unsigned loopDepth = 0;
    std::set<std::string> locals;
};

/// Texte et position des nœuds d'un fichier, et noms que leur donne le code.
class Source {
public:
    Source(const std::string& path, std::string_view source) : path_(path), source_(source) {}

    std::string_view raw(TSNode node) const { return textOf(node, source_); }

    std::string text(TSNode node) const { return std::string(textOf(node, source_)); }

    std::string unquoted(TSNode node) const {
        const std::string_view raw = textOf(node, source_);
        return raw.size() < 2 ? std::string{} : std::string(raw.substr(1, raw.size() - 2));
    }

    Location at(TSNode node) const {
        return {path_, lineOf(node), ts_node_start_point(node).column + 1};
    }

    std::string idOf(const std::string& name, TSNode node) const {
        return "js:" + path_ + "#" + name + "@" + std::to_string(lineOf(node)) + ":" +
               std::to_string(ts_node_start_point(node).column);
    }

    /// Nom d'une fonction, d'après elle-même ou d'après ce qui la reçoit. Vide si anonyme.
    std::string nameOf(TSNode node) const {
        if (const TSNode own = field(node, "name"); !ts_node_is_null(own)) return text(own);
        TSNode parent = ts_node_parent(node);
        if (typeOf(parent) == "arguments") {
            const TSNode wrapper = ts_node_parent(parent);
            if (!isWrapper(textOf(field(wrapper, "function"), source_))) return {};
            parent = ts_node_parent(wrapper);
        }
        const std::string_view type = typeOf(parent);
        if (type == "variable_declarator") return text(field(parent, "name"));
        if (type == "pair") return text(field(parent, "key"));
        if (type == "assignment_expression") return text(field(parent, "left"));
        if (type == "public_field_definition") return text(field(parent, "name"));
        if (type == "field_definition") return text(field(parent, "property"));
        return {};
    }

    /// « router.get('/x') » : au niveau du fichier, une fonction anonyme passée à un appel.
    std::string callbackName(TSNode node) const {
        const TSNode parent = ts_node_parent(node);
        if (typeOf(parent) == "export_statement") {
            return toUtf8(fromUtf8(path_).stem());
        }
        if (typeOf(parent) != "arguments") return {};
        std::string callee = text(field(ts_node_parent(parent), "function"));
        // Une chaîne d'appels « app.use(a).get » ne garde que sa fin.
        if (const auto end = callee.rfind(")."); end != std::string::npos) callee.erase(0, end + 2);
        std::erase_if(callee, [](char c) { return c == '\n' || c == '\r' || c == ' '; });
        for (const TSNode argument : childrenOf(parent)) {
            if (typeOf(argument) == "string") return callee + "(" + text(argument) + ")";
        }
        return callee + "()";
    }

    FunctionInfo describe(TSNode node, const std::string& name) const {
        FunctionInfo info;
        info.name = info.qualifiedName = name;
        info.id = idOf(name, node);
        info.location = at(node);
        info.endLine = endLineOf(node);
        info.startOffset = ts_node_start_byte(node);
        info.endOffset = ts_node_end_byte(node);
        info.isDefinition = true;
        info.metrics.lines = info.endLine - info.location.line + 1;
        const TSNode single = field(node, "parameter");
        if (!ts_node_is_null(single)) info.parameters.push_back({text(single), {}});
        for (const TSNode child : childrenOf(field(node, "parameters"))) {
            if (ts_node_is_named(child) && typeOf(child) != "comment") {
                info.parameters.push_back({text(child), {}});
            }
        }
        info.signature = info.name + "(";
        for (std::size_t i = 0; i < info.parameters.size(); ++i) {
            info.signature += (i == 0 ? "" : ", ") + info.parameters[i].name;
        }
        info.signature += ")";
        return info;
    }

    void classFields(TSNode body, ClassInfo& info) const {
        for (const TSNode member : childrenOf(body)) {
            const std::string_view type = typeOf(member);
            const bool isField = type == "field_definition" || type == "public_field_definition";
            if (!isField || isFunction(typeOf(field(member, "value")))) continue;
            Field entry;
            entry.name = text(field(member, type == "field_definition" ? "property" : "name"));
            entry.id = info.id + "." + entry.name;
            entry.location = at(member);
            info.fields.push_back(std::move(entry));
        }
    }

private:
    std::string path_;
    std::string_view source_;
};

/// Ce qu'un fichier prend aux autres et leur donne.
class Imports {
public:
    Imports(const Source& source, Module& module) : source_(source), module_(module) {}

    /// « import type », « export type » : rien n'en reste à l'exécution.
    static bool saysType(TSNode node) {
        return std::ranges::any_of(childrenOf(node), [](TSNode child) {
            return !ts_node_is_named(child) && typeOf(child) == "type";
        });
    }

    void addInclude(TSNode node, const std::string& specifier, std::vector<std::string> names) {
        Include include;
        include.typeOnly = saysType(node);
        include.spelling = specifier;
        include.line = lineOf(node);
        module_.file.includes.push_back(std::move(include));
        module_.bindings.push_back(std::move(names));
    }

    void bind(std::vector<std::string>& names, TSNode local, const std::string& specifier,
              const std::string& imported) {
        names.push_back(text(local));
        module_.imports[text(local)] = {specifier, imported};
    }

    void importStatement(TSNode node) {
        const TSNode from = field(node, "source");
        if (ts_node_is_null(from)) return;
        const std::string specifier = source_.unquoted(from);
        std::vector<std::string> names;
        for (const TSNode clause : childrenOf(node)) {
            if (typeOf(clause) != "import_clause") continue;
            for (const TSNode part : childrenOf(clause)) importPart(part, specifier, names);
        }
        addInclude(node, specifier, std::move(names));
    }

    void importPart(TSNode part, const std::string& specifier, std::vector<std::string>& names) {
        if (typeOf(part) == "identifier") bind(names, part, specifier, "default");
        for (const TSNode entry : childrenOf(part)) {
            if (typeOf(part) == "namespace_import" && typeOf(entry) == "identifier") {
                bind(names, entry, specifier, "*");
            }
            if (typeOf(entry) != "import_specifier") continue;
            const TSNode name = field(entry, "name");
            const TSNode alias = field(entry, "alias");
            bind(names, ts_node_is_null(alias) ? name : alias, specifier, text(name));
        }
    }

    void exportStatement(TSNode node) {
        const TSNode from = field(node, "source");
        if (!ts_node_is_null(from)) addInclude(node, source_.unquoted(from), {});
        const bool isDefault = std::ranges::any_of(
            childrenOf(node), [](TSNode child) { return typeOf(child) == "default"; });
        const TSNode declaration = field(node, "declaration");
        if (!ts_node_is_null(declaration)) {
            const TSNode name = field(declaration, "name");
            if (!ts_node_is_null(name)) {
                module_.exports[isDefault ? "default" : text(name)] = text(name);
            }
            for (const TSNode child : childrenOf(declaration)) {
                if (typeOf(child) != "variable_declarator") continue;
                const std::string variable = text(field(child, "name"));
                module_.exports[variable] = variable;
            }
        }
        const TSNode value = field(node, "value");
        if (typeOf(value) == "identifier") module_.exports["default"] = text(value);
        for (const TSNode clause : childrenOf(node)) {
            if (typeOf(clause) == "export_clause") exportClause(clause);
        }
    }

    void exportClause(TSNode clause) {
        for (const TSNode entry : childrenOf(clause)) {
            if (typeOf(entry) != "export_specifier") continue;
            const TSNode name = field(entry, "name");
            const TSNode alias = field(entry, "alias");
            module_.exports[text(ts_node_is_null(alias) ? name : alias)] = text(name);
        }
    }

    /// `module.exports = x`, `module.exports = {a, b}`, `exports.a = a`.
    void commonJsExport(TSNode node) {
        const std::string left = text(field(node, "left"));
        if (!left.starts_with("module.exports") && !left.starts_with("exports.")) return;
        const TSNode right = field(node, "right");
        if (typeOf(right) == "identifier") module_.exports[text(right)] = text(right);
        for (const TSNode entry : childrenOf(right)) {
            if (typeOf(entry) == "shorthand_property_identifier") {
                module_.exports[text(entry)] = text(entry);
            } else if (typeOf(entry) == "pair") {
                module_.exports[text(field(entry, "key"))] = text(field(entry, "value"));
            }
        }
    }

    /// `require("x")` et `import("x")` : une dépendance, et les noms qu'elle donne.
    void dynamicImport(TSNode node) {
        for (const TSNode argument : childrenOf(field(node, "arguments"))) {
            if (typeOf(argument) != "string") continue;
            const std::string specifier = source_.unquoted(argument);
            addInclude(node, specifier, {});
            const TSNode parent = ts_node_parent(node);
            if (typeOf(parent) != "variable_declarator") return;
            const TSNode name = field(parent, "name");
            if (typeOf(name) == "identifier") module_.imports[text(name)] = {specifier, "*"};
            for (const TSNode entry : childrenOf(name)) {
                if (typeOf(entry) != "shorthand_property_identifier_pattern") continue;
                module_.imports[text(entry)] = {specifier, text(entry)};
            }
            return;
        }
    }

private:
    std::string text(TSNode node) const { return source_.text(node); }

    const Source& source_;
    Module& module_;
};

void logical(TSNode node, const Source& source, Metrics& metrics) {
    const std::string_view op = source.raw(field(node, "operator"));
    if (!isLogical(op)) return;
    ++metrics.cyclomatic;
    // Une suite du même opérateur se lit d'un trait.
    if (source.raw(field(ts_node_parent(node), "operator")) != op) ++metrics.cognitive;
}

void largestBlock(TSNode node, Metrics& metrics) {
    const unsigned start = lineOf(node);
    const unsigned end = endLineOf(node);
    const bool partial = end - start + 1 < metrics.lines * 3 / 4;
    if (partial && end - start > metrics.largestBlockEnd - metrics.largestBlockStart) {
        metrics.largestBlockStart = start;
        metrics.largestBlockEnd = end;
    }
}

bool isBranch(std::string_view type) {
    return isLoop(type) || type == "if_statement" || type == "catch_clause" ||
           type == "ternary_expression" || type == "switch_statement";
}

/// Branches comptées sans creuser l'imbrication.
void countSimple(TSNode node, const Source& source, Metrics& metrics) {
    const std::string_view type = typeOf(node);
    if (type == "switch_case") ++metrics.cyclomatic;
    if (type == "binary_expression") logical(node, source, metrics);
    if (type != "else_clause") return;
    const bool chained = std::ranges::any_of(
        childrenOf(node), [](TSNode child) { return typeOf(child) == "if_statement"; });
    if (!chained) ++metrics.cognitive;
}

/// Une expression qu'aucune variable ne reçoit est une valeur : renvoyée, passée, rangée.
bool isValue(TSNode node) {
    const std::string_view parent = typeOf(ts_node_parent(node));
    const bool declared = typeOf(node).ends_with("_declaration") ||
                          parent == "variable_declarator" ||
                          (parent == "arguments" && ts_node_is_null(field(node, "name")));
    return !declared;
}

/// Une case à cocher ou un fichier ne se remplacent pas par un champ de texte.
bool takesText(TSNode element, const Source& source) {
    static const std::set<std::string> textual{"text",   "email", "password", "number",
                                               "search", "tel",   "url"};
    for (const TSNode attribute : childrenOf(element)) {
        if (typeOf(attribute) != "jsx_attribute") continue;
        if (source.raw(namedChild(attribute, 0)) != "type") continue;
        const TSNode value = namedChild(attribute, 1);
        return typeOf(value) == "string" && textual.contains(source.unquoted(value));
    }
    return true;
}

/// Constantes de texte du fichier, pour lire « className={BOUTON} ».
using Texts = std::map<std::string, std::string, std::less<>>;

/// Les morceaux fixes d'une expression de classes, sans les choix faits à l'exécution.
void fixedClasses(TSNode node, const Source& source, const Texts& texts, std::string& classes) {
    const std::string_view type = typeOf(node);
    if (type == "string_fragment") {
        classes += ' ';
        classes += source.raw(node);
    } else if (type == "identifier") {
        const auto known = texts.find(source.raw(node));
        if (known != texts.end()) classes += ' ' + known->second;
    } else if (type == "string" || type == "template_string" || type == "jsx_expression" ||
               type == "template_substitution") {
        for (const TSNode child : childrenOf(node)) fixedClasses(child, source, texts, classes);
    }
}

std::string classesOf(TSNode element, const Source& source, const Texts& texts) {
    std::string classes;
    for (const TSNode attribute : childrenOf(element)) {
        if (typeOf(attribute) != "jsx_attribute") continue;
        if (source.raw(namedChild(attribute, 0)) != "className") continue;
        fixedClasses(namedChild(attribute, 1), source, texts, classes);
    }
    return classes;
}

/// Au niveau du fichier : les textes nommés, et les tables « variants » d'un composant.
void readStyles(TSNode node, const Source& source, Texts& texts, std::vector<Fact>& facts) {
    const TSNode name = field(node, "name");
    const TSNode value = field(node, "value");
    if (typeOf(name) != "identifier") return;
    if (typeOf(value) == "string" || typeOf(value) == "template_string") {
        std::string classes;
        fixedClasses(value, source, texts, classes);
        texts.emplace(source.text(name), std::move(classes));
        return;
    }
    if (typeOf(value) != "object" || !source.raw(name).starts_with("variant")) return;
    for (const TSNode entry : childrenOf(value)) {
        if (typeOf(entry) != "pair") continue;
        const TSNode key = field(entry, "key");
        std::string classes;
        fixedClasses(field(entry, "value"), source, texts, classes);
        const std::string variant = typeOf(key) == "string" ? source.unquoted(key) : source.text(key);
        facts.push_back({FactKind::StyleVariant, source.at(entry), variant + '\t' + classes, 0});
    }
}

class ModuleReader {
public:
    ModuleReader(const std::string& path, std::string_view source)
        : source_(path, source), code_(source), imports_(source_, module_) {
        module_.file.path = path;
        // Une suite de tests tait et enchaîne à dessein.
        isTestFile_ = path.find(".test.") != std::string::npos ||
                      path.find(".spec.") != std::string::npos ||
                      path.find("tests/") != std::string::npos ||
                      path.find("e2e/") != std::string::npos;
    }

    Module run() {
        const LexedFile lexed = lexFile(module_.file.path, code_);
        module_.file.lines = lexed.lines;
        module_.file.codeLines = lexed.codeLines;
        module_.file.commentLines = lexed.commentLines;
        const Tree tree = parse(module_.file.path, code_);
        if (!tree) {
            module_.broken = true;
            return std::move(module_);
        }
        const TSNode root = ts_tree_root_node(tree.get());
        module_.broken = ts_node_has_error(root);
        Unit top;
        visit(root, top, 0);
        // La preuve coûte : seuls les fichiers qui assemblent des requêtes, ou qui appellent,
        // la méritent, et l'arbre doit être lu en entier.
        if (!module_.broken) module_.proofs = proveQueries(root, code_, queries_);
        if (!module_.broken) module_.routing = readRouting(root, code_);
        if (!module_.broken) module_.api = readApi(root, code_);
        markUnusedImports();
        markExports();
        return std::move(module_);
    }

private:
    FunctionInfo* current(const Unit& unit) {
        return unit.index == kNone ? nullptr : &module_.functions[unit.index];
    }

    void addReference(const Unit& unit, TSNode node, std::string object, std::string name,
                      bool call) {
        auto& list = unit.index == kNone ? module_.topLevel : module_.references[unit.index];
        list.push_back({std::move(object), std::move(name), source_.at(node), unit.loopDepth, call,
                        call && isDiscarded(node)});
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
        if (type == "comment") return;
        if (type == "import_statement") return imports_.importStatement(node);
        if (type == "export_statement") imports_.exportStatement(node);
        if (type == "interface_declaration" || type == "type_alias_declaration") {
            module_.types.insert(source_.text(field(node, "name")));
        }
        if (isFunction(type)) return function(node, unit, depth);
        if (isClass(type)) return classDeclaration(node, unit, depth);
        if (type == "identifier" || type == "shorthand_property_identifier") {
            return identifier(node, unit);
        }
        inspect(node, type, unit);
        security(node, unit);
        react(node, unit);
        if (unit.index != kNone && control(node, unit, depth)) return;
        if (type == "catch_clause") emptyCatch(node, unit);
        visitChildren(node, unit, depth);
    }

    /// Ce qu'un nœud apporte par lui-même, ses enfants étant visités ensuite.
    void inspect(TSNode node, std::string_view type, Unit& unit) {
        if (type == "variable_declarator") {
            declarator(node, unit);
            if (unit.index == kNone) readStyles(node, source_, texts_, module_.file.facts);
        }
        if (type == "assignment_expression" || type == "augmented_assignment_expression") {
            const std::string_view op = source_.raw(field(node, "operator"));
            if (op != "?\?=" && op != "||=") write(field(node, "left"), unit);
            imports_.commonJsExport(node);
        }
        if (type == "update_expression") write(field(node, "argument"), unit);
        if (type == "type_identifier") used_.insert(source_.text(node));
        if (type == "member_expression") member(node, unit);
        if (type == "call_expression" || type == "new_expression") call(node, unit);
        if (type == "jsx_opening_element" || type == "jsx_self_closing_element") jsx(node, unit);
    }

    void security(TSNode node, const Unit& unit) {
        const SecurityScope scope{code_, constants_, [this](const std::string& name) {
            const auto binding = module_.imports.find(name);
            return binding != module_.imports.end() &&
                   binding->second.specifier.ends_with("child_process");
        }};
        for (Finding& finding : inspectSecurity(node, scope)) {
            if (finding.kind == FactKind::ConcatenatedQuery) queries_.push_back(node);
            addFact({finding.kind, source_.at(node), std::move(finding.detail), unit.loopDepth},
                    unit);
        }
        if (typeOf(node) != "variable_declarator") return;
        const TSNode name = field(node, "name");
        const TSNode value = field(node, "value");
        if (typeOf(name) == "identifier" &&
            (isFixedText(value, scope) || isFromSource(value, scope))) {
            constants_.insert(source_.text(name));
        }
    }

    void react(TSNode node, const Unit& unit) {
        if (!isTestFile_) addFindings(inspectSequentialAwait(node, code_), unit);
        if (typeOf(node) != "call_expression") return;
        addFindings(inspectReactCall(node, code_), unit);
        addFindings(inspectSubscriptions(node, code_), unit);
        if (!isTestFile_) addFindings(inspectSwallowedError(node, code_), unit);
    }

    void addFindings(const std::vector<ReactFinding>& findings, const Unit& unit) {
        for (const ReactFinding& finding : findings) {
            addFact({finding.kind, source_.at(finding.node), finding.detail,
                     unit.loopDepth},
                    unit);
        }
    }

    void addFact(Fact fact, const Unit& unit) {
        if (FunctionInfo* function = current(unit)) {
            function->facts.push_back(std::move(fact));
        } else {
            module_.file.facts.push_back(std::move(fact));
        }
    }

    void identifier(TSNode node, const Unit& unit) {
        used_.insert(source_.text(node));
        const TSNode parent = ts_node_parent(node);
        const std::string_view type = typeOf(parent);
        const bool declaration = type == "variable_declarator" || type == "function_declaration" ||
                                 type == "class_declaration";
        if (declaration && ts_node_eq(field(parent, "name"), node)) return;
        addReference(unit, node, {}, source_.text(node), false);
    }

    // --- Imports et exports -----------------------------------------------------------

    void markExports() {
        std::set<std::string> exported;
        for (const auto& [name, local] : module_.exports) exported.insert(local);
        for (FunctionInfo& function : module_.functions) {
            if (!function.classId.empty() || !exported.contains(function.name)) continue;
            function.isStatic = false;
            function.isReachableFromOutside = true;
        }
    }

    void markUnusedImports() {
        for (std::size_t i = 0; i < module_.bindings.size(); ++i) {
            const auto& names = module_.bindings[i];
            // « import React » reste requis par l'ancienne transformation JSX.
            const bool used = names.empty() || std::ranges::any_of(names, [&](const auto& name) {
                return name == "React" || used_.contains(name);
            });
            module_.file.includes[i].used = used;
        }
    }

    // --- Déclarations -----------------------------------------------------------------

    void declarator(TSNode node, Unit& unit) {
        const TSNode name = field(node, "name");
        if (typeOf(name) != "identifier") return;
        if (unit.index != kNone) {
            unit.locals.insert(source_.text(name));
            return;
        }
        const std::string_view value = typeOf(field(node, "value"));
        const bool constant = source_.raw(ts_node_parent(node)).starts_with("const");
        if (constant || isFunction(value) || isClass(value)) return;
        GlobalInfo global;
        global.name = global.qualifiedName = source_.text(name);
        global.id = source_.idOf(global.name, node);
        global.location = source_.at(name);
        global.isStatic = true;
        module_.globals.push_back(std::move(global));
    }

    void write(TSNode target, const Unit& unit) {
        FunctionInfo* function = current(unit);
        if (function == nullptr || typeOf(target) != "identifier") return;
        const std::string name = source_.text(target);
        if (unit.locals.contains(name)) return;
        const auto global = std::ranges::find(module_.globals, name, &GlobalInfo::name);
        if (global != module_.globals.end()) {
            function->globals.push_back({global->id, source_.at(target), true});
        }
    }

    void function(TSNode node, Unit& outer, unsigned depth) {
        std::string name = source_.nameOf(node);
        const bool anonymous = name.empty();
        if (anonymous && outer.index == kNone) name = source_.callbackName(node);
        if (name.empty()) {
            // Fonction anonyme : elle fait partie de celle qui l'entoure.
            visitChildren(node, outer, depth);
            return;
        }
        const std::string_view parent = typeOf(ts_node_parent(node));
        const std::string_view type = typeOf(node);
        const bool method = isClassMember(type, parent);
        FunctionInfo info = source_.describe(node, name);
        if (method && outer.owner != kNone) {
            ClassInfo& owner = module_.classes[outer.owner];
            info.classId = owner.id;
            info.qualifiedName = owner.name + "." + name;
            info.isConstructor = name == "constructor";
            owner.methodIds.push_back(info.id);
        }
        // Méthodes, propriétés d'objet et fonctions de rappel sont appelées sans être nommées.
        info.isReachableFromOutside = (anonymous && outer.index == kNone) || method ||
                                      isValue(node);
        info.isStatic = !info.isReachableFromOutside;

        Unit inner;
        inner.index = module_.functions.size();
        inner.owner = type == "arrow_function" || method ? outer.owner : kNone;
        if (leaksErrors(node, code_)) module_.unguarded.insert(info.id);
        module_.functions.push_back(std::move(info));
        module_.references.emplace_back();
        module_.flows.push_back(analyzeFlow(node, module_.file.path, code_));
        if (isComponentOrHook(name)) addFindings(inspectComponent(node, code_), inner);
        addFindings(inspectStateMutations(node, name, code_), inner);
        for (const TSNode child : childrenOf(node)) {
            if (!ts_node_eq(child, field(node, "name"))) visit(child, inner, depth + 1);
        }
    }

    void classDeclaration(TSNode node, Unit& outer, unsigned depth) {
        ClassInfo info;
        const TSNode name = field(node, "name");
        info.name = ts_node_is_null(name) ? source_.nameOf(node) : source_.text(name);
        if (info.name.empty()) info.name = toUtf8(fromUtf8(module_.file.path).stem());
        info.qualifiedName = info.name;
        info.kind = "class";
        info.id = source_.idOf(info.name, node);
        info.location = source_.at(node);
        info.endLine = endLineOf(node);
        const std::size_t index = module_.classes.size();
        for (const TSNode child : childrenOf(node)) {
            if (typeOf(child) == "class_heritage") heritage(child, index);
            if (typeOf(child) == "class_body") source_.classFields(child, info);
        }
        module_.classes.push_back(std::move(info));
        const std::size_t previous = outer.owner;
        outer.owner = index;
        for (const TSNode child : childrenOf(node)) {
            if (!ts_node_eq(child, name)) visit(child, outer, depth + 1);
        }
        outer.owner = previous;
    }

    void heritage(TSNode node, std::size_t index) {
        for (const TSNode child : childrenOf(node)) {
            if (typeOf(child) == "identifier") module_.bases.emplace_back(index, source_.text(child));
            if (typeOf(child) == "extends_clause") heritage(child, index);
        }
    }

    // --- Expressions ------------------------------------------------------------------

    void member(TSNode node, const Unit& unit) {
        FunctionInfo* function = current(unit);
        if (function == nullptr || unit.owner == kNone) return;
        if (typeOf(field(node, "object")) != "this") return;
        const TSNode parent = ts_node_parent(node);
        if (typeOf(parent) == "call_expression" && ts_node_eq(field(parent, "function"), node)) {
            return;
        }
        const std::string id =
            module_.classes[unit.owner].id + "." + source_.text(field(node, "property"));
        function->fieldsUsed.push_back(id);
        function->fieldsRead.push_back(id);
    }

    void call(TSNode node, const Unit& unit) {
        const bool isNew = typeOf(node) == "new_expression";
        const TSNode callee = field(node, isNew ? "constructor" : "function");
        const std::string_view type = typeOf(callee);
        if (type == "import" || (type == "identifier" && source_.text(callee) == "require")) {
            imports_.dynamicImport(node);
        } else if (type == "identifier") {
            addReference(unit, node, {}, source_.text(callee), true);
        } else if (type == "member_expression") {
            const TSNode object = field(callee, "object");
            if (typeOf(object) == "identifier" || typeOf(object) == "this") {
                addReference(unit, node, source_.text(object), source_.text(field(callee, "property")), true);
            }
        }
    }

    void jsx(TSNode node, const Unit& unit) {
        const TSNode name = field(node, "name");
        if (typeOf(name) == "member_expression") {
            used_.insert(source_.text(field(name, "object")));
        } else if (typeOf(name) == "identifier") {
            addReference(unit, node, {}, source_.text(name), true);
            rawElement(node, source_.text(name), unit);
        }
    }

    /// « <button> » : à comparer plus tard aux composants partagés du projet.
    void rawElement(TSNode node, const std::string& tag, const Unit& unit) {
        static const std::set<std::string> replaceable{"button",   "input", "select",
                                                       "textarea", "table", "dialog"};
        if (!replaceable.contains(tag) || (tag == "input" && !takesText(node, source_))) return;
        addFact({FactKind::RawElement, source_.at(node),
                 tag + '\t' + classesOf(node, source_, texts_), unit.loopDepth},
                unit);
    }


    void emptyCatch(TSNode node, const Unit& unit) {
        const auto body = childrenOf(field(node, "body"));
        // Un commentaire suffit à dire que le silence est voulu.
        if (std::ranges::any_of(body, [](TSNode child) { return ts_node_is_named(child); })) return;
        addFact({FactKind::EmptyCatch, source_.at(node), {}, unit.loopDepth}, unit);
    }

    // --- Complexité -------------------------------------------------------------------

    /// Vrai si le nœud est une structure de contrôle, alors entièrement visitée ici.
    bool control(TSNode node, Unit& unit, unsigned depth) {
        const std::string_view type = typeOf(node);
        Metrics& metrics = module_.functions[unit.index].metrics;
        countSimple(node, source_, metrics);
        if (!isBranch(type)) return false;
        const bool loop = isLoop(type);
        const bool elseIf =
            type == "if_statement" && typeOf(ts_node_parent(node)) == "else_clause";
        if (type != "switch_statement") ++metrics.cyclomatic;
        metrics.cognitive += elseIf ? 1 : 1 + unit.nesting;
        if (type == "catch_clause") emptyCatch(node, unit);
        const bool nests = !elseIf && type != "ternary_expression";
        if (nests) {
            metrics.maxNesting = std::max(metrics.maxNesting, ++unit.nesting);
            largestBlock(node, metrics);
        }
        unit.loopDepth += loop ? 1 : 0;
        visitChildren(node, unit, depth);
        unit.loopDepth -= loop ? 1 : 0;
        unit.nesting -= nests ? 1 : 0;
        return true;
    }

    Source source_;
    std::string_view code_;
    Module module_;
    Imports imports_;
    std::set<std::string> used_;
    Texts texts_;
    std::set<std::string> constants_;
    std::vector<TSNode> queries_;
    bool isTestFile_ = false;
};

}  // namespace

Module readModule(const std::string& path, std::string_view source) {
    return ModuleReader(path, source).run();
}

}  // namespace dragon_eyes::web
