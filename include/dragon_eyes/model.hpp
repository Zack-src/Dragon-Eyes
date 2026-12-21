// Modèle de données de Dragon-Eyes.
//
// L'analyse se fait en deux temps : le parseur (libclang) extrait des *faits* et
// remplit ce modèle, puis les règles le consultent. Les règles et les plugins ne
// dépendent donc jamais de libclang, et le modèle peut être sérialisé tel quel.
#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace dragon_eyes {

/// Position dans un fichier. `file` est relatif à la racine du projet ('/' partout).
struct Location {
    std::string file;
    unsigned line = 0;
    unsigned column = 0;
};

enum class Severity { Info, Warning, Error };
enum class Category { Security, Bug, Performance, Maintainability, Style };

/// Problème ou suggestion produit par une règle.
struct Issue {
    std::string ruleId;
    Severity severity = Severity::Info;
    Category category = Category::Maintainability;
    Location location;
    std::string message;
    std::string suggestion;
    std::string symbolId;  ///< Fonction ou classe concernée (vide si niveau fichier).
    std::vector<std::string> references;  ///< Normes : "CWE-78", "CERT STR31-C"...
    bool known = false;                   ///< Présent dans la référence de départ du projet.
};

/// Constructions repérées dans l'AST, interprétées ensuite par les règles.
enum class FactKind {
    CStyleCast,
    CStylePointerCast,
    ReinterpretCast,
    ConstCast,
    RawNew,
    ManualDelete,
    LeakedAllocation,
    CatchByValue,
    EmptyCatch,
    Goto,
    CArray,
    ExpensiveParam,
    RangeCopy,
    ConstructInLoop,
    CostlyLoopCondition,
    DoubleLookup,
    StringAppendInLoop,
    EndlInLoop,
    ColumnMajorAccess,
    TaintedSink,
    UnboundedScanf,
    NullMacro,
    Typedef,
    UsingNamespaceInHeader,
    MissingReserve,
    ThrowingMove,
    UseAfterMove,
    UnsafeHtml,
    DynamicCode,
    ConcatenatedQuery,
    ShellCommand,
    HookOrder,
    EffectDependencies,
    AsyncEffect,
    MissingKey,
    IndexKey,
    NestedComponent,
    StaleResponse,
    OpenRoute,
    UnlimitedRoute,
    UnvalidatedRoute,
    SharedLoginLimit,
    UncleanedSubscription,
    SwallowedError,
    StateMutation,
    SequentialAwait,
    UnknownRoute,  ///< Requête qu'aucune route ne sert.
    WrongMethod,
    BodyMismatch,  ///< Champs envoyés et lus sous des noms différents.
    RawElement,    ///< Balise HTML écrite à la main dans du JSX ; « balise\tclasses ».
    StyleVariant,  ///< Variante de style d'un composant ; « nom\tclasses ».
    ComponentShape,  ///< Arbre JSX d'un composant : un trait par ligne.
    JsxBlock,        ///< Sous-arbre JSX ; « empreinte\téléments\tdernière ligne ».
};

struct Fact {
    FactKind kind = FactKind::Goto;
    Location location;
    std::string detail;  ///< Nom, type ou expression en cause.
    unsigned loopDepth = 0;
};

/// Dans quel fil d'exécution se trouve une instruction, vue depuis sa fonction.
enum class ThreadContext {
    None,      ///< Aucun autre fil lancé par cette fonction n'est actif.
    Overlap,   ///< Pendant qu'un fil lancé par cette fonction tourne encore.
    Single,    ///< Dans une lambda exécutée par un autre fil.
    Repeated,  ///< Idem, lancée plusieurs fois.
};

struct Call {
    std::string calleeId;    ///< Vide si la cible n'a pas pu être résolue.
    std::string calleeName;  ///< Nom qualifié si connu.
    Location location;
    unsigned loopDepth = 0;
    bool external = false;   ///< Cible hors du projet (bibliothèque système, etc.).
    bool onSelf = false;     ///< Méthode appelée sur le même objet (this).
    bool discarded = false;  ///< Résultat ni utilisé, ni explicitement ignoré.
    ThreadContext thread = ThreadContext::None;
    std::vector<std::string> held;  ///< Verrous pris pendant l'appel.
};

