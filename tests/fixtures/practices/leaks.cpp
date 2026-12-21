// Données sensibles, injections, objets déplacés et champs inutiles. Les noms servent aux tests.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "vendor.hpp"

// --- Secrets affichés ou journalisés ---------------------------------------------------
struct Account {
    std::string user;
    std::string password;
};

void logLine(const std::string& text) { std::cerr << text << '\n'; }
std::string maskSecret(const std::string& text) { return text.substr(0, 2) + "..."; }

void leakStream(const std::string& password) { std::cout << "pw=" << password << '\n'; }
void leakPrintf(const char* apiKey) { std::printf("clé %s\n", apiKey); }
void leakField(const Account& account) { std::cerr << account.password; }
void leakThroughFunction(const Account& account) { logLine("connexion " + account.password); }
void leakThroughStream(const std::string& password) {
    std::ostringstream text;
    text << "mot de passe : " << password;
    std::cout << text.str();
}
void leakStderr(const std::string& password) { std::fprintf(stderr, "%s", password.c_str()); }

void noLeakUser(const Account& account) { std::cerr << account.user; }
void noLeakLength(const std::string& password) { std::cout << password.size(); }
void noLeakTest(const std::string& password) { std::cout << (password.empty() ? "non" : "oui"); }
void noLeakMasked(const Account& account) { logLine(maskSecret(account.password)); }
void noLeakParser(const std::string& token) { std::cerr << "inattendu : " << token; }
void noLeakFile(std::FILE* file, const char* password) { std::fprintf(file, "%s", password); }

// --- Requêtes SQL ----------------------------------------------------------------------
void sqlConcatenated(sqlite3* db) {
    std::string name;
    std::getline(std::cin, name);
    const std::string query = "SELECT * FROM users WHERE name = '" + name + "'";
    sqlite3_exec(db, query.c_str(), nullptr, nullptr, nullptr);
}
bool sqlInCondition(sqlite3* db, std::FILE* file) {
    char name[32] = {};
    char query[128] = {};
    if (std::fgets(name, sizeof(name), file) == nullptr) return false;
    std::snprintf(query, sizeof(query), "DELETE FROM users WHERE name = '%s'", name);
    if (sqlite3_exec(db, query, nullptr, nullptr, nullptr) != 0) return false;
    return true;
}
void runQuery(sqlite3* db, const std::string& query) {
    sqlite3_exec(db, query.c_str(), nullptr, nullptr, nullptr);
}
void sqlThroughFunction(sqlite3* db) {
    std::string name;
    std::cin >> name;
    std::string query = "SELECT ";
    query += name;
    runQuery(db, query);
}

void sqlBound(sqlite3* db, sqlite3_stmt* statement) {
    std::string name;
    std::getline(std::cin, name);
    sqlite3_exec(db, "SELECT * FROM users WHERE name = ?", nullptr, nullptr, nullptr);
    sqlite3_bind_text(statement, 1, name.c_str(), -1, nullptr);
}
void sqlNumber(sqlite3* db) {
    int id = 0;
    std::cin >> id;
    runQuery(db, "SELECT * FROM users WHERE id = " + std::to_string(id));
}
void sqlReplaced(sqlite3* db) {
    std::string query;
    std::getline(std::cin, query);
    query = "SELECT 1";
    runQuery(db, query);
}

// --- Chemins ---------------------------------------------------------------------------
bool pathFromInput() {
    std::string name;
    std::getline(std::cin, name);
    std::ifstream file("/srv/data/" + name);
    return file.good();
}
bool pathInC() {
    std::string name;
    std::cin >> name;
    std::FILE* file = std::fopen(name.c_str(), "r");
    if (file == nullptr) return false;
    return std::fclose(file) == 0;
}

bool pathChecked() {
    std::string name;
    std::getline(std::cin, name);
    if (name.find('/') != std::string::npos) return false;
    std::ifstream file("/srv/data/" + name);
    return file.good();
}
bool pathFromEnvironment() {
    const char* home = std::getenv("HOME");
    if (home == nullptr) return false;
    std::ifstream file(std::string(home) + "/.config");
    return file.good();
}

