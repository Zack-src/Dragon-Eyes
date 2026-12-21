#include "project/schema.hpp"

#include <algorithm>
#include <set>
#include <span>

#include "util/files.hpp"
#include "util/sql.hpp"

namespace fs = std::filesystem;

namespace dragon_eyes {

namespace {

using Words = std::span<const SqlWord>;

/// Au-delà, c'est une sauvegarde de données plutôt qu'un schéma.
constexpr std::uintmax_t kMaxFileSize = 2 * 1024 * 1024;

bool is(Words words, std::size_t at, std::string_view text) {
    return at < words.size() && words[at].text == text;
}

std::size_t find(Words words, std::string_view text) {
    const auto it = std::ranges::find(words, text, &SqlWord::text);
    return static_cast<std::size_t>(it - words.begin());
}

/// Découpe aux `separator` qui ne sont pas entre parenthèses.
std::vector<Words> splitTop(Words words, std::string_view separator) {
    std::vector<Words> parts;
    int depth = 0;
    std::size_t start = 0;
    for (std::size_t i = 0; i < words.size(); ++i) {
        if (words[i].text == "(") ++depth;
        if (words[i].text == ")") --depth;
        if (depth == 0 && words[i].text == separator) {
            parts.push_back(words.subspan(start, i - start));
            start = i + 1;
        }
    }
    parts.push_back(words.subspan(start));
    return parts;
}

/// Contenu de la première parenthèse, sans elle.
Words inside(Words words) {
    const std::size_t open = find(words, "(");
    int depth = 0;
    for (std::size_t i = open; i < words.size(); ++i) {
        if (words[i].text == "(") ++depth;
        if (words[i].text == ")" && --depth == 0) return words.subspan(open + 1, i - open - 1);
    }
    return {};
}

/// Clé sur une liste de colonnes, dont « lower(x) » rend l'unicité insensible à la casse.
void addKey(const std::string& table, Words list, Project& project) {
    UniqueKey key{table, {}, false};
    for (const Words part : splitTop(list, ",")) {
        if (part.empty()) continue;
        const bool lowered = part.front().text == "lower" && part.size() > 2;
        key.caseless = key.caseless || lowered;
        key.columns.push_back(part[lowered ? 2 : 0].text);
    }
    if (!key.columns.empty()) project.uniqueKeys.push_back(std::move(key));
}

/// Une ligne de CREATE TABLE : colonne ou contrainte.
void readItem(const std::string& table, Words item, Project& project) {
    if (item.empty()) return;
    const std::string& first = item.front().text;
    if (first == "constraint" || first == "unique" || first == "primary") {
        const bool unique = find(item, "unique") < item.size() || find(item, "primary") < item.size();
        if (unique) addKey(table, inside(item), project);
        return;
    }
    if (first == "foreign" || first == "check" || first == "exclude") return;
    if (find(item, "unique") == item.size() && find(item, "primary") == item.size()) return;
    // « citext » et les collations comparent sans la casse : l'unicité la couvre.
    const bool caseless =
        find(item, "citext") < item.size() || find(item, "collate") < item.size();
    project.uniqueKeys.push_back({table, {first}, caseless});
}

/// Nom de table après « [if not exists] [only] [schéma.] ».
std::string tableName(Words words, std::size_t at) {
    while (is(words, at, "if") || is(words, at, "not") || is(words, at, "exists") ||
           is(words, at, "only")) {
        ++at;
    }
    if (is(words, at + 1, ".")) at += 2;
    return at < words.size() ? words[at].text : std::string{};
}

void readStatement(Words statement, Project& project) {
    if (is(statement, 0, "create") && is(statement, 1, "table")) {
        const std::string table = tableName(statement, 2);
        for (const Words item : splitTop(inside(statement), ",")) readItem(table, item, project);
    } else if (is(statement, 0, "create") && is(statement, 1, "unique")) {
        const std::size_t on = find(statement, "on");
        if (on >= statement.size()) return;
        addKey(tableName(statement, on + 1), inside(statement.subspan(on)), project);
    } else if (is(statement, 0, "alter") && is(statement, 1, "table")) {
        const std::string table = tableName(statement, 2);
        for (const Words action : splitTop(statement, ",")) {
            const std::size_t add = find(action, "add");
            if (add >= action.size()) continue;
            Words added = action.subspan(add + 1);
            if (is(added, 0, "column")) added = added.subspan(1);
            readItem(table, added, project);
        }
    }
}

bool isConstraint(const std::string& word) {
    static const std::set<std::string> words{"constraint", "unique",  "primary", "foreign",
                                             "check",      "key",     "index",   "exclude",
                                             "fulltext",   "spatial", "period"};
    return words.contains(word);
}

/// « create table t (...) » : le premier mot de chaque ligne qui n'est pas une contrainte.
void createdColumns(Words statement, std::set<std::string>& columns) {
    const Words body = inside(statement.first(std::min(find(statement, ";"), statement.size())));
    if (body.empty()) columns.insert("*");  // « create table t as select », « like »...
    for (const Words item : splitTop(body, ",")) {
        if (item.empty()) continue;
        const std::string& first = item.front().text;
        if (first == "like" || first == "[") columns.insert("*");
        if (!isConstraint(first)) columns.insert(first);
    }
}

/// Les formes d'« alter » sont trop variées : tous ses mots sont tenus pour des colonnes.
void alteredColumns(Words statement, std::set<std::string>& columns) {
    for (std::size_t i = 2; i < statement.size(); ++i) {
        if (is(statement, i, ";") || is(statement, i, "create") || is(statement, i, "alter")) break;
        columns.insert(statement[i].text);
    }
}

/// Colonnes des tables créées. Une liste trop longue est sans risque, une liste incomplète
/// ferait signaler à tort : au moindre doute, « * ».
void readColumns(Words words, Project& project) {
    for (std::size_t i = 0; i + 2 < words.size(); ++i) {
        const bool creates = is(words, i, "create");
        if ((!creates && !is(words, i, "alter")) || !is(words, i + 1, "table")) continue;
        const Words statement = words.subspan(i);
        std::set<std::string>& columns = project.tableColumns[tableName(statement, 2)];
        if (creates) {
            createdColumns(statement, columns);
        } else {
            alteredColumns(statement, columns);
        }
    }
}

}  // namespace

void readSchema(std::string_view sql, Project& project) {
    std::vector<SqlWord> words = splitSql(sql);
    joinBrackets(words);
    readColumns(words, project);
    for (const Words statement : splitTop(words, ";")) readStatement(statement, project);
}

void loadSchema(const fs::path& target, const Config& config, Project& project) {
    std::error_code error;
    if (!fs::is_directory(target, error)) return;
    fs::recursive_directory_iterator it(target, fs::directory_options::skip_permission_denied,
                                        error);
    for (const fs::recursive_directory_iterator end; !error && it != end; it.increment(error)) {
        std::error_code ignored;
        if (isExcluded(config.exclude, toUtf8(it->path().lexically_relative(target)))) {
            if (it->is_directory(ignored)) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ignored) || it->file_size(ignored) > kMaxFileSize ||
            lowercase(toUtf8(it->path().extension())) != ".sql") {
            continue;
        }
        readSchema(readFile(it->path()).value_or(""), project);
    }
}

}  // namespace dragon_eyes
