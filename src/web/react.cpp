#include "web/react.hpp"

#include <algorithm>
#include <cctype>
#include <set>
#include <sstream>

#include "web/syntax.hpp"

namespace dragon_eyes::web {

namespace {

/// Au-delà, le code est produit par un outil ou hostile : la pile ne doit pas déborder.
constexpr unsigned kMaxDepth = 1000;

using Names = std::set<std::string>;

bool isUpper(char c) {
    return std::isupper(static_cast<unsigned char>(c)) != 0;
}

bool isHookName(std::string_view name) {
    return name.size() > 3 && name.starts_with("use") && isUpper(name[3]);
}

bool isFunctionNode(std::string_view type) {
    return type == "arrow_function" || type == "function_expression" ||
           type == "function_declaration" || type == "method_definition" ||
           type == "generator_function" || type == "generator_function_declaration";
}

bool isJsx(std::string_view type) {
    return type == "jsx_element" || type == "jsx_self_closing_element" || type == "jsx_fragment";
}

/// « useState » pour `useState()` comme pour `React.useState()`, sinon vide.
std::string_view hookOf(TSNode call, std::string_view source) {
    if (typeOf(call) != "call_expression") return {};
    TSNode callee = field(call, "function");
    if (typeOf(callee) == "member_expression") {
        if (textOf(field(callee, "object"), source) != "React") return {};
        callee = field(callee, "property");
    }
    const std::string_view name = textOf(callee, source);
    return isHookName(name) ? name : std::string_view{};
}

std::vector<TSNode> argumentsOf(TSNode call) {
    std::vector<TSNode> arguments;
    for (const TSNode child : childrenOf(field(call, "arguments"))) {
        if (ts_node_is_named(child) && typeOf(child) != "comment") arguments.push_back(child);
    }
    return arguments;
}

/// Noms qu'introduit une déclaration : `a`, `{ b, c: d }`, `[e, ...f]`.
void namesIn(TSNode pattern, std::string_view source, Names& names) {
    walk(pattern, [&](TSNode node) {
        const std::string_view type = typeOf(node);
        if (type == "identifier" || type == "shorthand_property_identifier_pattern") {
            names.emplace(textOf(node, source));
        }
    });
}

// --- Ordre des hooks ------------------------------------------------------------------------

/// Ce qu'un nœud de ce type contient peut s'exécuter zéro ou plusieurs fois.
bool isRepeatable(std::string_view type) {
    static const std::set<std::string_view> types{"for_statement",    "for_in_statement",
                                                  "while_statement",  "do_statement",
                                                  "switch_statement", "catch_clause"};
    return types.contains(type);
}

class HookOrder {
public:
    HookOrder(std::string_view source, std::vector<ReactFinding>& found)
        : source_(source), found_(found) {}

    void visit(TSNode node, bool conditional, unsigned depth) {
        if (depth > kMaxDepth || !ts_node_is_named(node)) return;
        const std::string_view type = typeOf(node);
        if (const std::string_view hook = hookOf(node, source_); !hook.empty()) {
            report(node, hook, conditional);
        }
        if (isFunctionNode(type)) return nested(node, depth);
        if (type == "if_statement" || type == "ternary_expression") return branch(node, depth);
        if (type == "binary_expression") return shortCircuit(node, conditional, depth);
        const bool repeated = isRepeatable(type);
        for (const TSNode child : childrenOf(node)) {
            visit(child, conditional || repeated, depth + 1);
        }
        if (type == "return_statement") returned_ = true;
    }

private:
    void report(TSNode call, std::string_view hook, bool conditional) {
        if (!conditional && !returned_) return;
        const std::string where = conditional ? " sous condition, en boucle ou dans un rappel"
                                              : " après un retour anticipé";
        found_.push_back({FactKind::HookOrder, call, std::string(hook) + "()" + where});
    }

