// Chaque fonction contient le défaut annoncé : les tests s'appuient sur leurs noms.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <regex>
#include <stdexcept>
#include <string>
#include <vector>

#include "shapes.hpp"

int g_counter = 0;

void leak() {
    int* values = new int[10];
    values[0] = 1;
}

int* noLeakReturned() {
    int* values = new int[10];
    return values;
}

void noLeakFreed() {
    char* text = static_cast<char*>(std::malloc(4));
    if (text != nullptr) text[0] = 'a';
    std::free(text);
}

int uninitialized(bool ready) {
    int value;
    if (ready) value = 1;
    return value;
}

int nullDereference() {
    int* pointer = nullptr;
    return *pointer;
}

void dangerousCopy(const char* text) {
    char target[8];
    strcpy(target, text);
    std::puts(target);
}

void formatString(const char* text) { std::printf(text); }

void unboundedScanf() {
    char name[16];
    if (std::scanf("%s", name) == 1) std::puts(name);
}

void taintedCommand() {
    const char* command = std::getenv("COMMAND");
    if (command) std::system(command);
}

int taintedIndex(const int* table) {
    int index = 0;
    std::cin >> index;
    return table[index];
}

int validatedIndex(const int* table) {
    int index = 0;
    std::cin >> index;
    if (index < 0 || index >= 10) return 0;
    return table[index];
}

std::size_t passByValue(std::string text) { return text.size(); }

std::string passByValueModified(std::string text) {
    text += "!";
    return text;
}

std::size_t rangeCopy(const std::vector<std::string>& names) {
    std::size_t total = 0;
    for (const std::string name : names) total += name.size();
    return total;
}

int regexInLoop(const std::vector<std::string>& names) {
    int matches = 0;
    for (const auto& name : names) {
        const std::regex pattern("a+");
        matches += std::regex_match(name, pattern) ? 1 : 0;
    }
    return matches;
}

int strlenInLoop(const char* text) {
    int spaces = 0;
    for (std::size_t i = 0; i < strlen(text); ++i) spaces += text[i] == ' ' ? 1 : 0;
    return spaces;
}

int doubleLookup(std::map<std::string, int>& ages, const std::string& name) {
    if (ages.count(name) > 0) return ages[name];
    return 0;
}

std::string appendInLoop(const std::vector<std::string>& names) {
    std::string all;
    for (const auto& name : names) {
        all = all + name;
        std::cout << name << std::endl;
    }
    return all;
}

int columnMajor(int grid[64][64]) {
    int sum = 0;
    for (int x = 0; x < 64; ++x) {
        for (int y = 0; y < 64; ++y) sum += grid[y][x];
    }
    return sum;
}

int rowMajor(int grid[64][64]) {
    int sum = 0;
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) sum += grid[y][x];
    }
    return sum;
}

void exceptions() {
    try {
        ++g_counter;
    } catch (std::runtime_error error) {
        std::puts(error.what());
    } catch (...) {
    }
}

long casts(const int* source, double value) {
    int* writable = const_cast<int*>(source);
    char* bytes = (char*)writable;
    long* words = reinterpret_cast<long*>(bytes);
    return words[0] + (long)value;
}

const char* byteView(const int* value) { return reinterpret_cast<const char*>(value); }

int suppressed(double value) {
    return (int)value;  // dragon-eyes-ignore: style-c-cast
}

// Cyclomatique : 1 + if + && + for + if + else if + ?: = 7.
// Cognitive : if 1, && 1, for 2, if 3, else if 1, else 1, ?: 4 = 13.
int measured(int a, int b) {
    if (a > 0 && b > 0) {
        for (int i = 0; i < a; ++i) {
            if (i == b) {
                g_counter = i;
            } else if (i > b) {
                return i;
            } else {
                b = i % 2 == 0 ? b + 1 : b - 1;
            }
        }
    }
    return b;
}

int cloneOne(const std::vector<int>& values) {
    int total = 0;
    int best = 0;
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (values[i] > best) {
            best = values[i];
            total += best * 2;
        } else if (values[i] < 0) {
            total -= values[i];
        }
        while (total > 1000) total /= 2;
    }
    if (best == 0) return -1;
    return total + best;
}

int cloneTwo(const std::vector<int>& numbers) {
    int sum = 0;
    int top = 0;
    for (std::size_t n = 0; n < numbers.size(); ++n) {
        if (numbers[n] > top) {
            top = numbers[n];
            sum += top * 2;
        } else if (numbers[n] < 0) {
            sum -= numbers[n];
        }
        while (sum > 1000) sum /= 2;
    }
    if (top == 0) return -1;
    return sum + top;
}

int main(int argc, char** argv) {
    if (argc > 1) std::system(argv[1]);
    geo::Square square;
    return static_cast<int>(square.area(measured(1, 2))) + (NULL == argv ? 1 : 0);
}