struct GlobalUse {
    std::string globalId;
    Location location;
    bool write = false;
};

struct FieldWrite {
    std::string fieldId;
    Location location;
};

struct Parameter {
    std::string name;
    std::string type;
};

/// D'où vient une valeur, vue depuis la fonction qui l'utilise.
struct ValueOrigin {
    enum class Kind {
        External,   ///< Entrée extérieure au programme : réseau, fichier, saisie.
        Launch,     ///< Choisie par qui lance le programme : arguments, environnement.
        Secret,     ///< Mot de passe ou clé, d'après son nom.
        Parameter,  ///< Paramètre `index` de la fonction.
        Result,     ///< Résultat de l'appel `call`.
        Output,     ///< Écrite par l'appel `call` dans son argument `index`.
    };
    Kind kind = Kind::External;
    unsigned call = 0;  ///< Indice dans DataFlow::calls.
    unsigned index = 0;
    std::string name;  ///< Du secret.
    auto operator<=>(const ValueOrigin&) const = default;
};
using ValueOrigins = std::vector<ValueOrigin>;

struct FlowCall {
    std::string calleeId;
    Location location;
    std::vector<ValueOrigins> arguments;
};

/// Opération dangereuse selon la valeur qu'elle reçoit.
struct FlowSink {
    enum class Kind {
        Value,  ///< Commande, taille, indice : toute valeur non contrôlée.
        Query,  ///< Requête SQL.
        Path,   ///< Chemin de fichier.
        Log,    ///< Écran ou journal : dangereux pour un secret.
    };
    Kind kind = Kind::Value;
    Location location;
    std::string detail;
    ValueOrigins origins;
};

/// Circulation des valeurs non contrôlées à travers une fonction.
struct DataFlow {
    std::vector<FlowCall> calls;
    std::vector<FlowSink> sinks;
    ValueOrigins result;
    std::vector<ValueOrigins> outputs;  ///< Par paramètre : ce que la fonction y écrit.
};

/// Un verrou est désigné par l'identifiant de sa variable, suivi de « #objet » s'il
/// appartient à un autre objet que this.
struct LockUse {
    std::string mutexId;
    std::string name;
    Location location;
    std::vector<std::string> held;  ///< Verrous déjà pris à ce moment.
    bool recursive = false;
    bool unreleased = false;  ///< Pris à la main, et encore tenu à une sortie.
};

struct SharedAccess {
    std::string variableId;
    std::string name;
    Location location;
    bool write = false;
    ThreadContext thread = ThreadContext::None;
    std::vector<std::string> held;
};

struct ThreadStart {
    std::string functionId;  ///< Vide si le fil exécute une lambda.
    Location location;
    bool repeated = false;
};

struct Concurrency {
    std::vector<LockUse> locks;
    std::vector<SharedAccess> accesses;
    std::vector<ThreadStart> threads;
};

struct Metrics {
    unsigned lines = 0;
    unsigned cyclomatic = 1;
    unsigned cognitive = 0;
    unsigned maxNesting = 0;
    /// Plus gros bloc imbriqué : candidat naturel à une extraction de fonction.
    unsigned largestBlockStart = 0;
    unsigned largestBlockEnd = 0;
};

struct FunctionInfo {
    std::string id;
    std::string name;
    std::string qualifiedName;
    std::string signature;
    std::string classId;  ///< Vide pour une fonction libre.
    Location location;
    unsigned endLine = 0;
    std::size_t startOffset = 0;  ///< Étendue en octets dans le fichier.
    std::size_t endOffset = 0;
    bool isDefinition = false;
    bool isTemplate = false;
    bool isVirtual = false;
    bool isStatic = false;
    bool isConstructor = false;
    bool isDestructor = false;
    /// Utilisable sans que l'analyse le voie : exportée, redéfinition, issue d'une macro...
    bool isReachableFromOutside = false;
    std::vector<Parameter> parameters;
    Metrics metrics;
    std::vector<Call> calls;
    std::vector<GlobalUse> globals;
    std::vector<std::string> fieldsUsed;  ///< Champs de sa propre classe.
    std::vector<std::string> fieldsRead;  ///< Champs de toute classe du projet.
    std::vector<FieldWrite> fieldWrites;  ///< Affectations sans lecture.
    std::vector<std::string> references;  ///< Fonctions du projet mentionnées, appelées ou non.
    DataFlow flow;
    Concurrency concurrency;
    std::vector<Fact> facts;
};

