// SPDX-License-Identifier: MIT
#include "emitter.h"

#include <algorithm>
#include <cstdio>
#include <set>
#include <stdexcept>

#include "body.h"
#include "function_abi.h"

namespace arm_function {
namespace {

std::string symbol_text(const std::string& name) {
    std::string out;
    for (char c : name) out += (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ? c : '_';
    return out;
}
std::string hex8(uint32_t v) {
    char out[16];
    std::snprintf(out, sizeof out, "%08X", unsigned(v));
    return out;
}
std::string word(uint32_t v) { return "0x" + hex8(v) + "u"; }
std::string number(uint64_t v) { return std::to_string(v) + "u"; }

struct Known {
    Callee callee;
    size_t program = 0;
    bool operator<(const Known& o) const { return callee.number < o.callee.number; }
};

}  // namespace

Emission emit_functions(Arch arch, const std::vector<Program>& programs, const std::vector<ProgramMap>& maps,
                        const EmitOptions& options) {
    if (programs.size() != maps.size()) throw std::runtime_error("programs and maps do not match");
    const std::string prefix = symbol_text(options.prefix);
    Emission out;
    out.path_limit = options.longest_path;
    out.bundle = prefix + "_bundle";
    out.stats.resize(programs.size());

    std::map<Entry, std::vector<Known>> starts;
    std::set<std::string> symbols;
    uint32_t count = 0;
    for (size_t p = 0; p < maps.size(); ++p) {
        if (maps[p].name != programs[p].name || maps[p].base != programs[p].base)
            throw std::runtime_error(programs[p].name + ": the map is that of another program");
        for (const Function& f : maps[p].functions) {
            // A given entry where there is no instruction. A call to it is a miss.
            if (f.code.empty()) { ++out.stats[p].without_code; continue; }
            Known k{{count++, prefix + "_" + symbol_text(programs[p].name) + "_" + hex8(f.start & ~1u)}, p};
            if (!symbols.insert(k.callee.symbol).second) throw std::runtime_error(k.callee.symbol + ": two functions with one name");
            starts[f.start].push_back(std::move(k));
        }
    }

    const std::string header = prefix + "_functions.h";
    std::string text, ranges, functions;
    std::set<std::string> declared;
    unsigned in_file = 0;
    auto finish_file = [&] {
        if (text.empty()) return;
        std::string name = std::to_string(out.files.size());
        name = prefix + "_" + std::string(name.size() < 3 ? 3 - name.size() : 0, '0') + name + ".c";
        std::string head = "/* Generated. Do not edit: change the generator. */\n#include \"function_abi.h\"\n\n";
        for (const std::string& s : declared)
            head += "uint32_t FN_ABI " + s + "(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);\n";
        out.files.push_back({name, head + text});
        text.clear();
        declared.clear();
        in_file = 0;
    };

    std::vector<std::pair<EmittedEntry, uint32_t>> entries;
    uint32_t function = 0, range = 0;
    unsigned longest = 0;
    for (size_t p = 0; p < programs.size(); ++p) {
        EmitStats& stats = out.stats[p];
        stats.name = programs[p].name;
        const Bytes bytes{programs[p].base, programs[p].bytes.data(), uint32_t(programs[p].bytes.size())};
        for (const Function& f : maps[p].functions) {
            if (f.code.empty()) continue;
            BodyInput input;
            input.arch = arch;
            input.bytes = bytes;
            input.function = &f;
            input.number = function;
            input.symbol = prefix + "_" + symbol_text(programs[p].name) + "_" + hex8(f.start & ~1u);
            input.cost = options.cost;
            input.longest_path = options.longest_path;
            input.title = programs[p].name + " " + hex8(f.start & ~1u) + (f.start & 1u ? " Thumb" : " ARM");
            for (size_t k; (k = input.title.find("*/")) != std::string::npos;) input.title.erase(k, 2);
            // A function of the same program comes first: when the caller is
            // there, so is it. Its code byte covers the rest.
            input.functions_at = [&](Entry e) {
                std::vector<Callee> found;
                const auto at = starts.find(e);
                if (at == starts.end()) return found;
                for (const Known& k : at->second) if (k.program == p) return std::vector<Callee>{k.callee};
                for (const Known& k : at->second) found.push_back(k.callee);
                return found;
            };
            EmittedBody body = emit_body(input);
            if (in_file && in_file + body.instructions > options.instructions_per_file) finish_file();
            in_file += body.instructions;
            text += "\n" + body.text;
            declared.insert(input.symbol);
            for (const Callee& c : body.callees) declared.insert(c.symbol);

            ++stats.functions;
            stats.instructions += body.instructions;
            stats.polls += body.polls;
            stats.longest_path = std::max(stats.longest_path, body.longest_path);
            longest = std::max(longest, body.longest_path);
            for (const auto& [op, n] : body.lowered) stats.lowered[op] += n;
            for (const auto& [op, n] : body.stepped) stats.stepped[op] += n;
            for (const EmittedEntry& e : body.entries) { ++stats.entries[e.kind]; entries.push_back({e, function}); }
            uint64_t hash = identity_start;
            for (const Range& r : body.identity) {
                for (uint32_t at = r.first; at < r.second; ++at) hash = identity_add(hash, uint8_t(bytes.u8(at)));
                ranges += "    {" + word(r.first) + ", " + word(r.second) + "},\n";
            }
            char hashed[32];
            std::snprintf(hashed, sizeof hashed, "0x%016llXull", static_cast<unsigned long long>(hash));
            functions += "    {" + word(f.start) + ", " + number(p) + ", " + number(body.instructions) + ", " + number(range) + ", " + number(body.identity.size()) + ", " +
                         hashed + ", " + input.symbol + "},\n";
            range += uint32_t(body.identity.size());
            ++function;
        }
        finish_file();
    }
    std::stable_sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.first.pc < b.first.pc; });

    std::string table = "/* Generated. Do not edit: change the generator. */\n#include \"" + header + "\"\n\n";
    for (const std::string& s : symbols)
        table += "uint32_t FN_ABI " + s + "(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);\n";
    table += "\nstatic const FnProgram programs[] = {\n";
    for (const Program& p : programs) {
        std::string name;
        for (char c : p.name) if (c != '"' && c != '\\' && c >= ' ') name += c;
        table += "    {\"" + name + "\", " + word(p.base) + ", " + number(p.bytes.size()) + "},\n";
    }
    table += "};\n\nstatic const FnRange ranges[] = {\n" + ranges + "};\n\nstatic const FnFunction functions[] = {\n" + functions +
             "};\n\nstatic const FnEntry entries[] = {\n";
    for (const auto& [e, n] : entries)
        table += "    {" + word(e.pc) + ", " + number(n) + ", " + number(e.index) + ", " + number(e.kind) + "},\n";
    table += "};\n\nconst FnBundle " + out.bundle + " = {\n    FN_ABI_VERSION, " + (arch == Arch::V4T ? "4u" : "5u") + ", " +
             number(longest) + ", " + number(programs.size()) + ", " + number(function) + ", " + number(entries.size()) + ", " +
             number(range) + ",\n    programs, functions, entries, ranges\n};\n";
    out.files.push_back({prefix + "_table.c", table});
    out.files.push_back({header, "/* Generated. Do not edit: change the generator. */\n#pragma once\n#include \"function_abi.h\"\n\n"
                                 "#ifdef __cplusplus\nextern \"C\" {\n#endif\nextern const FnBundle " + out.bundle +
                                 ";\n#ifdef __cplusplus\n}\n#endif\n"});
    return out;
}

}  // namespace arm_function
