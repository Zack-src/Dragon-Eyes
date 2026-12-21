// Composants React : ce que le projet partage déjà et qu'on réécrit à la main.
#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <tuple>

#include "analysis/rules.hpp"
#include "util/files.hpp"

namespace dragon_eyes {

namespace {

/// Noms sous lesquels un projet partage d'ordinaire une balise.
struct Role {
    const char* tag;
    std::array<const char*, 3> names;
};

constexpr std::array kRoles{
    Role{"button", {"Button"}},
    Role{"input", {"Input", "TextField", "TextInput"}},
    Role{"textarea", {"TextArea", "Textarea", "TextAreaField"}},
    Role{"select", {"Select"}},
    Role{"table", {"DataTable", "Table"}},
    Role{"dialog", {"Dialog", "Modal"}},
};

struct Shared {
    std::string name;
    std::string file;
    std::size_t users = 0;  ///< Fichiers qui l'importent.
};

bool isJsxFile(const std::string& path) {
    return path.ends_with(".tsx") || path.ends_with(".jsx");
}

bool isTestFile(const std::string& path) {
    return path.find(".test.") != std::string::npos || path.find(".spec.") != std::string::npos ||
           path.find("__tests__/") != std::string::npos;
}

std::string folderOf(const std::string& path) {
    const auto slash = path.rfind('/');
    return slash == std::string::npos ? std::string{} : path.substr(0, slash);
}

/// La bibliothèque de composants écrit les balises : c'est son rôle.
bool belongsToLibrary(const std::string& path, const Shared& shared) {
    if (path == shared.file) return true;
    const std::string folder = folderOf(shared.file);
    const std::string last = folder.substr(folder.rfind('/') + 1);
    static const std::set<std::string> libraries{"ui", "components", "shared", "common",
                                                 "design-system"};
    return libraries.contains(last) && path.starts_with(folder + "/");
}

using Classes = std::set<std::string>;

struct Variant {
    std::string name;
    Classes classes;
};

/// « balise\tclasses » ou « variante\tclasses ».
std::pair<std::string, Classes> parsed(const std::string& detail) {
    const auto tab = detail.find('\t');
    Classes classes;
    std::istringstream words(tab == std::string::npos ? std::string{} : detail.substr(tab + 1));
    for (std::string word; words >> word;) classes.insert(word);
    return {detail.substr(0, tab), classes};
}

std::size_t common(const Classes& left, const Classes& right) {
    return static_cast<std::size_t>(std::ranges::count_if(
        left, [&](const std::string& word) { return right.contains(word); }));
}

/// Ce que le composant écrit lui-même sur la balise, et ses variantes.
struct Style {
    Classes base;
    std::vector<Variant> variants;
};

Style styleOf(const Project& project, const Shared& shared, const std::string& tag) {
    Style style;
    forEachFact(project, [&](const Fact& fact, const std::string&) {
        if (fact.location.file != shared.file) return;
        if (fact.kind == FactKind::StyleVariant) {
            auto [name, classes] = parsed(fact.detail);
            style.variants.push_back({std::move(name), std::move(classes)});
        } else if (fact.kind == FactKind::RawElement) {
            const auto [found, classes] = parsed(fact.detail);
            if (found == tag) style.base.insert(classes.begin(), classes.end());
        }
    });
    return style;
}

struct Likeness {
    const std::string* variant = nullptr;  ///< Nulle pour le style de base.
    std::size_t shared = 0;
    std::size_t total = 0;
};

/// La variante, ou le style de base, dont la balise reprend au moins 60 % des classes.
std::optional<Likeness> closest(const Classes& written, const Style& style) {
    constexpr std::size_t kEnough = 3;
    std::optional<Likeness> best;
    const auto consider = [&](const std::string* variant, const Classes& own) {
        const std::size_t shared = common(own, written);
        if (shared < kEnough || shared * 5 < own.size() * 3) return;
        // La plus grande part reprise ; à égalité, le plus grand nombre de classes.
        const bool better = !best || shared * best->total > best->shared * own.size() ||
                            (shared * best->total == best->shared * own.size() &&
                             shared > best->shared);
        if (better) best = Likeness{variant, shared, own.size()};
    };
    if (style.variants.empty()) consider(nullptr, style.base);
    for (const Variant& variant : style.variants) consider(&variant.name, variant.classes);
    return best;
}

/// Par balise, le composant du projet le plus employé parmi ceux qui en tiennent le rôle.
std::map<std::string, Shared> sharedComponents(const Project& project) {
    std::map<std::string, std::size_t> importers;
    for (const auto& file : project.files) {
        std::set<std::string> targets;
        for (const auto& include : file.includes) {
            if (!include.typeOnly) targets.insert(include.target);
        }
        for (const auto& target : targets) ++importers[target];
    }
    std::map<std::string, Shared> found;
    for (const auto& function : project.functions) {
        const std::string& file = function.location.file;
        if (!isJsxFile(file) || isTestFile(file)) continue;
        for (const Role& role : kRoles) {
            const bool named = std::ranges::any_of(role.names, [&](const char* name) {
                return name != nullptr && function.name == name;
            });
            // Un seul emploi ne fait pas un composant partagé.
            const std::size_t users = named ? importers[file] : 0;
            if (users < 2 || users <= found[role.tag].users) continue;
            found[role.tag] = {function.name, file, users};
        }
    }
    return found;
}

/// `copies` : les balises qui reproduisent le style du composant ; sinon, les autres.
void rawElements(const RuleContext& context, bool copies) {
    const auto shared = sharedComponents(context.project());
    std::map<std::string, Style> styles;
    for (const auto& [tag, component] : shared) {
        if (!component.file.empty()) styles[tag] = styleOf(context.project(), component, tag);
    }
    forEachFact(context.project(), [&](const Fact& fact, const std::string& symbol) {
        if (fact.kind != FactKind::RawElement) return;
        const auto [tag, written] = parsed(fact.detail);
        const auto component = shared.find(tag);
        if (component == shared.end() || component->second.file.empty()) return;
        const Shared& target = component->second;
        if (isTestFile(fact.location.file) || belongsToLibrary(fact.location.file, target)) return;
        const std::optional<Likeness> like = closest(written, styles[tag]);
        if (like.has_value() != copies) return;
        if (!copies) {
            context.report(fact.location,
                           "<" + tag + "> écrit en dur alors que le composant " + target.name +
                               " existe (" + target.file + ", importé par " +
                               std::to_string(target.users) + " fichiers)",
                           "Utiliser <" + target.name + ">, ou lui ajouter la variante qui manque",
                           symbol);
            return;
        }
        const std::string use = "<" + target.name +
                                (like->variant ? " variant=\"" + *like->variant + "\">" : ">");
        context.report(fact.location,
                       "<" + tag + "> reproduit " + use + " (" + std::to_string(like->shared) +
                           " classes sur " + std::to_string(like->total) + ", " + target.file + ")",
                       "Remplacer par " + use + " et ne garder dans className que ce qui diffère",
                       symbol);
    });
}

struct Component {
    const FunctionInfo* function = nullptr;
    std::vector<std::string_view> traits;  ///< Triés, répétitions comprises.
    bool grouped = false;
};

/// Part des traits communs à deux composants (Jaccard, répétitions comprises).
double likeness(const Component& left, const Component& right) {
    std::vector<std::string_view> shared;
    std::ranges::set_intersection(left.traits, right.traits, std::back_inserter(shared));
    const auto all = left.traits.size() + right.traits.size() - shared.size();
    return static_cast<double>(shared.size()) / static_cast<double>(all);
}

/// Un composant et celui qu'il contient ne sont pas deux copies.
bool nested(const FunctionInfo& a, const FunctionInfo& b) {
    return a.location.file == b.location.file && a.startOffset <= b.endOffset &&
           b.startOffset <= a.endOffset;
}

std::vector<Component> componentsOf(const Project& project) {
    std::vector<Component> components;
    for (const auto& function : project.functions) {
        if (isTestFile(function.location.file)) continue;
        for (const Fact& fact : function.facts) {
            if (fact.kind != FactKind::ComponentShape) continue;
            Component component{&function, split(fact.detail, '\n'), false};
            std::erase_if(component.traits, [](std::string_view t) { return t.empty(); });
            std::ranges::sort(component.traits);
            components.push_back(std::move(component));
        }
    }
    std::ranges::sort(components, {}, [](const Component& c) {
        return std::tie(c.function->location.file, c.function->location.line);
    });
    return components;
}

struct Family {
    const FunctionInfo* first = nullptr;
    std::vector<const FunctionInfo*> others;
    double lowest = 1.0;  ///< Ressemblance du moins proche au premier.
};

/// Chaque composant rejoint la famille du premier auquel il ressemble assez.
std::vector<Family> familiesOf(const Project& project, double threshold) {
    std::vector<Component> components = componentsOf(project);
    std::vector<Family> families;
    for (std::size_t i = 0; i < components.size(); ++i) {
        if (components[i].grouped) continue;
        Family family{components[i].function, {}, 1.0};
        const FunctionInfo& first = *family.first;
        for (std::size_t j = i + 1; j < components.size(); ++j) {
            const FunctionInfo& other = *components[j].function;
            if (components[j].grouped || nested(first, other)) continue;
            const double alike = likeness(components[i], components[j]);
            if (alike < threshold) continue;
            components[j].grouped = true;
            family.lowest = std::min(family.lowest, alike);
            family.others.push_back(&other);
        }
        if (!family.others.empty()) families.push_back(std::move(family));
    }
    return families;
}

std::string placeOf(const std::string& file, unsigned line) {
    return file + ":" + std::to_string(line);
}

void duplicateComponentRule(const RuleContext& context) {
    const double threshold = context.number("similarity", 70) / 100.0;
    for (const Family& family : familiesOf(context.project(), threshold)) {
        std::string others;
        for (const FunctionInfo* other : family.others) {
            others += (others.empty() ? "" : ", ") + other->name + " (" +
                      placeOf(other->location.file, other->location.line) + ")";
        }
        context.report(family.first->location,
                       family.first->name + " a la même structure que " + others + " : " +
                           std::to_string(static_cast<int>(family.lowest * 100)) + " % en commun",
                       "En faire un seul composant, les différences passées en props",
                       family.first->id);
    }
}

struct Block {
    Location location;
    unsigned elements = 0;
    unsigned endLine = 0;
    std::string symbol;

