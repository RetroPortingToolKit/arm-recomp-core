// SPDX-License-Identifier: MIT
// Puts one broken function at a time in the place of the good one, and asks the
// harness about that function alone. Its callers and callees are the good ones.
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <stdexcept>
#include <vector>

#include "harness.h"
#include "programs.h"

struct Spoiled { const char* what; uint32_t start; const char* program; FnBody body; };
extern "C" const FnBundle FN_BUNDLE;
extern "C" const Spoiled spoiled[];
extern "C" const uint32_t spoiled_count;
extern "C" int spoiled_reached;     // did the broken line run?
int spoiled_reached = 0;

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    try {
        const auto file = arm_function::read_programs(argv[1]);
        std::vector<FnFunction> functions(FN_BUNDLE.function, FN_BUNDLE.function + FN_BUNDLE.functions);
        FnBundle bundle = FN_BUNDLE;
        bundle.function = functions.data();
        arm_function::HarnessOptions options;
        options.cost = arm_function::named_cost(argv[3]);
        options.trials = unsigned(std::strtoul(argv[2], nullptr, 0));
        uint32_t found = 0;
        for (uint32_t k = 0; k < spoiled_count; ++k) {
            uint32_t n = 0;
            while (n < bundle.functions && (functions[n].start != spoiled[k].start ||
                                            file.programs[functions[n].program].name != spoiled[k].program)) ++n;
            if (n == bundle.functions) throw std::runtime_error("no such function");
            functions[n].body = spoiled[k].body;
            options.functions = {n};
            spoiled_reached = 0;
            const bool seen = !arm_function::run_harness(file.arch, bundle, file.programs, options).failures.empty();
            functions[n].body = FN_BUNDLE.function[n].body;
            found += seen;
            std::printf("%s\t%s\n", seen ? "found" : spoiled_reached ? "missed" : "not reached", spoiled[k].what);
        }
        std::printf("%u of %u\n", unsigned(found), unsigned(spoiled_count));
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 2;
    }
}