struct BaseClass {
    std::string id;
    std::string name;
    bool isVirtual = false;
};

struct Field {
    std::string id;
    std::string name;
    std::string type;
    std::string classId;  ///< Classe du projet contenue ou référencée (composition).
    Location location;
    bool isRawPointer = false;
    bool isPrivate = false;
    bool isPlainValue = false;  ///< Nombre, pointeur ou texte : sa seule présence est sans effet.
};

struct ClassInfo {
    std::string id;
    std::string name;
    std::string qualifiedName;
    std::string kind;  ///< class, struct ou union.
    Location location;
    unsigned endLine = 0;
    bool isTemplate = false;
    bool isAbstract = false;
    bool hasVirtualMethods = false;
    bool hasDestructor = false;
    bool hasVirtualDestructor = false;
    bool hasNonPublicDestructor = false;
    bool hasCopyConstructor = false;
    bool hasCopyAssignment = false;
    bool hasDefaultedComparison = false;  ///< `= default` : lit tous les champs.
    unsigned size = 0;        ///< En octets. 0 si inconnue ou imposée (union, champs de bits...).
    unsigned packedSize = 0;  ///< Avec ses champs rangés du plus au moins aligné.
    std::vector<BaseClass> bases;
    std::vector<Field> fields;
    std::vector<std::string> methodIds;
};

struct GlobalInfo {
    std::string id;
    std::string name;
    std::string qualifiedName;
    std::string type;
    Location location;
    bool isConst = false;
    bool isStatic = false;  ///< Liaison interne.
};

struct Include {
    std::string spelling;
    std::string target;  ///< Chemin relatif si la cible est dans le projet, sinon vide.
    unsigned line = 0;
    bool resolved = true;
    bool system = false;  ///< Forme <...>.
    bool used = true;     ///< Faux si rien de ce qu'elle apporte ne sert.
    bool typeOnly = false;  ///< N'apporte que des types TypeScript, effacés à la compilation.
};

struct FileInfo {
    std::string path;
    bool isHeader = false;
    bool hasIncludeGuard = false;
    unsigned lines = 0;
    unsigned codeLines = 0;
    unsigned commentLines = 0;
    std::vector<Include> includes;
    std::vector<Fact> facts;
    std::vector<std::string> references;  ///< Fonctions mentionnées hors de toute fonction.
};

/// Temps passé par clang à lire un en-tête et ceux qu'il inclut.
struct HeaderCost {
    std::string name;  ///< Chemin relatif, ou forme écrite dans #include s'il est externe.
    bool inProject = false;
    unsigned units = 0;
    double totalMs = 0.0;
    double selfMs = 0.0;  ///< Sans les en-têtes qu'il inclut.
};

/// Dépendance interdite par l'architecture du projet (configuration « architecture »).
struct LayerRule {
    std::string from;
    std::vector<std::string> forbid;
    std::string reason;
};

/// Diagnostic du compilateur (clang) ou de son analyseur statique.
struct CompilerDiagnostic {
    std::string flag;  ///< Ex. "-Wuninitialized" ou "unix.Malloc".
    Location location;
    std::string message;
    bool isError = false;
};

struct Commit {
    std::string hash;
    std::string date;  ///< ISO 8601 court (AAAA-MM-JJ).
    std::string author;
    std::string subject;
    std::vector<std::string> files;
};

struct StackFrame {
    std::string function;
    std::string functionId;  ///< Fonction du projet, vide sinon.
    std::string module;
    std::string file;  ///< Relatif si le fichier est dans le projet.
    unsigned line = 0;
};

struct ProfiledFunction {
    std::string name;
    std::string functionId;
    std::string file;
    unsigned line = 0;
    unsigned endLine = 0;
    double selfMs = 0.0;   ///< Processeur, bibliothèques appelées comprises.
    double totalMs = 0.0;  ///< Avec les fonctions du projet qu'elle appelle.
    double waitMs = 0.0;   ///< Bloquée : verrou, entrée-sortie, attente d'un autre fil.
    std::uint64_t allocations = 0;
    std::uint64_t allocatedBytes = 0;
};

