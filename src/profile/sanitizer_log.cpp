#include "profile/sanitizer_log.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <optional>

#include "util/files.hpp"

namespace dragon_eyes {

namespace {

constexpr auto kNone = std::string_view::npos;

struct Translation {
    std::string_view text;
    const char* french;
};

/// Début du nom donné par le sanitizer -> explication.
constexpr std::array kErrors{
    Translation{"heap-use-after-free", "mémoire utilisée après sa libération"},
    Translation{"heap-buffer-overflow", "accès hors d'un bloc alloué"},
    Translation{"stack-buffer-", "accès hors d'un tableau local"},
    Translation{"dynamic-stack-buffer-overflow", "accès hors d'un tableau local"},
    Translation{"global-buffer-overflow", "accès hors d'un tableau global"},
    Translation{"container-overflow", "accès hors du contenu d'un conteneur"},
    Translation{"stack-use-after-return", "variable locale utilisée après la fin de sa fonction"},
    Translation{"stack-use-after-scope", "variable locale utilisée hors de son bloc"},
    Translation{"attempting double-free", "mémoire libérée deux fois"},
    Translation{"attempting free on address", "libération d'une adresse qui n'a pas été allouée"},
    Translation{"alloc-dealloc-mismatch", "allocation et libération de familles différentes"},
    Translation{"new-delete-type-mismatch", "delete d'un objet d'une autre taille"},
    Translation{"requested allocation size", "taille d'allocation démesurée"},
    Translation{"SEGV", "accès à une adresse invalide"},
    Translation{"access-violation", "accès à une adresse invalide"},
    Translation{"stack-overflow", "pile épuisée, récursion sans fin ?"},
    Translation{"use-of-uninitialized-value", "valeur jamais initialisée"},
    Translation{"data race", "accès concurrents sans synchronisation"},
    Translation{"lock-order-inversion",
                "verrous pris dans un ordre différent, interblocage possible"},
    Translation{"thread leak", "fil d'exécution jamais attendu"},
    Translation{"destroy of a locked mutex", "verrou détruit alors qu'il est pris"},
    Translation{"unlock of an unlocked mutex", "verrou relâché sans avoir été pris"},
    Translation{"double lock of a mutex", "verrou repris par le fil qui le tient déjà"},
    Translation{"signal-unsafe call", "fonction interdite dans un gestionnaire de signal"},
};

constexpr std::array kUndefined{
    Translation{"signed integer overflow", "débordement d'un entier signé"},
    Translation{"division by zero", "division par zéro"},
    Translation{"index ", "indice hors du tableau"},
    Translation{"shift exponent", "décalage de bits invalide"},
    Translation{"left shift", "décalage de bits invalide"},
    Translation{"load of null pointer", "pointeur nul déréférencé"},
    Translation{"store to null pointer", "pointeur nul déréférencé"},
    Translation{"member access within null", "pointeur nul déréférencé"},
    Translation{"member call on null", "méthode appelée sur un pointeur nul"},
    Translation{"reference binding to null", "référence liée à un pointeur nul"},
    Translation{"null pointer passed", "pointeur nul interdit pour cet argument"},
    Translation{"load of misaligned", "adresse mal alignée"},
    Translation{"store to misaligned", "adresse mal alignée"},
    Translation{"member access within misaligned", "adresse mal alignée"},
    Translation{"load of value", "valeur impossible pour ce type"},
    Translation{"execution reached the end", "fonction terminée sans return"},
    Translation{"execution reached an unreachable", "endroit déclaré inatteignable"},
    Translation{"downcast of", "conversion vers un type qui n'est pas celui de l'objet"},
    Translation{"member call on address", "méthode appelée sur un objet d'un autre type"},
    Translation{"applying ", "calcul d'adresse hors de l'objet"},
    Translation{"pointer index expression", "calcul d'adresse hors de l'objet"},
};

/// Titre des piles secondaires, d'après un mot de la ligne qui les annonce.
constexpr std::array kTitles{
    Translation{"freed by", "Libérée ici"},
    Translation{"allocated by", "Allouée ici"},
    Translation{"Location is heap block", "Allouée ici"},
    Translation{"revious atomic", "Accès précédent"},
    Translation{"revious read", "Accès précédent"},
    Translation{"revious write", "Accès précédent"},
    Translation{"Thread T", "Fil créé ici"},
    Translation{"Mutex ", "Verrou"},
    Translation{"Uninitialized value was", "Valeur créée ici"},
    Translation{"located in stack of", "Fonction de la variable"},
};

template <std::size_t N>
const char* translate(const std::array<Translation, N>& table, std::string_view text) {
    const auto entry = std::ranges::find_if(
        table, [&](const Translation& known) { return text.starts_with(known.text); });
    return entry == table.end() ? nullptr : entry->french;
}

bool isDigit(char c) {
    return c >= '0' && c <= '9';
}

/// Nombre placé juste après `marker`, ou 0.
std::uint64_t numberAfter(std::string_view line, std::string_view marker) {
    const auto at = line.find(marker);
    std::uint64_t value = 0;
    if (at != kNone) {
        const char* start = line.data() + at + marker.size();
        std::from_chars(start, line.data() + line.size(), value);
    }
    return value;
}

/// Retire « :nombre » à la fin du texte.
std::optional<unsigned> takeNumber(std::string_view& text) {
    const auto colon = text.rfind(':');
    if (colon == kNone || colon + 1 == text.size()) return std::nullopt;
    const std::string_view digits = text.substr(colon + 1);
    unsigned value = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), value);
    if (error != std::errc{} || end != digits.data() + digits.size()) return std::nullopt;
    text = text.substr(0, colon);
    return value;
}

