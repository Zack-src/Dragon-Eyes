#include "generic/language.hpp"

#include <algorithm>
#include <utility>

#include <nlohmann/json.hpp>

#include "util/files.hpp"

namespace dragon_eyes::generic {

namespace {

using nlohmann::json;

Types types(const json& sheet, const char* key) {
    Types result;
    for (const auto& value : sheet.value(key, json::array())) {
        result.insert(value.get<std::string>());
    }
    return result;
}

std::vector<std::string> list(const json& sheet, const char* key) {
    return sheet.value(key, std::vector<std::string>{});
}

std::string text(const json& sheet, const char* key) {
    return sheet.value(key, std::string{});
}

/// Les listes de types de nœuds, chacune sous le nom de son champ.
void readTypes(const json& sheet, Language& language) {
    static const std::pair<const char*, Types Language::*> fields[] = {
        {"functions", &Language::functions},
        {"methods", &Language::methods},
        {"anonymous", &Language::anonymous},
        {"classes", &Language::classes},
        {"decorated", &Language::decorated},
        {"annotations", &Language::annotations},
        {"identifiers", &Language::identifiers},
        {"variables", &Language::variables},
        {"self", &Language::self},
        {"groupedParameters", &Language::groupedParameters},
        {"branches", &Language::branches},
        {"loops", &Language::loops},
        {"flatBranches", &Language::flatBranches},
        {"ternaries", &Language::ternaries},
        {"elses", &Language::elses},
        {"cases", &Language::cases},
        {"switches", &Language::switches},
        {"logical", &Language::logical},
        {"logicalOperators", &Language::logicalOperators},
        {"noop", &Language::noop},
        {"comments", &Language::comments},
        {"strings", &Language::strings}};
    for (const auto& [key, field] : fields) language.*field = types(sheet, key);
}

void readStructure(const json& sheet, Language& language) {
    language.classNames = sheet.value("classNames", std::vector<std::string>{"name"});
    language.bases = text(sheet, "bases");
    language.catchClause = text(sheet, "catch");
    for (const auto& form : sheet.value("members", json::array())) {
        language.members.push_back({text(form, "node"), text(form, "object"), text(form, "name")});
    }
}

void readLinks(const json& sheet, Language& language) {
    for (const auto& form : sheet.value("calls", json::array())) {
        language.calls.push_back({text(form, "node"), text(form, "callee"), text(form, "object"),
                                  text(form, "name"), text(form, "arguments")});
    }
    for (const auto& form : sheet.value("imports", json::array())) {
        language.imports.push_back({text(form, "node"), text(form, "module")});
    }
    language.resolve = text(sheet, "resolve");
    language.importedName = text(sheet, "importedName");
    language.aliasedName = text(sheet, "aliasedName");
    language.packageFile = text(sheet, "packageFile");
    language.sourceFolders = list(sheet, "sourceFolders");
    language.keepImport = text(sheet, "keepImport");
    language.guards = types(sheet, "guards");
}

void readVisibility(const json& sheet, Language& language) {
    const json privacy = sheet.value("privacy", json::object());
    language.privacy = {text(privacy, "kind"), text(privacy, "prefix"), text(privacy, "word"),
                        text(privacy, "unless")};
    language.packageScope = text(sheet, "packageScope");
    language.entryNames = types(sheet, "entryNames");
    language.ignoredPrefix = text(sheet, "ignoredPrefix");
    language.stringReferences = sheet.value("stringReferences", false);
}

void readSecurity(const json& sheet, Language& language) {
    const json security = sheet.value("security", json::object());
    language.dynamicCode = types(security, "dynamicCode");
    language.shell = types(security, "shell");
    language.query = types(security, "query");
    language.interpolation = types(security, "interpolation");
    language.formats = types(security, "formats");
    language.shellPrefix = text(security, "shellPrefix");
    language.shellArgument = text(security, "shellArgument");
    language.concatenation = text(security, "concatenation");
}

Language load(const Sheet& embedded) {
    const json sheet = json::parse(embedded.data, embedded.data + *embedded.size);
    Language language;
    language.grammar = embedded.grammar();
    language.name = text(sheet, "name");
    language.extensions = list(sheet, "extensions");
    language.exclude = list(sheet, "exclude");
    readTypes(sheet, language);
    readStructure(sheet, language);
    readLinks(sheet, language);
    readVisibility(sheet, language);
    readSecurity(sheet, language);
    return language;
}

}  // namespace

const std::vector<Language>& languages() {
    static const std::vector<Language> all = [] {
        std::vector<Language> loaded;
        for (const Sheet& sheet : embeddedSheets()) loaded.push_back(load(sheet));
        return loaded;
    }();
    return all;
}

const Language* languageOf(const std::filesystem::path& file) {
    const std::string extension = lowercase(toUtf8(file.extension()));
    for (const Language& language : languages()) {
        if (std::ranges::find(language.extensions, extension) != language.extensions.end()) {
            return &language;
        }
    }
    return nullptr;
}

}  // namespace dragon_eyes::generic