    /// Un rappel peut s'exécuter zéro ou plusieurs fois ; un composant se juge à part.
    void nested(TSNode function, unsigned depth) {
        if (isComponentOrHook(nameOf(function))) return;
        const bool before = returned_;
        for (const TSNode child : childrenOf(function)) visit(child, true, depth + 1);
        returned_ = before;  // Ses retours ne quittent pas le composant.
    }

    /// « const Barre = memo((props) => ...) » : le composant porte le nom de la variable.
    std::string_view nameOf(TSNode function) const {
        if (const TSNode own = field(function, "name"); !ts_node_is_null(own)) {
            return textOf(own, source_);
        }
        TSNode parent = ts_node_parent(function);
        while (typeOf(parent) == "arguments") {
            const TSNode call = ts_node_parent(parent);
            const std::string_view wrapper = textOf(field(call, "function"), source_);
            if (!wrapper.ends_with("memo") && !wrapper.ends_with("forwardRef") &&
                wrapper != "observer") {
                return {};
            }
            parent = ts_node_parent(call);
        }
        return typeOf(parent) == "variable_declarator" ? textOf(field(parent, "name"), source_)
                                                       : std::string_view{};
    }

    void branch(TSNode node, unsigned depth) {
        const TSNode condition = field(node, "condition");
        for (const TSNode child : childrenOf(node)) {
            visit(child, !ts_node_eq(child, condition), depth + 1);
        }
    }

    void shortCircuit(TSNode node, bool conditional, unsigned depth) {
        const std::string_view op = textOf(field(node, "operator"), source_);
        const bool lazy = op == "&&" || op == "||" || op == "??";
        visit(field(node, "left"), conditional, depth + 1);
        visit(field(node, "right"), conditional || lazy, depth + 1);
    }

