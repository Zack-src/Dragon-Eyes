#include "report/sanitizer_report.hpp"

namespace dragon_eyes {

namespace {

void writeStack(const SanitizerStack& stack, std::ostream& out) {
    if (!stack.title.empty()) out << "  " << stack.title << " :\n";
    for (const StackFrame& frame : stack.frames) {
        out << (frame.functionId.empty() ? "    " : "  > ")
            << (frame.function.empty() ? "?" : frame.function);
        if (!frame.file.empty()) {
            out << "  " << frame.file << ':' << frame.line;
        } else if (!frame.module.empty()) {
            out << "  " << frame.module;
        }
        out << '\n';
    }
}

}  // namespace

void writeSanitizer(const SanitizerRun& run, std::ostream& out, bool colors) {
    for (const SanitizerFinding& finding : run.findings) {
        out << (colors ? "\x1b[1m" : "") << "Erreur : " << finding.message
            << (colors ? "\x1b[0m" : "");
        if (!finding.detail.empty()) out << " (" << finding.detail << ')';
        out << "  [" << finding.tool << " : " << finding.kind << ']';
        if (finding.count > 1) out << ", " << finding.count << " fois";
        out << '\n';
        for (const SanitizerStack& stack : finding.stacks) writeStack(stack, out);
        out << '\n';
    }
    for (const auto& note : run.notes) out << "Note : " << note << '\n';
    for (const auto& tool : run.tools) out << tool << ", ";
    out << run.findings.size() << " erreur(s) à l'exécution, code de sortie " << run.exitCode
        << (run.stopped ? " (arrêté par --duration)" : "") << '\n';
}

}  // namespace dragon_eyes
