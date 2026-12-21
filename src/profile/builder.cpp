#include "profile/builder.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <numeric>
#include <ranges>
#include <set>
#include <tuple>

#include "profile/function_locator.hpp"
#include "util/files.hpp"

namespace dragon_eyes {

namespace {

/// Trame d'une pile, avec la fonction du projet à laquelle elle appartient.
struct Frame {
    StackFrame info;
    const FunctionInfo* function = nullptr;  ///< Nul si inconnue de l'analyse statique.
    bool isProject = false;
};

/// Retrouve les fonctions du projet d'après le fichier et la ligne.
class FrameResolver {
public:
    FrameResolver(const Capture& capture, const Project& project, std::string program)
        : locator_(project), program_(std::move(program)) {
        for (const auto& [address, frames] : capture.symbols) {
            for (const auto& frame : frames) frames_[address].push_back(resolve(frame));
        }
        matched_ = std::ranges::any_of(frames_, [](const auto& entry) {
            return std::ranges::any_of(entry.second, &Frame::isProject);
        });
        if (!matched_) acceptProgram();
    }

    /// Faux si le programme ne contient aucune source du projet analysé.
    bool matched() const { return matched_; }

    /// Vrai si l'adresse appartient à l'agent de mesure.
    bool isAgent(std::uint64_t address) const {
        const auto frames = frames_.find(address);
        return frames != frames_.end() && !frames->second.empty() &&
               frames->second.front().info.module.find("dragon_eyes_agent") != std::string::npos;
    }

    /// Vrai si le programme était occupé par la mesure : l'agent, ou ce qu'il appelle en dehors des
    /// vraies fonctions d'allocation, seules à porter « Heap » dans leur nom.
    bool isOwnCost(const std::vector<std::uint64_t>& stack) const {
        for (std::size_t i = 0; i < stack.size(); ++i) {
            if (!isAgent(stack[i])) continue;
            if (i == 0) return true;
            const auto callee = frames_.find(stack[i - 1]);
            return callee == frames_.end() || callee->second.empty() ||
                   callee->second.back().info.function.find("Heap") == std::string::npos;
        }
        return false;
    }

    /// Trames d'une pile, la plus profonde d'abord, sans celles de l'agent.
    std::vector<const Frame*> expand(const std::vector<std::uint64_t>& addresses) const {
        std::vector<const Frame*> result;
        for (const std::uint64_t address : addresses) {
            const auto frames = frames_.find(address);
            if (frames == frames_.end() || isAgent(address)) continue;
            for (const Frame& frame : frames->second) result.push_back(&frame);
        }
        return result;
    }

private:
    Frame resolve(const StackFrame& symbol) const {
        Frame frame{symbol, nullptr, false};
        frame.isProject = locator_.locate(frame.info, &frame.function);
        return frame;
    }

    /// Sans projet correspondant, on montre au moins les fonctions du programme lui-même.
    void acceptProgram() {
        for (auto& [address, frames] : frames_) {
            for (Frame& frame : frames) {
                frame.isProject = frame.info.line > 0 &&
                                  lowercase(frame.info.module) == lowercase(program_) &&
                                  !isSystemSource(frame.info.file);
            }
        }
    }

    static bool isSystemSource(const std::string& file) {
        const std::string path = lowercase(file);
        return std::ranges::any_of(
            std::array{"/usr/include", "/usr/lib", "\\vc\\tools\\msvc", "/vc/tools/msvc", "vctools",
                       "windows kits", "minkernel", "onecore"},
            [&](const char* part) { return path.find(part) != std::string::npos; });
    }

    FunctionLocator locator_;
    std::string program_;
    std::map<std::uint64_t, std::vector<Frame>> frames_;
    bool matched_ = false;
};

class ProfileBuilder {
public:
    ProfileBuilder(const Capture& capture, const FrameResolver& resolver, Profile& profile)
        : capture_(capture), resolver_(resolver), profile_(profile) {}

