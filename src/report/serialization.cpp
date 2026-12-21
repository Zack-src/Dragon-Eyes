#include "report/serialization.hpp"

#include <stdexcept>

#include "util/files.hpp"

using nlohmann::json;

namespace dragon_eyes {

NLOHMANN_JSON_SERIALIZE_ENUM(Severity, {{Severity::Info, "info"},
                                        {Severity::Warning, "warning"},
                                        {Severity::Error, "error"}})
NLOHMANN_JSON_SERIALIZE_ENUM(Category, {{Category::Security, "security"},
                                        {Category::Bug, "bug"},
                                        {Category::Performance, "performance"},
                                        {Category::Maintainability, "maintainability"},
                                        {Category::Style, "style"}})
NLOHMANN_JSON_SERIALIZE_ENUM(FactKind,
                             {{FactKind::CStyleCast, "c-style-cast"},
                              {FactKind::CStylePointerCast, "c-style-pointer-cast"},
                              {FactKind::ReinterpretCast, "reinterpret-cast"},
                              {FactKind::ConstCast, "const-cast"},
                              {FactKind::RawNew, "raw-new"},
                              {FactKind::ManualDelete, "manual-delete"},
                              {FactKind::LeakedAllocation, "leaked-allocation"},
                              {FactKind::CatchByValue, "catch-by-value"},
                              {FactKind::EmptyCatch, "empty-catch"},
                              {FactKind::Goto, "goto"},
                              {FactKind::CArray, "c-array"},
                              {FactKind::ExpensiveParam, "expensive-param"},
                              {FactKind::RangeCopy, "range-copy"},
                              {FactKind::ConstructInLoop, "construct-in-loop"},
                              {FactKind::CostlyLoopCondition, "costly-loop-condition"},
                              {FactKind::DoubleLookup, "double-lookup"},
                              {FactKind::StringAppendInLoop, "string-append-in-loop"},
                              {FactKind::EndlInLoop, "endl-in-loop"},
                              {FactKind::ColumnMajorAccess, "column-major-access"},
                              {FactKind::TaintedSink, "tainted-sink"},
                              {FactKind::UnboundedScanf, "unbounded-scanf"},
                              {FactKind::NullMacro, "null-macro"},
                              {FactKind::Typedef, "typedef"},
                              {FactKind::UsingNamespaceInHeader, "using-namespace-in-header"},
                              {FactKind::MissingReserve, "missing-reserve"},
                              {FactKind::ThrowingMove, "throwing-move"},
                              {FactKind::UseAfterMove, "use-after-move"},
                              {FactKind::UnsafeHtml, "unsafe-html"},
                              {FactKind::DynamicCode, "dynamic-code"},
                              {FactKind::ConcatenatedQuery, "concatenated-query"},
                              {FactKind::ShellCommand, "shell-command"},
                              {FactKind::HookOrder, "hook-order"},
                              {FactKind::EffectDependencies, "effect-dependencies"},
                              {FactKind::AsyncEffect, "async-effect"},
                              {FactKind::MissingKey, "missing-key"},
                              {FactKind::IndexKey, "index-key"},
                              {FactKind::NestedComponent, "nested-component"},
                              {FactKind::StaleResponse, "stale-response"},
                              {FactKind::OpenRoute, "open-route"},
                              {FactKind::UnlimitedRoute, "unlimited-route"},
                              {FactKind::UnvalidatedRoute, "unvalidated-route"},
                              {FactKind::SharedLoginLimit, "shared-login-limit"},
                              {FactKind::UncleanedSubscription, "uncleaned-subscription"},
                              {FactKind::SwallowedError, "swallowed-error"},
                              {FactKind::StateMutation, "state-mutation"},
                              {FactKind::SequentialAwait, "sequential-await"},
                              {FactKind::UnknownRoute, "unknown-route"},
                              {FactKind::WrongMethod, "wrong-method"},
                              {FactKind::BodyMismatch, "body-mismatch"},
                                 {FactKind::RawElement, "raw-element"},
                                 {FactKind::StyleVariant, "style-variant"},
                                 {FactKind::ComponentShape, "component-shape"},
                                 {FactKind::JsxBlock, "jsx-block"}})

NLOHMANN_JSON_SERIALIZE_ENUM(ThreadContext, {{ThreadContext::None, "none"},
                                             {ThreadContext::Overlap, "overlap"},
                                             {ThreadContext::Single, "single"},
                                             {ThreadContext::Repeated, "repeated"}})
NLOHMANN_JSON_SERIALIZE_ENUM(ValueOrigin::Kind, {{ValueOrigin::Kind::External, "external"},
                                                 {ValueOrigin::Kind::Launch, "launch"},
                                                 {ValueOrigin::Kind::Secret, "secret"},
                                                 {ValueOrigin::Kind::Parameter, "parameter"},
                                                 {ValueOrigin::Kind::Result, "result"},
                                                 {ValueOrigin::Kind::Output, "output"}})

NLOHMANN_JSON_SERIALIZE_ENUM(FlowSink::Kind, {{FlowSink::Kind::Value, "value"},
                                              {FlowSink::Kind::Query, "query"},
                                              {FlowSink::Kind::Path, "path"},
                                              {FlowSink::Kind::Log, "log"}})

#define DE_JSON NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT
DE_JSON(Location, file, line, column)
DE_JSON(Issue, ruleId, severity, category, location, message, suggestion, symbolId, references,
        known)
DE_JSON(Fact, kind, location, detail, loopDepth)
DE_JSON(Call, calleeId, calleeName, location, loopDepth, external, onSelf, discarded, thread, held)
DE_JSON(GlobalUse, globalId, location, write)
DE_JSON(FieldWrite, fieldId, location)
DE_JSON(Parameter, name, type)
DE_JSON(Metrics, lines, cyclomatic, cognitive, maxNesting, largestBlockStart, largestBlockEnd)
DE_JSON(ValueOrigin, kind, call, index, name)
DE_JSON(FlowCall, calleeId, location, arguments)
DE_JSON(FlowSink, kind, location, detail, origins)
DE_JSON(DataFlow, calls, sinks, result, outputs)
DE_JSON(LockUse, mutexId, name, location, held, recursive, unreleased)
DE_JSON(SharedAccess, variableId, name, location, write, thread, held)
DE_JSON(ThreadStart, functionId, location, repeated)
DE_JSON(Concurrency, locks, accesses, threads)
DE_JSON(FunctionInfo, id, name, qualifiedName, signature, classId, location, endLine, startOffset,
        endOffset, isDefinition, isTemplate, isVirtual, isStatic, isConstructor, isDestructor,
        isReachableFromOutside, parameters, metrics, calls, globals, fieldsUsed, fieldsRead,
        fieldWrites, references, flow, concurrency, facts)
DE_JSON(BaseClass, id, name, isVirtual)
DE_JSON(Field, id, name, type, classId, location, isRawPointer, isPrivate, isPlainValue)
DE_JSON(ClassInfo, id, name, qualifiedName, kind, location, endLine, isTemplate, isAbstract,
        hasVirtualMethods, hasDestructor, hasVirtualDestructor, hasNonPublicDestructor,
        hasCopyConstructor, hasCopyAssignment, hasDefaultedComparison, size, packedSize, bases,
        fields, methodIds)
DE_JSON(GlobalInfo, id, name, qualifiedName, type, location, isConst, isStatic)
DE_JSON(Include, spelling, target, line, resolved, system, used, typeOnly)
DE_JSON(FileInfo, path, isHeader, hasIncludeGuard, lines, codeLines, commentLines, includes, facts,
        references)
DE_JSON(CompilerDiagnostic, flag, location, message, isError)
DE_JSON(Commit, hash, date, author, subject, files)
DE_JSON(HeaderCost, name, inProject, units, totalMs, selfMs)
DE_JSON(LayerRule, from, forbid, reason)
DE_JSON(StackFrame, function, functionId, module, file, line)
DE_JSON(ProfiledFunction, name, functionId, file, line, endLine, selfMs, totalMs, waitMs,
        allocations, allocatedBytes)
DE_JSON(ProfileEdge, from, to, ms)
DE_JSON(ProfileLine, file, line, selfMs, totalMs)
DE_JSON(AllocationSite, stack, count, bytes, liveCount, liveBytes)
DE_JSON(ThreadProfile, id, name, startMs, endMs, cpuMs, waitMs, activity)
DE_JSON(Crash, kind, detail, threadId, stack)
DE_JSON(Profile, program, arguments, exitCode, stopped, durationMs, cpuMs, samples, allocations,
        allocatedBytes, peakBytes, functions, edges, lines, allocationSites, threads, crashes,
        notes)
DE_JSON(SanitizerStack, title, frames)
DE_JSON(SanitizerFinding, tool, kind, message, detail, count, stacks)
DE_JSON(SanitizerRun, program, arguments, exitCode, stopped, tools, findings, notes)
DE_JSON(Project, name, root, files, functions, classes, globals, diagnostics, units,
        incompleteUnits, commits, headerCosts, layers, profile, sanitizer, issues, score)
#undef DE_JSON

json projectToJson(const Project& project) {
    json document = project;
    document["schemaVersion"] = kSchemaVersion;
    document["tool"] = {{"name", "dragon-eyes"}, {"version", DRAGON_EYES_VERSION}};
    return document;
}

Project projectFromJson(const json& document) {
    if (document.value("schemaVersion", 0) != kSchemaVersion) {
        throw std::runtime_error("version de format non prise en charge");
    }
    return document.get<Project>();
}

json profileToJson(const Profile& profile) {
    return profile;
}

json sanitizerToJson(const SanitizerRun& run) {
    return run;
}

json headerCostsToJson(const Project& project) {
    return project.headerCosts;
}

json graphToJson(const Graph& graph) {
    json nodes = json::array();
    for (const Node& node : graph.nodes) {
        nodes.push_back({{"id", node.id},
                         {"label", node.label},
                         {"kind", toString(node.kind)},
                         {"file", node.file},
                         {"line", node.line},
                         {"size", node.size},
                         {"complexity", node.complexity},
                         {"errors", node.errors},
                         {"warnings", node.warnings},
                         {"infos", node.infos}});
    }
    json edges = json::array();
    for (const Edge& edge : graph.edges) {
        edges.push_back({{"from", edge.from},
                         {"to", edge.to},
                         {"kind", toString(edge.kind)},
                         {"weight", edge.weight}});
    }
    return {{"nodes", std::move(nodes)}, {"edges", std::move(edges)}};
}

std::filesystem::path cachePath() {
    return std::filesystem::current_path() / ".dragon-eyes" / "last-scan.json";
}

bool saveCache(const Project& project) {
    const auto path = cachePath();
    const std::string text =
        projectToJson(project).dump(-1, ' ', false, json::error_handler_t::replace);
    // Le dossier s'ignore lui-même : inutile de toucher au .gitignore de l'utilisateur.
    return writeFile(path.parent_path() / ".gitignore", "*\n") && writeFile(path, text);
}

std::optional<Project> loadCache() {
    const auto text = readFile(cachePath());
    if (!text) return std::nullopt;
    try {
        return projectFromJson(json::parse(*text));
    } catch (const std::exception&) {
        return std::nullopt;  // Cache corrompu ou ancien : un nouveau scan le remplacera.
    }
}

const char* toString(Severity severity) {
    switch (severity) {
        case Severity::Info: return "info";
        case Severity::Warning: return "warning";
        case Severity::Error: return "error";
    }
    return "";
}

const char* toString(Category category) {
    switch (category) {
        case Category::Security: return "security";
        case Category::Bug: return "bug";
        case Category::Performance: return "performance";
        case Category::Maintainability: return "maintainability";
        case Category::Style: return "style";
    }
    return "";
}

const char* toString(EdgeKind kind) {
    switch (kind) {
        case EdgeKind::Include: return "include";
        case EdgeKind::Call: return "call";
        case EdgeKind::Inherit: return "inherit";
        case EdgeKind::Compose: return "compose";
        case EdgeKind::GlobalUse: return "global";
    }
    return "";
}

const char* toString(NodeKind kind) {
    switch (kind) {
        case NodeKind::File: return "file";
        case NodeKind::Class: return "class";
        case NodeKind::Function: return "function";
        case NodeKind::Global: return "global";
    }
    return "";
}

}  // namespace dragon_eyes