struct ProfileEdge {
    std::size_t from = 0;  ///< Indices dans Profile::functions.
    std::size_t to = 0;
    double ms = 0.0;
};

struct ProfileLine {
    std::string file;
    unsigned line = 0;
    double selfMs = 0.0;
    double totalMs = 0.0;
};

struct AllocationSite {
    std::vector<StackFrame> stack;  ///< À partir de la première fonction du projet.
    std::uint64_t count = 0;
    std::uint64_t bytes = 0;
    std::uint64_t liveCount = 0;  ///< Jamais libérées.
    std::uint64_t liveBytes = 0;
};

struct ThreadProfile {
    std::uint64_t id = 0;
    std::string name;
    double startMs = 0.0;
    double endMs = 0.0;
    double cpuMs = 0.0;
    double waitMs = 0.0;
    std::vector<double> activity;  ///< Part de processeur, par tranche de la durée totale.
};

struct Crash {
    std::string kind;
    std::string detail;
    std::uint64_t threadId = 0;
    std::vector<StackFrame> stack;
};

/// Résultat de `dragon-eyes profile`. `program` est vide si rien n'a été mesuré.
struct Profile {
    std::string program;
    std::vector<std::string> arguments;
    int exitCode = 0;
    bool stopped = false;  ///< Interrompu par --duration.
    double durationMs = 0.0;
    double cpuMs = 0.0;
    std::uint64_t samples = 0;
    std::uint64_t allocations = 0;
    std::uint64_t allocatedBytes = 0;
    std::uint64_t peakBytes = 0;
    std::vector<ProfiledFunction> functions;  ///< Par temps propre décroissant.
    std::vector<ProfileEdge> edges;
    std::vector<ProfileLine> lines;
    std::vector<AllocationSite> allocationSites;
    std::vector<ThreadProfile> threads;
    std::vector<Crash> crashes;
    std::vector<std::string> notes;
};

struct SanitizerStack {
    std::string title;  ///< Vide pour la pile où l'erreur a lieu.
    std::vector<StackFrame> frames;
};

/// Erreur relevée par un sanitizer pendant l'exécution.
struct SanitizerFinding {
    std::string tool;  ///< « AddressSanitizer »...
    std::string kind;  ///< Nom donné par l'outil, ex. « heap-use-after-free ».
    std::string message;
    std::string detail;
    unsigned count = 1;
    std::vector<SanitizerStack> stacks;
};

/// Résultat de `dragon-eyes sanitize`. `program` est vide si rien n'a été exécuté.
struct SanitizerRun {
    std::string program;
    std::vector<std::string> arguments;
    int exitCode = 0;
    bool stopped = false;            ///< Interrompu par --duration.
    std::vector<std::string> tools;  ///< Sanitizers reconnus dans le programme.
    std::vector<SanitizerFinding> findings;
    std::vector<std::string> notes;
};

/// Unicité déclarée par le schéma SQL du projet. Noms en minuscules.
struct UniqueKey {
    std::string table;
    std::vector<std::string> columns;
    bool caseless = false;  ///< Insensible à la casse : « lower(x) », citext, collation.
};

struct Project {
    std::string name;
    std::string root;
    std::vector<FileInfo> files;
    std::vector<FunctionInfo> functions;
    std::vector<ClassInfo> classes;
    std::vector<GlobalInfo> globals;
    std::vector<CompilerDiagnostic> diagnostics;
    std::size_t units = 0;            ///< Unités de traduction analysées.
    std::size_t incompleteUnits = 0;  ///< Dont celles qui ne compilent pas.
    std::vector<Commit> commits;
    std::vector<HeaderCost> headerCosts;
    std::vector<LayerRule> layers;
    std::vector<UniqueKey> uniqueKeys;
    /// Colonnes de chaque table créée par les fichiers .sql ; « * » : liste incomplète.
    std::map<std::string, std::set<std::string>> tableColumns;
    Profile profile;
    SanitizerRun sanitizer;
    std::vector<Issue> issues;
    double score = 100.0;  ///< 0 à 100, calculé d'après la densité de problèmes.
};

}  // namespace dragon_eyes
