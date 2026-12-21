// Entrées extérieures qui traversent plusieurs fonctions. Les noms servent aux tests.
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "helpers.hpp"

namespace {

int table[16];

void run(const char* command) { std::system(command); }
void relay(const char* text) { run(text); }

const char* readName() { return std::getenv("NAME"); }
const char* same(const char* text) { return text; }

bool readIndex(int& index) { return static_cast<bool>(std::cin >> index); }

void checkedRun(const char* command) {
    if (command == nullptr || std::string(command) != "ls") return;
    std::system(command);
}

int cell(int index) { return table[index]; }

}  // namespace

void taintedThroughRelay() { relay(std::getenv("COMMAND")); }

void taintedResult() {
    const char* name = readName();
    std::system(name);
}

void taintedIdentity() { std::system(same(readName())); }

int taintedOutput() {
    int index = 0;
    readIndex(index);
    return cell(index);
}

void taintedOtherFile() { execute(readName()); }

void safeLiteral() { relay("ls"); }
void safeIdentity() { std::system(same("ls")); }
void safeChecked() { checkedRun(readName()); }

int safeValidated() {
    int index = 0;
    readIndex(index);
    if (index < 0 || index >= 16) return 0;
    return cell(index);
}

/// Un `auto` non déduit, dans un template, a déjà fait boucler libclang.
template <typename T>
int undeduced(const T& values) {
    int total = 0;
    for (const auto& value : values) total += value.size();
    return total;
}

// --- Code mort -------------------------------------------------------------------------
namespace {

#ifndef _MSC_VER
__attribute__((constructor)) void calledBySystem() {}
#endif
int neverCalled() { return 1; }
int onlyCalledByDead() { return 2; }
int deadCaller() { return onlyCalledByDead(); }
int usedAsPointer() { return 3; }
int usedInTable() { return 4; }
int (*const kTable[])() = {usedInTable};

struct Shape {
    virtual ~Shape() = default;
    virtual int sides() const { return 0; }
};
struct Triangle : Shape {
    int sides() const override { return 3; }
};

}  // namespace

extern "C" int exportedToC() { return 5; }

int main() {
    taintedThroughRelay();
    taintedResult();
    taintedIdentity();
    taintedOtherFile();
    safeLiteral();
    safeIdentity();
    safeChecked();
    int (*pointer)() = &usedAsPointer;
    const Triangle triangle;
    const Shape& shape = triangle;
    return undeduced(std::vector<std::string>{}) + taintedOutput() + safeValidated() + pointer() + kTable[0]() + shape.sides();
}