    void run() {
        for (const RawStack& stack : capture_.stacks) add(stack);
        for (const RawThread& thread : capture_.threads) add(thread);
        for (const RawCrash& crash : capture_.crashes) add(crash);
        sortFunctions();
        keepMainSites();
        noteOwnCost();
        noteOutsideTime();
        for (const auto& [key, line] : lines_) profile_.lines.push_back(line);
        std::ranges::sort(profile_.lines, std::greater{}, &ProfileLine::totalMs);
    }

private:
    void add(const RawStack& stack) {
        if (stack.cpuMs > 0 && resolver_.isOwnCost(stack.frames)) {
            ownMs_ += stack.cpuMs;
            return;  // Le programme, sans nous, n'aurait pas dépensé ce temps.
        }
        profile_.cpuMs += stack.cpuMs;
        profile_.allocations += stack.allocations;
        profile_.allocatedBytes += stack.allocatedBytes;
        const auto frames = resolver_.expand(stack.frames);
        std::set<std::size_t> functions;
        std::set<std::pair<std::size_t, std::size_t>> calls;
        std::set<std::pair<std::string, unsigned>> lines;
        constexpr std::size_t kNone = ~std::size_t{0};
        std::size_t callee = kNone;
        for (const Frame* frame : frames) {
            if (!frame->isProject) continue;
            const std::size_t index = functionOf(*frame);
            ProfiledFunction& function = profile_.functions[index];
            if (callee == kNone) {
                function.selfMs += stack.cpuMs;
                function.waitMs += stack.waitMs;
                function.allocations += stack.allocations;
                function.allocatedBytes += stack.allocatedBytes;
                lineOf(*frame).selfMs += stack.cpuMs;
            } else if (callee != index) {
                calls.emplace(index, callee);
            }
            // Une fonction récursive apparaît plusieurs fois, mais son temps ne compte qu'une.
            if (functions.insert(index).second) function.totalMs += stack.cpuMs;
            if (lines.emplace(frame->info.file, frame->info.line).second) {
                lineOf(*frame).totalMs += stack.cpuMs;
            }
            callee = index;
        }
        for (const auto& call : calls) {
            if (stack.cpuMs > 0) edges_[call] += stack.cpuMs;
        }
        if (stack.allocations > 0) addSite(stack, frames);
    }

    void noteOutsideTime() {
        double attributed = 0.0;
        for (const auto& function : profile_.functions) attributed += function.selfMs;
        const double outside = profile_.cpuMs - attributed;
        constexpr double kNotable = 0.1;
        if (profile_.functions.empty() || outside <= profile_.cpuMs * kNotable) return;
        profile_.notes.push_back(std::to_string(static_cast<long long>(outside)) +
                                 " ms de processeur sans fonction du projet dans la pile : "
                                 "démarrage, ou fils créés par des bibliothèques");
    }

    void noteOwnCost() {
        const double own = ownMs_ + capture_.ownMs;
        constexpr double kNotable = 0.1;
        if (own <= profile_.cpuMs * kNotable) return;
        profile_.notes.push_back(
            "Suivi des allocations : " + std::to_string(static_cast<long long>(own)) +
            " ms de processeur en plus, exclues des temps par fonction "
            "(--no-allocations pour une mesure plus légère)");
    }

    std::size_t functionOf(const Frame& frame) {
        const std::string& key =
            frame.info.functionId.empty() ? frame.info.function : frame.info.functionId;
        const auto [known, inserted] = indices_.try_emplace(key, profile_.functions.size());
        if (inserted) {
            ProfiledFunction function;
            function.name = frame.info.function.empty() ? "?" : frame.info.function;
            function.functionId = frame.info.functionId;
            function.file = frame.info.file;
            const bool known_ = frame.function != nullptr;
            function.line = known_ ? frame.function->location.line : frame.info.line;
            function.endLine = known_ ? frame.function->endLine : frame.info.line;
            profile_.functions.push_back(std::move(function));
        }
        return known->second;
    }

    ProfileLine& lineOf(const Frame& frame) {
        ProfileLine& line = lines_[{frame.info.file, frame.info.line}];
        line.file = frame.info.file;
        line.line = frame.info.line;
        return line;
    }

    /// Pile à partir de la première fonction du projet : le détail de malloc n'apprend rien.
    static std::vector<StackFrame> visibleStack(const std::vector<const Frame*>& frames) {
        constexpr std::size_t kMaxFrames = 12;
        std::vector<StackFrame> stack;
        for (const Frame* frame : frames) {
            if (stack.empty() && !frame->isProject) continue;
            if (stack.size() == kMaxFrames) break;
            if (frame->isProject) stack.push_back(frame->info);
        }
        return stack;
    }

    void addSite(const RawStack& raw, const std::vector<const Frame*>& frames) {
        auto stack = visibleStack(frames);
        if (stack.empty()) return;
        std::string key;
        for (const auto& frame : stack) {
            key += frame.function + ":" + std::to_string(frame.line) + "\n";
        }
        AllocationSite& site = sites_[key];
        site.stack = std::move(stack);
        site.count += raw.allocations;
        site.bytes += raw.allocatedBytes;
        site.liveCount += raw.liveCount;
        site.liveBytes += raw.liveBytes;
    }