    bool contains(const Block& other) const {
        return location.file == other.location.file && location.line <= other.location.line &&
               other.endLine <= endLine;
    }
};

/// Par empreinte, les endroits où le même sous-arbre est écrit.
std::vector<std::vector<Block>> repeatedBlocks(const Project& project, unsigned minimum) {
    std::map<std::string, std::vector<Block>> groups;
    std::set<std::tuple<std::string, unsigned, unsigned>> seen;
    forEachFact(project, [&](const Fact& fact, const std::string& symbol) {
        if (fact.kind != FactKind::JsxBlock || isTestFile(fact.location.file)) return;
        // Un composant interne est lu deux fois : seul, et dans celui qui l'entoure.
        if (!seen.emplace(fact.location.file, fact.location.line, fact.location.column).second) {
            return;
        }
        const auto parts = split(fact.detail, '\t');
        if (parts.size() != 3) return;
        const auto elements = static_cast<unsigned>(std::stoul(std::string(parts[1])));
        if (elements < minimum) return;
        groups[std::string(parts[0])].push_back(
            {fact.location, elements, static_cast<unsigned>(std::stoul(std::string(parts[2]))),
             symbol});
    });
    std::vector<std::vector<Block>> repeated;
    for (auto& [hash, blocks] : groups) {
        if (blocks.size() < 2) continue;
        std::ranges::sort(blocks, {}, [](const Block& block) {
            return std::tie(block.location.file, block.location.line);
        });
        repeated.push_back(std::move(blocks));
    }
    // Les plus gros d'abord : ce qu'ils contiennent n'a plus à être dit.
    std::ranges::stable_sort(repeated, [](const auto& a, const auto& b) {
        return std::tie(b.front().elements, a.front().location.file, a.front().location.line) <
               std::tie(a.front().elements, b.front().location.file, b.front().location.line);
    });
    return repeated;
}

/// Vrai si toutes les copies sont dans des composants d'une même famille, déjà signalée.
bool saidByFamily(const std::vector<Block>& blocks, const std::vector<Family>& families) {
    const auto inside = [](const FunctionInfo* f, const Block& block) {
        return f->location.file == block.location.file && f->location.line <= block.location.line &&
               block.endLine <= f->endLine;
    };
    return std::ranges::any_of(families, [&](const Family& family) {
        return std::ranges::all_of(blocks, [&](const Block& block) {
            return inside(family.first, block) ||
                   std::ranges::any_of(family.others, [&](const FunctionInfo* other) {
                       return inside(other, block);
                   });
        });
    });
}

void repeatedJsxRule(const RuleContext& context) {
    const auto minimum = static_cast<unsigned>(context.number("elements", 6));
    const auto families = familiesOf(context.project(), 0.7);
    std::vector<Block> said;
    for (auto& blocks : repeatedBlocks(context.project(), minimum)) {
        if (saidByFamily(blocks, families)) continue;
        std::erase_if(blocks, [&](const Block& block) {
            return std::ranges::any_of(said, [&](const Block& s) { return s.contains(block); });
        });
        if (blocks.size() < 2) continue;
        said.insert(said.end(), blocks.begin(), blocks.end());
        std::string others;
        for (std::size_t i = 1; i < blocks.size(); ++i) {
            others += (others.empty() ? "" : ", ") +
                      placeOf(blocks[i].location.file, blocks[i].location.line);
        }
        context.report(blocks.front().location,
                       "Bloc JSX de " + std::to_string(blocks.front().elements) +
                           " éléments écrit " + std::to_string(blocks.size()) + " fois, aussi en " +
                           others,
                       "En extraire un composant", blocks.front().symbol);
    }
}

}  // namespace

void addComponentRules(RuleSet& rules) {
    addRule(rules,
            {"maint-repeated-jsx", "Bloc JSX recopié", Category::Maintainability, Severity::Info},
            repeatedJsxRule);
    addRule(rules,
            {"maint-duplicate-component", "Composants React de même structure",
             Category::Maintainability, Severity::Info},
            duplicateComponentRule);
    addRule(rules,
            {"maint-copied-style", "Style d'un composant partagé recopié à la main",
             Category::Maintainability, Severity::Info},
            [](const RuleContext& context) { rawElements(context, true); });
    addRule(rules,
            {"maint-raw-element", "Balise écrite en dur malgré un composant partagé",
             Category::Maintainability, Severity::Info},
            [](const RuleContext& context) { rawElements(context, false); });
}

}  // namespace dragon_eyes