/// « fichier:ligne » ou « fichier:ligne:colonne ».
bool parsePlace(std::string_view text, StackFrame& frame) {
    const auto last = takeNumber(text);
    if (!last) return false;
    const auto before = takeNumber(text);
    if (text.empty()) return false;
    frame.line = before.value_or(*last);
    frame.file = toUtf8(fromUtf8(text));
    return true;
}

/// Début d'un chemin absolu, précédé d'une espace : il peut contenir des espaces, comme le nom de
/// la fonction qui le précède.
std::size_t findPath(std::string_view text) {
    for (std::size_t i = 0; i + 2 < text.size(); ++i) {
        if (text[i] != ' ') continue;
        const bool drive = std::isalpha(static_cast<unsigned char>(text[i + 1])) != 0 &&
                           text[i + 2] == ':' && i + 3 < text.size() &&
                           (text[i + 3] == '\\' || text[i + 3] == '/');
        if (text[i + 1] == '/' || drive) return i;
    }
    return kNone;
}

/// Retire « (module+0x12) » à la fin du texte, et renvoie le module.
std::string takeModule(std::string_view& text) {
    if (const auto build = text.find(" (BuildId:"); build != kNone) text = text.substr(0, build);
    const auto open = text.rfind('(');
    if (open == kNone || !text.ends_with(')')) return {};
    const std::string_view inside = text.substr(open + 1, text.size() - open - 2);
    const auto plus = inside.rfind("+0x");
    if (plus == kNone) return {};
    text = text.substr(0, open);
    while (text.ends_with(' ')) text.remove_suffix(1);
    const std::string_view module = inside.substr(0, plus);
    const auto slash = module.find_last_of("/\\");
    return std::string(slash == kNone ? module : module.substr(slash + 1));
}

/// « #1 0x55d0 in f(int) /src/a.cpp:10:5 », ou pour ThreadSanitizer
/// « #1 f(int) /src/a.cpp:10 (programme+0x12) ».
std::optional<StackFrame> parseFrame(std::string_view line) {
    if (line.size() < 4 || line[0] != '#' || !isDigit(line[1])) return std::nullopt;
    line.remove_prefix(std::min(line.find(' '), line.size()));
    while (line.starts_with(' ')) line.remove_prefix(1);
    if (line.starts_with("0x")) {
        line.remove_prefix(std::min(line.find(' '), line.size()));
        while (line.starts_with(' ')) line.remove_prefix(1);
        if (line.starts_with("in ")) line.remove_prefix(3);
    }
    StackFrame frame;
    frame.module = takeModule(line);
    for (const std::string_view unknown : {" ??:?", " ??:0"}) {  // Réponse d'addr2line.
        if (line.ends_with(unknown)) line.remove_suffix(unknown.size());
    }
    auto place = findPath(line);
    if (place == kNone) place = line.rfind(' ');
    if (place != kNone && parsePlace(line.substr(place + 1), frame)) {
        line = line.substr(0, place);
    } else if (line.ends_with(" <null>")) {
        line.remove_suffix(7);
    }
    frame.function = line == "<null>" ? "" : std::string(line);
    return frame;
}

class LogParser {
public:
    SanitizerLog run(std::string_view text) {
        for (std::string_view line : split(text, '\n')) {
            while (line.ends_with('\r') || line.ends_with(' ')) line.remove_suffix(1);
            while (line.starts_with(' ')) line.remove_prefix(1);
            if (!line.empty()) read(line);
        }
        finish();
        return std::move(log_);
    }

private:
    void read(std::string_view line) {
        if (const auto frame = parseFrame(line)) {
            addFrame(*frame, line);
        } else if (line.starts_with("SUMMARY: ")) {
            finish();
        } else if (!readHeader(line) && !readUndefined(line) && !readLeak(line) && current_) {
            readDetail(line);
        }
    }

    void finish() {
        if (current_) log_.findings.push_back(std::move(*current_));
        current_.reset();
        title_.clear();
    }

    void start(std::string_view tool, std::string_view kind, std::string message) {
        finish();
        current_ = SanitizerFinding{};
        current_->tool = tool;
        current_->kind = kind;
        current_->message = std::move(message);
    }

