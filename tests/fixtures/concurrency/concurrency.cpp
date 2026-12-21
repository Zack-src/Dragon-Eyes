// Chaque fonction ou classe « bad » contient le défaut annoncé, chaque « good » est correcte.
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

namespace {

int badGlobal = 0;
int goodGlobal = 0;
std::atomic<int> goodAtomic{0};
int goodBeforeAndAfter = 0;
std::mutex globalMutex;

void badWorker() { ++badGlobal; }

void goodWorker() {
    const std::lock_guard lock(globalMutex);
    ++goodGlobal;
    ++goodAtomic;
}

void sequentialWorker() { ++goodBeforeAndAfter; }

}  // namespace

int badRace() {
    std::thread first(badWorker);
    ++badGlobal;
    first.join();
    return badGlobal;
}

int goodRace() {
    goodBeforeAndAfter = 1;
    std::thread first(goodWorker);
    std::thread second(goodWorker);
    {
        const std::scoped_lock lock(globalMutex);
        ++goodGlobal;
    }
    first.join();
    second.join();
    std::thread third(sequentialWorker);
    third.join();
    return goodGlobal + goodBeforeAndAfter;
}

int badLambda() {
    int total = 0;
    std::vector<std::thread> workers;
    for (int i = 0; i < 4; ++i) {
        workers.emplace_back([&] { total += 1; });
    }
    for (auto& worker : workers) worker.join();
    return total;
}

int goodLambda() {
    int total = 0;
    std::mutex mutex;
    std::vector<int> parts(4);
    std::vector<std::thread> workers;
    for (int i = 0; i < 4; ++i) {
        workers.emplace_back([&, i] {
            parts[static_cast<std::size_t>(i)] = i;
            const std::lock_guard lock(mutex);
            total += i;
        });
    }
    for (auto& worker : workers) worker.join();
    return total + parts[0];
}

// --- Verrou oublié ---------------------------------------------------------------------
class Account {
public:
    void deposit(int amount) {
        const std::lock_guard lock(mutex_);
        balance_ += amount;
    }
    void withdraw(int amount) {
        const std::lock_guard lock(mutex_);
        apply(-amount);
    }
    int badBalance() const { return balance_; }
    int goodBalance() const {
        const std::lock_guard lock(mutex_);
        return balance_;
    }

private:
    void apply(int amount) { balance_ += amount; }  // Toujours appelée avec le verrou.

    mutable std::mutex mutex_;
    int balance_ = 0;
};

void badEarlyExit(bool ready) {
    globalMutex.lock();
    if (!ready) return;
    ++goodGlobal;
    globalMutex.unlock();
}

void goodEarlyExit(bool ready) {
    globalMutex.lock();
    if (!ready) {
        globalMutex.unlock();
        return;
    }
    ++goodGlobal;
    globalMutex.unlock();
}

// --- Interblocages ---------------------------------------------------------------------
class Pair {
public:
    void badForward() {
        const std::lock_guard a(left_);
        const std::lock_guard b(right_);
        ++count_;
    }
    void backward() {
        const std::lock_guard b(right_);
        takeLeft();
    }
    void goodTogether() {
        const std::scoped_lock both(left_, right_);
        ++count_;
    }

private:
    void takeLeft() {
        const std::lock_guard a(left_);
        ++count_;
    }

    std::mutex left_;
    std::mutex right_;
    int count_ = 0;
};

class Reentrant {
public:
    void badReenter() {
        const std::lock_guard lock(mutex_);
        refresh();
    }
    void goodReenter() {
        const std::lock_guard lock(recursive_);
        refreshRecursive();
    }
    void goodRelease() {
        {
            const std::lock_guard lock(mutex_);
            ++value_;
        }
        refresh();
    }

private:
    void refresh() {
        const std::lock_guard lock(mutex_);
        ++value_;
    }
    void refreshRecursive() {
        const std::lock_guard lock(recursive_);
        ++other_;
    }

    std::mutex mutex_;
    std::recursive_mutex recursive_;
    int value_ = 0;
    int other_ = 0;
};

// --- Classe qui lance son propre fil ---------------------------------------------------
class Service {
public:
    void start() { thread_ = std::thread(&Service::loop, this); }
    void badStop() {
        stopping_ = true;
        thread_.join();
    }

private:
    void loop() {
        while (!stopping_) ++ticks_;
    }

    std::thread thread_;
    bool stopping_ = false;
    int ticks_ = 0;
};

int main() {
    Account account;
    account.deposit(2);
    account.withdraw(1);
    Pair pair;
    pair.badForward();
    pair.backward();
    pair.goodTogether();
    Reentrant reentrant;
    reentrant.badReenter();
    reentrant.goodReenter();
    reentrant.goodRelease();
    Service service;
    service.start();
    service.badStop();
    badEarlyExit(true);
    goodEarlyExit(true);
    return badRace() + goodRace() + badLambda() + goodLambda() + account.badBalance() +
           account.goodBalance();
}