// --- Commande testée dans une condition ------------------------------------------------
bool commandInCondition() {
    const char* command = std::getenv("COMMAND");
    if (std::system(command) != 0) return false;
    return true;
}

char boundedRead(std::FILE* file) {
    char buffer[16] = {};
    const std::size_t count = std::fread(buffer, 1, sizeof(buffer) - 1, file);
    return buffer[count];
}

// --- Objets déplacés -------------------------------------------------------------------
void consume(std::string text);
std::string transform(std::string text);

std::size_t movedThenRead(std::string text) {
    consume(std::move(text));
    return text.size();
}
void movedTwice(std::string text) {
    consume(std::move(text));
    consume(std::move(text));
}
void movedInLoop(std::string text, int count) {
    for (int i = 0; i < count; ++i) consume(std::move(text));
}
int movedPointer(std::unique_ptr<int> value) {
    const std::unique_ptr<int> other = std::move(value);
    return *value + *other;
}
std::size_t movedInBranch(std::string text, bool now) {
    if (now) consume(std::move(text));
    return text.size();
}

std::size_t refilled(std::string text) {
    consume(std::move(text));
    text = "nouveau";
    return text.size();
}
std::size_t movedToItself(std::string text) {
    text = transform(std::move(text));
    return text.size();
}
std::size_t movedThenLeft(std::string text, bool now) {
    if (now) {
        consume(std::move(text));
        return 0;
    }
    return text.size();
}
void movedInEitherBranch(std::string text, bool now) {
    if (now) {
        consume(std::move(text));
    } else {
        consume(std::move(text));
    }
}
void movedInOneCase(std::string text, int kind) {
    switch (kind) {
        case 0: consume(std::move(text)); break;
        case 1: consume(text + "!"); break;
        default: break;
    }
}
void refilledInLoop(std::vector<std::string>& lines) {
    std::string line;
    while (std::getline(std::cin, line)) lines.push_back(std::move(line));
}
void refilledAtLoopEnd() {
    std::string line = "début";
    do {
        consume(std::move(line));
    } while (std::getline(std::cin, line));
}
void movedElements(std::vector<std::string>& lines) {
    for (std::string& line : lines) consume(std::move(line));
}
bool emptiedPointer(std::unique_ptr<int> value) {
    const std::unique_ptr<int> other = std::move(value);
    return value == nullptr;
}

int refilledPointer(std::unique_ptr<int> value) {
    const std::unique_ptr<int> other = std::move(value);
    if (!value) value = std::make_unique<int>(1);
    return *value + *other;
}
[[noreturn]] void stop(const std::string& reason);
std::size_t movedThenStopped(std::string text, bool now) {
    if (now) {
        consume(std::move(text));
        stop("fini");
    }
    return text.size();
}

void throwError(const std::string& reason);
template <typename T>
std::size_t movedThenThrown(std::string text, const T& reason) {
    if (!reason.empty()) {
        consume(std::move(text));
        throwError(reason);
    }
    return text.size();
}

struct Parent {
    std::string name;
    Parent() = default;
    Parent(Parent&&) noexcept = default;
};
struct Child : Parent {
    std::string extra;
    Child() = default;
    Child(Child&& other) noexcept : Parent(std::move(other)), extra(std::move(other.extra)) {}
};

// --- Champs ----------------------------------------------------------------------------
class NeverUsed {
public:
    int value() const { return value_; }

private:
    int value_ = 0;
    int forgotten_ = 0;
};

class NeverRead {
public:
    explicit NeverRead(int size) : size_(size) {}
    void touch() {
        ++touched_;
        last_ = size_;
    }

private:
    int size_;
    int touched_ = 0;
    int last_ = 0;
};

class AllUsed {
public:
    int next() { return ++counter_; }
    friend int peek(const AllUsed& object);

private:
    int counter_ = 0;
    int seen_ = 4;
    int reserved_ = 0;
    [[maybe_unused]] int kept_ = 0;
#ifdef SOME_OTHER_SYSTEM
public:
    int other() const { return elsewhere_; }

private:
#endif
    int elsewhere_ = 0;
};
int peek(const AllUsed& object) { return object.seen_; }

class Compared {
public:
    bool operator==(const Compared&) const = default;

private:
    int key_ = 0;
};