    std::string_view source_;
    std::vector<ReactFinding>& found_;
    bool returned_ = false;
};

// --- Dépendances des effets -----------------------------------------------------------------

/// Valeur que React garantit identique d'un rendu à l'autre, ou écrite dans le code.
bool isStableValue(TSNode value, std::string_view source) {
    const std::string_view type = typeOf(value);
    if (type == "string" || type == "number" || type == "true" || type == "false") return true;
    return hookOf(value, source) == "useRef";
}

/// Noms d'un composant qui changent d'un rendu à l'autre, pour une déclaration de son corps.
void declaredNames(TSNode declarator, std::string_view source, Names& names) {
    const TSNode name = field(declarator, "name");
    const TSNode value = field(declarator, "value");
    if (isStableValue(value, source)) return;
    const std::string_view hook = hookOf(value, source);
    const bool setter =
        hook == "useState" || hook == "useReducer" || hook == "useTransition" ||
        hook == "useActionState";
    if (!setter || typeOf(name) != "array_pattern") return namesIn(name, source, names);
    // « const [valeur, modifier] » : seule la valeur change.
    const TSNode first = namedChild(name, 0);
    if (!ts_node_is_null(first)) namesIn(first, source, names);
}

Names componentNames(TSNode function, std::string_view source) {
    Names names;
    namesIn(field(function, "parameters"), source, names);
    namesIn(field(function, "parameter"), source, names);
    for (const TSNode statement : childrenOf(field(function, "body"))) {
        const std::string_view type = typeOf(statement);
        if (type == "function_declaration") {
            names.emplace(textOf(field(statement, "name"), source));
        }
        if (type != "lexical_declaration" && type != "variable_declaration") continue;
        for (const TSNode child : childrenOf(statement)) {
            if (typeOf(child) == "variable_declarator") declaredNames(child, source, names);
        }
    }
    return names;
}

/// Noms lus par le rappel et qu'il ne déclare pas lui-même.
Names readBy(TSNode callback, std::string_view source) {
    Names read;
    Names own;
    walk(callback, [&](TSNode node) {
        const std::string_view type = typeOf(node);
        if (type == "identifier" || type == "shorthand_property_identifier") {
            read.emplace(textOf(node, source));
        }
        if (type == "variable_declarator") namesIn(field(node, "name"), source, own);
        if (isFunctionNode(type)) {
            namesIn(field(node, "parameters"), source, own);
            namesIn(field(node, "parameter"), source, own);
        }
        if (type == "catch_clause") namesIn(field(node, "parameter"), source, own);
    });
    for (const auto& name : own) read.erase(name);
    return read;
}

/// Le commentaire d'ESLint vaut ici aussi.
bool isWaived(TSNode node, std::string_view source) {
    const std::size_t start = ts_node_start_byte(node);
    std::size_t from = source.rfind('\n', start);
    if (from != std::string_view::npos && from > 0) from = source.rfind('\n', from - 1);
    if (from == std::string_view::npos) from = 0;
    const std::size_t end = std::min(source.find('\n', start), source.size());
    return source.substr(from, end - from).find("react-hooks/exhaustive-deps") !=
           std::string_view::npos;
}

void checkDependencies(TSNode call, const Names& component, std::string_view source,
                       std::vector<ReactFinding>& found) {
    const std::string_view hook = hookOf(call, source);
    if (hook != "useEffect" && hook != "useLayoutEffect" && hook != "useCallback" &&
        hook != "useMemo") {
        return;
    }
    const std::vector<TSNode> arguments = argumentsOf(call);
    if (arguments.size() < 2 || typeOf(arguments[1]) != "array" ||
        !isFunctionNode(typeOf(arguments[0])) || isWaived(arguments[1], source)) {
        return;
    }
    Names listed;
    namesIn(arguments[1], source, listed);
    std::string missing;
    for (const auto& name : readBy(arguments[0], source)) {
        if (!component.contains(name) || listed.contains(name)) continue;
        missing += (missing.empty() ? "" : ", ") + name;
    }
    if (!missing.empty()) {
        found.push_back(
            {FactKind::EffectDependencies, arguments[1], std::string(hook) + " : " + missing});
    }
}

// --- Composants et listes -------------------------------------------------------------------

/// Instruction dont les enfants peuvent contenir un `return`.
bool holdsStatements(std::string_view type) {
    static const std::set<std::string_view> types{
        "statement_block", "if_statement", "else_clause",    "switch_statement",
        "switch_body",     "switch_case",  "switch_default", "try_statement"};
    return types.contains(type);
}

/// Expressions rendues par une fonction, à travers parenthèses, conditions et `return`.
std::vector<TSNode> resultsOf(TSNode function) {
    std::vector<TSNode> results;
    std::vector<TSNode> pending{field(function, "body")};
    while (!pending.empty()) {
        const TSNode node = pending.back();
        pending.pop_back();
        const std::string_view type = typeOf(node);
        if (isFunctionNode(type)) continue;
        if (type == "parenthesized_expression" || type == "return_statement") {
            pending.push_back(namedChild(node, 0));
        } else if (type == "ternary_expression") {
            pending.push_back(field(node, "consequence"));
            pending.push_back(field(node, "alternative"));
        } else if (type == "binary_expression") {
            pending.push_back(field(node, "right"));
        } else if (holdsStatements(type)) {
            for (const TSNode child : childrenOf(node)) {
                if (ts_node_is_named(child)) pending.push_back(child);
            }
        } else if (isJsx(type)) {
            results.push_back(node);
        }
    }
    return results;
}

/// La valeur de `key`, ou nul. `spread` signale un « {...props} » qui peut la porter.
TSNode keyOf(TSNode element, std::string_view source, bool& spread) {
    const bool selfClosing = typeOf(element) == "jsx_self_closing_element";
    const TSNode tag = selfClosing ? element : namedChild(element, 0);
    TSNode key{};
    for (const TSNode child : childrenOf(tag)) {
        if (typeOf(child) == "jsx_expression") spread = true;
        if (typeOf(child) != "jsx_attribute") continue;
        if (textOf(namedChild(child, 0), source) == "key") key = child;
    }
    return key;
}

/// Vrai si la clé n'est faite que de la position dans la liste.
bool isPosition(TSNode key, std::string_view index, std::string_view source) {
    const std::vector<TSNode> parts = childrenOf(key);
    if (parts.empty() || index.empty()) return false;
    std::string_view value = textOf(parts.back(), source);
    return value.size() > 2 && value.substr(1, value.size() - 2) == index;
}

/// Fonction qui produit les éléments : `x.map(f)` ou `Array.from(x, f)`.
TSNode listCallback(TSNode call, std::string_view source) {
    const TSNode callee = field(call, "function");
    const std::string_view method = textOf(field(callee, "property"), source);
    const std::vector<TSNode> arguments = argumentsOf(call);
    const bool from = method == "from" && textOf(field(callee, "object"), source) == "Array";
    const std::size_t position = from ? 1 : 0;
    if ((method != "map" && !from) || arguments.size() <= position) return {};
    const TSNode callback = arguments[position];
    return isFunctionNode(typeOf(callback)) ? callback : TSNode{};
}

/// Liste écrite dans le code, ou simple compte : son ordre ne change jamais.
bool isFixedList(TSNode call, std::string_view source) {
    const TSNode callee = field(call, "function");
    const TSNode object = field(callee, "object");
    if (textOf(object, source) == "Array") {
        const std::vector<TSNode> arguments = argumentsOf(call);
        return !arguments.empty() && typeOf(arguments.front()) == "object";
    }
    if (typeOf(object) == "array") return true;
    // « MOIS[langue] » ou « TABLES.mois » : une entrée d'une table écrite dans le code.
    TSNode table = object;
    while (!ts_node_is_null(field(table, "object"))) table = field(table, "object");
    const std::string_view name = textOf(table, source);
    return name.size() > 1 && std::ranges::all_of(name, [](char c) {
               return isUpper(c) || c == '_' || std::isdigit(static_cast<unsigned char>(c)) != 0;
           });
}

void checkList(TSNode call, std::string_view source, std::vector<ReactFinding>& found) {
    const TSNode callback = listCallback(call, source);
    if (ts_node_is_null(callback)) return;
    const std::string_view index =
        textOf(namedChild(field(callback, "parameters"), 1), source);
    for (const TSNode element : resultsOf(callback)) {
        bool spread = false;
        const TSNode key = keyOf(element, source, spread);
        if (ts_node_is_null(key)) {
            if (!spread) found.push_back({FactKind::MissingKey, element, {}});
        } else if (isPosition(key, index, source) && !isFixedList(call, source)) {
            found.push_back({FactKind::IndexKey, key, std::string(index)});
        }
    }
}

// --- Réponses périmées ----------------------------------------------------------------------

/// Les « modifier » des « const [valeur, modifier] = useState() » du composant.
Names stateSetters(TSNode function, std::string_view source) {
    Names setters;
    walk(field(function, "body"), [&](TSNode node) {
        if (typeOf(node) != "variable_declarator") return;
        const std::string_view hook = hookOf(field(node, "value"), source);
        if (hook != "useState" && hook != "useReducer") return;
        const TSNode setter = namedChild(field(node, "name"), 1);
        if (!ts_node_is_null(setter)) setters.emplace(textOf(setter, source));
    });
    return setters;
}

/// `setX((prev) => ({...prev, [id]: lignes}))` : chaque réponse a sa case, l'ordre est sans effet.
bool storesByKey(TSNode call) {
    TSNode body = field(namedChild(field(call, "arguments"), 0), "body");
    while (typeOf(body) == "parenthesized_expression") body = namedChild(body, 0);
    if (typeOf(body) != "object") return false;
    return std::ranges::any_of(childrenOf(body), [](TSNode entry) {
        return typeOf(entry) == "pair" &&
               typeOf(field(entry, "key")) == "computed_property_name";
    });
}

/// Vrai si un des modificateurs est appelé sous `node`, à partir de l'octet `from`.
bool setsState(TSNode node, const Names& setters, std::string_view source, std::size_t from) {
    bool sets = false;
    walk(node, [&](TSNode inner) {
        if (typeOf(inner) != "call_expression") return;
        // La fin de l'appel : « setX(await f()) » attend dans ses arguments.
        sets = sets || (ts_node_end_byte(inner) > from && !storesByKey(inner) &&
                        setters.contains(std::string(textOf(field(inner, "function"), source))));
    });
    return sets;
}

/// Vrai si un état reçoit une valeur après une attente : dans un `.then()`, ou après `await`.
bool setsAfterWaiting(TSNode callback, const Names& setters, std::string_view source) {
    std::size_t waited = static_cast<std::size_t>(-1);
    bool inThen = false;
    walk(callback, [&](TSNode node) {
        const std::string_view type = typeOf(node);
        if (type == "await_expression") {
            waited = std::min<std::size_t>(waited, ts_node_start_byte(node));
        }
        const TSNode callee = field(node, "function");
        if (type == "call_expression" && textOf(field(callee, "property"), source) == "then") {
            inThen = inThen || setsState(field(node, "arguments"), setters, source, 0);
        }
    });
    return inThen || setsState(callback, setters, source, waited);
}

/// Annulation ou numéro de requête : tout ce qui permet d'écarter une réponse tardive.
bool discardsLate(TSNode callback, std::string_view source) {
    bool discards = false;
    walk(callback, [&](TSNode node) {
        const std::string_view type = typeOf(node);
        const std::string_view text = textOf(node, source);
        if (type == "identifier" || type == "property_identifier" ||
            type == "shorthand_property_identifier") {
            discards = discards || text == "AbortController" || text == "signal" ||
                       text == "abort" || text == "current";
        }
        // Un effet qui rend un nettoyage, ou un drapeau consulté avant d'écrire.
        if (type == "return_statement" && isFunctionNode(typeOf(namedChild(node, 0)))) {
            discards = true;
        }
        if (type == "variable_declarator") {
            const std::string_view value = textOf(field(node, "value"), source);
            discards = discards || value == "true" || value == "false";
        }
    });
    return discards;
}

/// Vrai si la liste de dépendances peut faire rejouer la fonction.
bool changes(const std::vector<TSNode>& arguments) {
    if (arguments.size() < 2) return true;
    return std::ranges::any_of(childrenOf(arguments[1]),
                               [](TSNode child) { return ts_node_is_named(child); });
}

/// Noms des fonctions que les effets du composant appellent ou reçoivent.
Names runByEffects(TSNode function, std::string_view source) {
    Names run;
    walk(field(function, "body"), [&](TSNode node) {
        const std::string_view hook = hookOf(node, source);
        if (hook != "useEffect" && hook != "useLayoutEffect") return;
        walk(field(node, "arguments"), [&](TSNode inner) {
            if (typeOf(inner) == "identifier") run.emplace(textOf(inner, source));
        });
    });
    return run;
}

/// Un chargement relancé quand une valeur change : la réponse la plus lente gagne.
void checkStale(TSNode function, std::string_view source, std::vector<ReactFinding>& found) {
    const Names setters = stateSetters(function, source);
    if (setters.empty()) return;
    const Names run = runByEffects(function, source);
    walk(field(function, "body"), [&](TSNode node) {
        const std::string_view hook = hookOf(node, source);
        const bool effect = hook == "useEffect" || hook == "useLayoutEffect";
        if (!effect && hook != "useCallback") return;
        const std::vector<TSNode> arguments = argumentsOf(node);
        if (arguments.empty() || !changes(arguments)) return;
        // Un rappel mémorisé ne compte que si un effet le relance ; un clic ne se chevauche pas.
        if (!effect) {
            const TSNode name = field(ts_node_parent(node), "name");
            if (!run.contains(std::string(textOf(name, source)))) return;
        }
        const TSNode callback = arguments.front();
        if (setsAfterWaiting(callback, setters, source) && !discardsLate(callback, source)) {
            found.push_back({FactKind::StaleResponse, node, std::string(hook)});
        }
    });
}

/// Composant déclaré dans un autre et affiché en JSX : React le remonte à chaque rendu.
void checkNested(TSNode function, std::string_view source, std::vector<ReactFinding>& found) {
    std::vector<std::pair<std::string_view, TSNode>> inner;
    Names rendered;
    walk(field(function, "body"), [&](TSNode node) {
        const std::string_view type = typeOf(node);
        if (type == "jsx_opening_element" || type == "jsx_self_closing_element") {
            rendered.emplace(textOf(field(node, "name"), source));
        }
        if (type == "variable_declarator" && isFunctionNode(typeOf(field(node, "value")))) {
            inner.emplace_back(textOf(field(node, "name"), source), field(node, "value"));
        }
        if (type == "function_declaration") {
            inner.emplace_back(textOf(field(node, "name"), source), node);
        }
    });
    for (const auto& [name, node] : inner) {
        // En minuscules, « <button> » désigne la balise HTML, pas la variable.
        if (name.empty() || !isUpper(name.front())) continue;
        if (!rendered.contains(std::string(name)) || resultsOf(node).empty()) continue;
        found.push_back({FactKind::NestedComponent, node, std::string(name)});
    }
}

}  // namespace

namespace {

/// Balise d'un élément JSX ; « <> » pour un fragment.
std::string_view tagOf(TSNode element, std::string_view source) {
    const TSNode opening =
        typeOf(element) == "jsx_self_closing_element" ? element : namedChild(element, 0);
    const std::string_view name = textOf(field(opening, "name"), source);
    return name.empty() ? std::string_view{"<>"} : name;
}

/// Un trait de dessin SVG : ce qui distingue deux icônes est là, pas dans l'arbre.
bool isDrawing(std::string_view tag) {
    return tag == "path" || tag == "rect" || tag == "circle" || tag == "g";
}

/// Les attributs d'un élément et ses classes, une par ligne ; ni textes ni valeurs, qui sont
/// justement ce qu'on passerait en props.
std::pair<std::string, std::string> looks(TSNode element, std::string_view source) {
    const TSNode opening =
        typeOf(element) == "jsx_self_closing_element" ? element : namedChild(element, 0);
    std::string attributes;
    std::string classes;
    for (const TSNode attribute : childrenOf(opening)) {
        if (typeOf(attribute) != "jsx_attribute") continue;
        const std::string_view name = textOf(namedChild(attribute, 0), source);
        attributes += ' ' + std::string(name);
        if (name != "className") continue;
        walk(namedChild(attribute, 1), [&](TSNode node) {
            if (typeOf(node) != "string_fragment") return;
            std::istringstream words{std::string(textOf(node, source))};
            for (std::string word; words >> word;) classes += '.' + word + '\n';
        });
    }
    return {attributes, classes};
}

/// Ce qu'un élément apporte à la forme d'un composant : sa place, ses attributs, ses classes.
void traits(TSNode element, std::string_view source, std::string& shape) {
    TSNode parent = ts_node_parent(element);
    while (!ts_node_is_null(parent) && !isJsx(typeOf(parent))) parent = ts_node_parent(parent);
    const std::string_view inside = ts_node_is_null(parent) ? "" : tagOf(parent, source);
    const auto [attributes, classes] = looks(element, source);
    shape += std::string(inside) + ">" + std::string(tagOf(element, source)) + attributes + '\n' +
             classes;
}

/// Les sous-arbres assez gros pour mériter un composant, chacun avec son empreinte.
class Blocks {
public:
    Blocks(std::string_view source, std::vector<ReactFinding>& found)
        : source_(source), found_(found) {}

