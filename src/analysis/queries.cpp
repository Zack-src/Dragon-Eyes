#include "analysis/queries.hpp"

#include <set>

#include "web/web_lexer.hpp"

namespace dragon_eyes {

std::vector<Query> queriesOf(const RuleContext& context) {
    std::vector<Query> queries;
    for (const FileInfo& file : context.project().files) {
        const std::string_view source = context.source(file.path);
        const LexedFile lexed = lexFile(file.path, source);
        for (const Token& token : lexed.tokens) {
            if (token.kind != TokenKind::String) continue;
            const auto first = token.text.find_first_of("\"'`");
            if (first == std::string_view::npos) continue;
            const auto last = token.text.rfind(token.text[first]);
            if (last <= first) continue;
            const std::string_view text = token.text.substr(first + 1, last - first - 1);
            std::vector<SqlWord> words = splitSql(text);
            if (words.size() < 3) continue;
            const std::string& verb = words.front().text;
            if (verb != "select" && verb != "insert" && verb != "update" && verb != "delete") {
                continue;
            }
            queries.push_back({file.path, token.line, token.offset, text, std::move(words)});
        }
    }
    return queries;
}

std::map<std::string, std::string> tablesOf(const std::vector<SqlWord>& words) {
    static const std::set<std::string> keywords{"where", "join",  "left",  "right", "inner", "on",
                                                "set",   "order", "group", "cross", "limit"};
    std::map<std::string, std::string> tables;
    for (std::size_t i = 0; i + 1 < words.size(); ++i) {
        const std::string& word = words[i].text;
        if (word != "from" && word != "join" && word != "update" && word != "into") continue;
        const std::string& table = words[i + 1].text;
        if (table == "(") continue;
        tables.try_emplace("", table);
        tables[table] = table;
        std::size_t alias = i + 2;
        if (alias < words.size() && words[alias].text == "as") ++alias;
        if (alias < words.size() && !keywords.contains(words[alias].text) &&
            words[alias].text.size() < 4) {
            tables[words[alias].text] = table;
        }
    }
    return tables;
}

}  // namespace dragon_eyes