    /// Les plus gros volumes, et tout ce qui n'a pas été libéré.
    void keepMainSites() {
        constexpr std::size_t kLargest = 50;
        constexpr std::size_t kMaximum = 300;
        std::vector<AllocationSite> sites;
        for (auto& [key, site] : sites_) sites.push_back(std::move(site));
        std::ranges::sort(sites, std::greater{}, &AllocationSite::bytes);
        for (std::size_t i = 0; i < sites.size(); ++i) {
            const bool keep = i < kLargest || sites[i].liveCount > 0;
            if (keep && profile_.allocationSites.size() < kMaximum) {
                profile_.allocationSites.push_back(std::move(sites[i]));
            }
        }
    }

    std::string outermostFunction(const RawThread& raw) const {
        for (const std::size_t stack : raw.stacks) {
            const auto frames = resolver_.expand(capture_.stacks[stack].frames);
            for (const Frame* frame : frames | std::views::reverse) {
                if (frame->isProject) return frame->info.function;
            }
        }
        return {};
    }

    void add(const RawThread& raw) {
        constexpr std::size_t kSlices = 60;
        ThreadProfile thread;
        thread.id = raw.id;
        thread.name = raw.name;
        thread.startMs = raw.startMs;
        thread.endMs = raw.endMs;
        thread.cpuMs = raw.cpuMs;
        thread.waitMs = raw.waitMs;
        thread.activity.assign(kSlices, 0.0);
        const double slice = std::max(capture_.durationMs / kSlices, 1e-9);
        for (const auto& [time, cpu] : raw.activity) {
            const auto index = static_cast<std::size_t>(std::max(0.0, time) / slice);
            thread.activity[std::min(index, kSlices - 1)] += cpu / slice;
        }
        for (double& share : thread.activity) share = std::min(1.0, share);
        // Sans nom donné par le programme, la fonction la plus externe identifie le fil.
        const std::string entry = outermostFunction(raw);
        if (thread.name.empty()) thread.name = entry;
        // Fils créés par le système, inactifs et sans code du projet : du bruit.
        constexpr double kNegligible = 0.02;
        const bool idle = raw.cpuMs < capture_.durationMs * kNegligible;
        if (raw.mayBeSystem && thread.name.empty() && idle) return;
        profile_.threads.push_back(std::move(thread));
    }

    void add(const RawCrash& raw) {
        Crash crash{raw.kind, raw.detail, raw.threadId, {}};
        for (const Frame* frame : resolver_.expand(raw.frames)) {
            if (!frame->info.function.empty() || frame->isProject)
                crash.stack.push_back(frame->info);
        }
        profile_.crashes.push_back(std::move(crash));
    }

    /// Trie par temps propre et renumérote les arêtes en conséquence.
    void sortFunctions() {
        std::vector<std::size_t> order(profile_.functions.size());
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::ranges::sort(order, [&](std::size_t a, std::size_t b) {
            const auto& x = profile_.functions[a];
            const auto& y = profile_.functions[b];
            return std::tie(x.selfMs, x.totalMs, x.allocations) >
                   std::tie(y.selfMs, y.totalMs, y.allocations);
        });
        std::vector<std::size_t> position(order.size());
        std::vector<ProfiledFunction> sorted;
        for (std::size_t i = 0; i < order.size(); ++i) {
            position[order[i]] = i;
            sorted.push_back(std::move(profile_.functions[order[i]]));
        }
        profile_.functions = std::move(sorted);
        for (const auto& [call, ms] : edges_) {
            profile_.edges.push_back({position[call.first], position[call.second], ms});
        }
    }

    const Capture& capture_;
    const FrameResolver& resolver_;
    Profile& profile_;
    std::map<std::string, std::size_t> indices_;
    std::map<std::pair<std::size_t, std::size_t>, double> edges_;
    std::map<std::pair<std::string, unsigned>, ProfileLine> lines_;
    std::map<std::string, AllocationSite> sites_;
    double ownMs_ = 0.0;
};

}  // namespace

Profile buildProfile(const Capture& capture, const CaptureOptions& options,
                     const Project& project) {
    Profile profile;
    profile.program = options.command.front();
    profile.arguments.assign(options.command.begin() + 1, options.command.end());
    profile.exitCode = capture.exitCode;
    profile.stopped = capture.stopped;
    profile.durationMs = capture.durationMs;
    profile.samples = capture.samples;
    profile.peakBytes = capture.peakBytes;
    profile.notes = capture.notes;
    if (!options.allocations)
        profile.notes.emplace_back("Allocations non mesurées (--no-allocations)");
    const FrameResolver resolver(capture, project, toUtf8(fromUtf8(profile.program).filename()));
    if (!resolver.matched() && !capture.stacks.empty()) {
        profile.notes.emplace_back(
            "Aucune source du projet analysé reconnue dans ce programme : le compiler avec les "
            "informations de débogage (/Zi ou -g), ou indiquer ses sources avec --project");
    }
    ProfileBuilder(capture, resolver, profile).run();
    return profile;
}

}  // namespace dragon_eyes
