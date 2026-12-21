// Programme mesuré par les tests de `dragon-eyes profile`. Compilé sans optimisation.
#include <chrono>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

volatile unsigned long long sink = 0;
std::mutex contended;

unsigned long long hotLoop(int milliseconds) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    unsigned long long total = 0;
    while (std::chrono::steady_clock::now() < end) {
        for (unsigned i = 0; i < 20000; ++i) total = total * 31 + i;
    }
    return total;
}

void coldWork() {
    sink = sink + hotLoop(20);
}

void busy() {
    sink = sink + hotLoop(300);
    coldWork();
}

void leakBlocks() {
    for (int i = 0; i < 10; ++i) {
        char* block = new char[1000];
        block[0] = 'x';
        sink = sink + static_cast<unsigned char>(block[0]);
    }
}

void balancedBlocks() {
    for (int i = 0; i < 100; ++i) {
        const std::vector<int> values(100, i);
        sink = sink + static_cast<unsigned>(values[0]);
    }
}

void worker() {
    sink = sink + hotLoop(150);
}

void waitForLock() {
    const std::lock_guard lock(contended);
    sink = sink + 1;
}

void threads() {
    std::thread first(worker);
    std::thread second;
    {
        const std::lock_guard lock(contended);
        second = std::thread(waitForLock);
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
    }
    first.join();
    second.join();
}

void writeThrough(int* pointer) {
    *pointer = 1;
}
void crashNull() {
    writeThrough(nullptr);
}

}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "busy";
    if (mode == "busy") busy();
    if (mode == "memory") {
        leakBlocks();
        balancedBlocks();
    }
    if (mode == "threads") threads();
    if (mode == "crash") crashNull();
    if (mode == "throw") throw std::string("non attrapée");
    if (mode == "forever") hotLoop(60000);
    if (mode == "echo") std::cout << (argc > 2 ? argv[2] : "") << '\n';
    return mode == "echo" ? 7 : 0;
}
