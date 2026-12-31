// SPDX-License-Identifier: MIT
// Emits functions for random programs, or again for the programs of an emission,
// with one of the costs that the harness knows.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "cost_policies.h"
#include "emitter.h"
#include "programs.h"
#include "random_program.h"

int main(int argc, char** argv) {
    using namespace arm_function;
    std::vector<std::string> plain;
    std::string cost = "one", again;
    EmitOptions options;
    bool good = true;
    for (int k = 1; k < argc; ++k) {
        const std::string a = argv[k];
        if (a == "--cost" && k + 1 < argc) cost = argv[++k];
        else if (a == "--again" && k + 1 < argc) again = argv[++k];
        else if (a == "--longest-path" && k + 1 < argc) options.longest_path = unsigned(std::strtoul(argv[++k], nullptr, 0));
        else if (a.starts_with("--")) good = false;
        else plain.push_back(a);
    }
    if (!good || plain.size() != (again.empty() ? 5u : 2u) || !options.longest_path) {
        std::fprintf(stderr, "usage: %s armv4t|armv5te SEED FUNCTIONS PREFIX DIRECTORY [--cost NAME] [--longest-path N]\n"
                             "       %s --again PROGRAMS PREFIX DIRECTORY [--cost NAME] [--longest-path N]\n", argv[0], argv[0]);
        return 2;
    }
    try {
        ProgramFile from;
        if (!again.empty()) from = read_programs(again);
        else {
            from.arch = plain[0] == "armv4t" ? Arch::V4T : Arch::V5TE;
            from.programs = random_programs(from.arch, std::strtoull(plain[1].c_str(), nullptr, 0),
                                            unsigned(std::strtoul(plain[2].c_str(), nullptr, 0)));
        }
        const std::string directory = plain.back();
        const auto maps = discover(from.arch, from.programs);
        options.prefix = plain[plain.size() - 2];
        options.cost = named_cost(cost).policy;
        const Emission emission = emit_functions(from.arch, from.programs, maps, options);
        std::string all = "/* Generated. */\n";
        for (const EmittedFile& f : emission.files) if (f.name.ends_with(".c")) all += "#include \"" + f.name + "\"\n";
        write_emission(directory, options.prefix, from.arch, from.programs, emission);
        if (again.empty()) std::ofstream(std::filesystem::path(directory) / (options.prefix + "_all.c"), std::ios::binary) << all;
        for (const EmitStats& s : emission.stats) {
            unsigned stepped = 0;
            for (const auto& [op, n] : s.stepped) stepped += n;
            std::printf("%s: %u functions, %u instructions, %u of them single steps, longest path %u\n", s.name.c_str(), s.functions,
                        s.instructions, stepped, s.longest_path);
        }
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
