#include "test.hpp"
#include "util/files.hpp"
#include "util/lexer.hpp"
#include "util/process.hpp"

using namespace dragon_eyes;

TEST("glob") {
    CHECK(globMatch("*.cpp", "main.cpp"));
    CHECK(!globMatch("*.cpp", "src/main.cpp"));
    CHECK(globMatch("**/*.cpp", "src/a/main.cpp"));
    CHECK(globMatch("**/*.cpp", "main.cpp"));
    CHECK(globMatch("src/**", "src/a/b.h"));
    CHECK(globMatch("a?c", "abc"));
    CHECK(!globMatch("a?c", "a/c"));
}

TEST("exclusions") {
    CHECK(isExcluded({"build*"}, "build-debug/x/y.cpp"));
    CHECK(isExcluded({"vendor"}, "src/vendor/lib.c"));
    CHECK(isExcluded({"tests/fixtures"}, "tests/fixtures/a.cpp"));
    CHECK(!isExcluded({"build"}, "src/builder.cpp"));
    CHECK(!isExcluded({"tests/fixtures"}, "src/tests/fixtures/a.cpp"));
}

TEST("split") {
    CHECK_EQ(split("a/b//", '/').size(), 4U);
    CHECK_EQ(std::string(split("a/b", '/')[1]), "b");
    CHECK_EQ(split("", '/').size(), 1U);
}

TEST("chemin relatif hors racine") {
    CHECK_EQ(relativeTo(fromUtf8("/a/b"), fromUtf8("/a/b/c/d.h")), "c/d.h");
    CHECK_EQ(relativeTo(fromUtf8("/a/b"), fromUtf8("/a/bc/d.h")), "");
}

TEST("lexer : lignes, commentaires et chaînes") {
    const auto file =
        lex("// titre\nint a = 1'000; /* fin */\n\n/* deux\n lignes */\n"
            "const char* s = R\"x(\")\n// non)x\";\n");
    CHECK_EQ(file.lines, 7U);
    CHECK_EQ(file.codeLines, 3U);
    CHECK_EQ(file.commentLines, 3U);
    CHECK_EQ(file.comments.size(), 3U);
    CHECK_EQ(std::string(file.tokens[3].text), "1'000");
    CHECK(file.tokens[file.tokens.size() - 2].kind == TokenKind::String);
}

TEST("lexer : entrées tronquées") {
    for (const char* source : {"", "\"abc", "/* ", "R\"(", "'\\", "//\\", "\xEF\xBB\xBF", "\\"}) {
        lex(source);
    }
    CHECK_EQ(lex("a").lines, 1U);
    CHECK_EQ(lex("a\n").lines, 1U);
}

TEST("garde d'inclusion") {
    CHECK(lex("#pragma once\n").hasIncludeGuard);
    CHECK(lex("// x\n#ifndef A_H\n#define A_H\nint a;\n#endif\n").hasIncludeGuard);
    CHECK(!lex("int a;\nint b;\n").hasIncludeGuard);
}

TEST("processus introuvable") {
    CHECK(!findProgram("programme-qui-n-existe-pas").has_value());
    const auto result = runProcess({"programme-qui-n-existe-pas"});
    CHECK(!result || result->exitCode != 0);
}
