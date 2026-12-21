// Programme fautif, compilé avec un sanitizer par les tests de `dragon-eyes sanitize`.
#include <limits>
#include <string>
#include <thread>

namespace {

int shared = 0;

int* allocate() {
    return new int[4]{1, 2, 3, 4};
}
void release(const int* values) {
    delete[] values;
}

int readAfterRelease() {
    const int* values = allocate();
    release(values);
    return values[1];
}

int readPastEnd(int index) {
    const int* values = allocate();
    const int value = values[index];
    release(values);
    return value;
}

void leak() {
    volatile const int* values = allocate();
    values = nullptr;
    static_cast<void>(values);
}

int overflow(int value) {
    return value + std::numeric_limits<int>::max();
}

void increment() {
    for (int i = 0; i < 1000; ++i) ++shared;
}
void race() {
    std::thread first(increment);
    std::thread second(increment);
    first.join();
    second.join();
}

}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "clean";
    if (mode == "free") return readAfterRelease();
    if (mode == "overrun") return readPastEnd(argc + 2);
    if (mode == "leak") leak();
    if (mode == "undefined") return overflow(argc) == 0 ? 1 : 0;
    if (mode == "race") race();
    return 0;
}