    /// « ==12==ERROR: AddressSanitizer: heap-use-after-free on address... »
    bool readHeader(std::string_view line) {
        constexpr std::string_view kMarker = "Sanitizer: ";
        const auto marker = line.find(kMarker);
        if (marker == kNone) return false;
        const auto level = line.rfind(": ", marker);
        if (level == kNone) return false;
        const std::string_view tool = line.substr(level + 2, marker + 9 - level - 2);
        const std::string_view text = line.substr(marker + kMarker.size());
        if (line.substr(0, level).ends_with("FATAL")) {
            finish();
            log_.failures.push_back(std::string(tool) + " : " + std::string(text));
            return true;
        }
        if (tool == "LeakSanitizer") {
            finish();  // Chaque fuite est détaillée plus bas.
            return true;
        }
        const std::string_view kind =
            text.substr(0, std::min({text.find(" on "), text.find(" ("), text.size()}));
        const char* french = translate(kErrors, text);
        start(tool, kind, french != nullptr ? french : std::string(kind));
        return true;
    }

    /// « /src/a.cpp:12:9: runtime error: signed integer overflow: ... »
    bool readUndefined(std::string_view line) {
        constexpr std::string_view kMarker = ": runtime error: ";
        const auto marker = line.find(kMarker);
        if (marker == kNone) return false;
        const std::string_view text = line.substr(marker + kMarker.size());
        const char* french = translate(kUndefined, text);
        start("UndefinedBehaviorSanitizer", text.substr(0, text.find(':')),
              french != nullptr ? french : "comportement indéfini");
        current_->detail = text;
        StackFrame place;
        if (parsePlace(line.substr(0, marker), place)) {
            current_->stacks.push_back({{}, {std::move(place)}});
            placeOnly_ = true;
        }
        return true;
    }

    /// « Direct leak of 40 byte(s) in 1 object(s) allocated from: »
    bool readLeak(std::string_view line) {
        if (line.starts_with("Indirect leak of ")) {  // Conséquence d'une fuite directe.
            finish();
            return true;
        }
        if (!line.starts_with("Direct leak of ")) return false;
        start("LeakSanitizer", "leak", "mémoire jamais libérée");
        const std::uint64_t bytes = numberAfter(line, "leak of ");
        const std::uint64_t objects = numberAfter(line, " in ");
        current_->detail =
            std::to_string(objects) + " bloc(s), " + std::to_string(bytes) + " octets";
        return true;
    }

    void readDetail(std::string_view line) {
        // Seule la première pile dit où l'erreur a lieu ; les suivantes ont un titre.
        const std::uint64_t size = numberAfter(line, " of size ");
        const bool isAccess = size > 0 && current_->stacks.empty();
        if (isAccess) {
            const std::string lower = lowercase(std::string(line));
            current_->detail =
                (lower.find("write") != std::string::npos ? "écriture de " : "lecture de ") +
                std::to_string(size) + " octet(s)";
        } else if (line.find("points to the zero page") != kNone) {
            current_->detail = "pointeur nul";
        } else if (const auto name = variableIn(line); !name.empty()) {
            current_->detail += (current_->detail.empty() ? "" : ", ") + ("variable " + name);
        }
        title_.clear();
        for (const Translation& title : kTitles) {
            if (line.find(title.text) == kNone) continue;
            title_ = title.french;
            break;
        }
        if (title_.empty() && line.ends_with(':')) title_ = line.substr(0, line.size() - 1);
    }

    /// Variable débordée (« 'buffer' (line 3) <== ... ») ou partagée (« Location is global 'x' »).
    static std::string variableIn(std::string_view line) {
        const bool names = line.find("<== Memory access") != kNone ||
                           line.find("global variable '") != kNone ||
                           line.starts_with("Location is global '");
        const auto open = line.find('\'');
        const auto close = open == kNone ? kNone : line.find('\'', open + 1);
        if (!names || close == kNone) return {};
        return "« " + std::string(line.substr(open + 1, close - open - 1)) + " »";
    }

    void addFrame(const StackFrame& frame, std::string_view line) {
        if (!current_) return;
        const bool first = line.starts_with("#0 ");
        // UBSan répète dans la pile l'emplacement déjà donné par sa première ligne.
        if (first && placeOnly_) {
            placeOnly_ = false;
            if (frame.file.empty()) return;  // Sans symboles, sa première ligne en dit plus.
            current_->stacks.clear();
        }
        if (first || current_->stacks.empty()) {
            current_->stacks.push_back({current_->stacks.empty() ? std::string{} : title_, {}});
            title_.clear();
        }
        constexpr std::size_t kMaxFrames = 40;
        auto& frames = current_->stacks.back().frames;
        if (frames.size() < kMaxFrames) frames.push_back(frame);
    }

    SanitizerLog log_;
    std::optional<SanitizerFinding> current_;
    std::string title_;       ///< Titre annoncé pour la prochaine pile.
    bool placeOnly_ = false;  ///< La pile actuelle ne vient que d'un « fichier:ligne ».
};

}  // namespace

SanitizerLog parseSanitizerLog(std::string_view text) {
    return LogParser().run(text);
}

}  // namespace dragon_eyes
