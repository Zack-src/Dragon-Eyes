// Correspondance entre les règles intégrées et les référentiels CWE et CERT.
#include <map>

#include "analysis/rules.hpp"

namespace dragon_eyes {

std::vector<std::string> standardsOf(const std::string& ruleId) {
    static const std::map<std::string, std::vector<std::string>> table{
        {"security-dangerous-function", {"CWE-676", "CWE-120", "CWE-78", "CERT STR31-C"}},
        {"security-unvalidated-input", {"CWE-20", "CWE-78", "CWE-129", "CERT STR02-C"}},
        {"security-unvalidated-flow", {"CWE-20", "CWE-78", "CWE-129", "CERT STR02-C"}},
        {"security-unbounded-scanf", {"CWE-120", "CWE-787", "CERT STR31-C"}},
        {"security-format-string", {"CWE-134", "CERT FIO30-C"}},
        {"security-format-nonliteral", {"CWE-134", "CERT FIO30-C"}},
        {"security-pointer-cast", {"CWE-704", "CERT EXP36-C"}},
        {"security-reinterpret-cast", {"CWE-704", "CWE-188", "CERT EXP39-C"}},
        {"security-const-cast", {"CWE-704", "CERT EXP55-CPP"}},
        {"security-dangerous-comparison", {"CWE-195", "CERT INT31-C"}},
        {"security-narrowing", {"CWE-197", "CWE-681", "CERT INT31-C"}},
        {"security-hardcoded-secret", {"CWE-798", "CWE-259", "CERT MSC41-C"}},
        {"security-weak-crypto", {"CWE-327", "CWE-328"}},
        {"security-predictable-random", {"CWE-338", "CERT MSC50-CPP"}},
        {"security-disabled-tls", {"CWE-295", "CWE-326"}},
        {"security-cleartext-url", {"CWE-319"}},
        {"security-sql-injection", {"CWE-89", "CERT STR02-C"}},
        {"security-path-traversal", {"CWE-22", "CERT FIO02-C"}},
        {"security-sensitive-log", {"CWE-532", "CWE-312"}},
        {"security-xss", {"CWE-79"}},
        {"security-dynamic-code", {"CWE-95"}},
        {"security-sql-concat", {"CWE-89"}},
        {"security-shell-command", {"CWE-78"}},
        {"bug-missing-await", {"CWE-252"}},
        {"bug-use-after-move", {"CWE-672", "CERT EXP63-CPP"}},
        {"maint-unused-field", {"CWE-563", "CERT MSC13-C"}},
        {"bug-ignored-result", {"CWE-252", "CERT ERR33-C"}},
        {"bug-memory-leak", {"CWE-401", "CERT MEM31-C"}},
        {"bug-runtime-leak", {"CWE-401", "CERT MEM31-C"}},
        {"bug-runtime-memory", {"CWE-119", "CWE-416", "CERT MEM30-C"}},
        {"bug-runtime-race", {"CWE-362", "CERT CON43-C"}},
        {"bug-runtime-undefined", {"CWE-758", "CWE-190", "CERT INT32-C"}},
        {"bug-resource-misuse", {"CWE-401", "CWE-415", "CWE-416", "CERT MEM51-CPP"}},
        {"bug-uninitialized-variable", {"CWE-457", "CERT EXP53-CPP"}},
        {"bug-null-dereference", {"CWE-476", "CERT EXP34-C"}},
        {"bug-virtual-destructor", {"CWE-1079", "CERT OOP52-CPP"}},
        {"bug-rule-of-five", {"CWE-415", "CWE-1098"}},
        {"bug-catch-by-value", {"CERT ERR61-CPP"}},
        {"security-route-auth", {"CWE-306", "CWE-862"}},
        {"security-route-limit", {"CWE-307"}},
        {"security-route-input", {"CWE-20"}},
        {"security-login-account", {"CWE-307"}},
        {"security-reset-token", {"CWE-640", "CWE-613"}},
        {"bug-case-code", {"CWE-178"}},
        {"bug-unguarded-field", {"CWE-284"}},
        {"bug-case-unique", {"CWE-178"}},
        {"bug-check-then-insert", {"CWE-367"}},
        {"bug-empty-catch", {"CWE-1069", "CWE-390"}},
        {"bug-float-equality", {"CWE-1077"}},
        {"bug-logic", {"CWE-670"}},
        {"bug-data-race", {"CWE-362", "CWE-366", "CERT CON43-C"}},
        {"bug-missing-lock", {"CWE-820", "CERT CON43-C"}},
        {"bug-deadlock", {"CWE-833", "CERT CON53-CPP"}},
        {"bug-unreleased-lock", {"CWE-667", "CWE-772", "CERT CON51-CPP"}},
        {"maint-dead-code", {"CWE-561", "CERT MSC07-C"}},
        {"maint-unused", {"CWE-563", "CERT MSC13-C"}},
        {"maint-duplicate-code", {"CWE-1041"}},
        {"maint-complexity", {"CWE-1121"}},
        {"maint-deep-nesting", {"CWE-1124"}},
        {"maint-too-many-params", {"CWE-1064"}},
        {"maint-include-cycle", {"CWE-1047"}},
        {"maint-mutable-global", {"CWE-1108"}},
        {"maint-multiple-inheritance", {"CWE-1055"}},
        {"maint-include-guard", {"CERT PRE06-C"}},
    };
    const auto entry = table.find(ruleId);
    return entry == table.end() ? std::vector<std::string>{} : entry->second;
}

}  // namespace dragon_eyes