    /// Forme de ce qui se trouve sous `node`, et nombre d'éléments qu'elle compte.
    std::pair<std::string, unsigned> visit(TSNode node, unsigned depth) {
        std::string inner;
        unsigned elements = 0;
        if (depth > kMaxDepth) return {inner, elements};
        for (const TSNode child : childrenOf(node)) {
            auto [shape, count] = visit(child, depth + 1);
            inner += shape;
            elements += count;
        }
        const std::string_view type = typeOf(node);
        if (type != "jsx_element" && type != "jsx_self_closing_element") return {inner, elements};
        const std::string_view tag = tagOf(node, source_);
        if (isDrawing(tag) || tag == "svg") return {inner, elements};
        const auto [attributes, classes] = looks(node, source_);
        std::string shape =
            "(" + std::string(tag) + attributes + classes + inner + ")";
        constexpr unsigned kEnoughElements = 4;  // Le seuil de la règle est au-dessus.
        if (++elements >= kEnoughElements) {
            found_.push_back({FactKind::JsxBlock, node,
                              std::to_string(std::hash<std::string>{}(shape)) + '\t' +
                                  std::to_string(elements) + '\t' +
                                  std::to_string(endLineOf(node))});
        }
        return {shape, elements};
    }

private:
    std::string_view source_;
    std::vector<ReactFinding>& found_;
};

/// Vide pour un composant trop petit pour qu'une ressemblance veuille dire quelque chose.
std::string shapeOf(TSNode function, std::string_view source) {
    constexpr unsigned kEnoughElements = 8;
    std::string shape;
    unsigned elements = 0;
    walk(field(function, "body"), [&](TSNode node) {
        const std::string_view type = typeOf(node);
        if (type != "jsx_element" && type != "jsx_self_closing_element") return;
        // Un dessin : ce qui le distingue est dans les tracés, pas dans l'arbre.
        if (isDrawing(tagOf(node, source))) return;
        ++elements;
        traits(node, source, shape);
    });
    return elements < kEnoughElements ? std::string{} : shape;
}

}  // namespace

bool isComponentOrHook(std::string_view name) {
    if (isHookName(name)) return true;
    // « Carte », mais pas la constante « GET » d'une route.
    return !name.empty() && isUpper(name.front()) &&
           std::ranges::any_of(name, [](char c) {
               return std::islower(static_cast<unsigned char>(c)) != 0;
           });
}

std::vector<ReactFinding> inspectComponent(TSNode function, std::string_view source) {
    std::vector<ReactFinding> found;
    HookOrder order(source, found);
    for (const TSNode child : childrenOf(field(function, "body"))) order.visit(child, false, 0);
    const Names names = componentNames(function, source);
    walk(field(function, "body"),
         [&](TSNode node) { checkDependencies(node, names, source, found); });
    checkNested(function, source, found);
    checkStale(function, source, found);
    if (std::string shape = shapeOf(function, source); !shape.empty()) {
        found.push_back({FactKind::ComponentShape, function, std::move(shape)});
    }
    Blocks(source, found).visit(field(function, "body"), 0);
    return found;
}

std::vector<ReactFinding> inspectReactCall(TSNode call, std::string_view source) {
    std::vector<ReactFinding> found;
    const std::string_view hook = hookOf(call, source);
    if (hook == "useEffect" || hook == "useLayoutEffect") {
        const std::vector<TSNode> arguments = argumentsOf(call);
        if (!arguments.empty() && textOf(arguments.front(), source).starts_with("async")) {
            found.push_back({FactKind::AsyncEffect, call, std::string(hook)});
        }
    }
    checkList(call, source, found);
    return found;
}

}  // namespace dragon_eyes::web
