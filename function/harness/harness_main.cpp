// SPDX-License-Identifier: MIT
// Runs the harness over one bundle. Linked with the generated files; the name of
// the bundle is given at build time.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>

#include "harness.h"
#include "programs.h"

#ifndef FN_BUNDLE
#define FN_BUNDLE fn_bundle
#endif
extern "C" const FnBundle FN_BUNDLE;

int main(int argc, char** argv) {
    arm_function::HarnessOptions options;
#if !defined(FN_CONSUMER_HEADER)
    options.stores_logged = false;
#endif
    const char *programs = nullptr, *out = nullptr, *cost = "one";
    for (int k = 1; k < argc; ++k) {
        const auto number = [&] { return k + 1 < argc ? std::strtoull(argv[++k], nullptr, 0) : 0ull; };
        if (!std::strcmp(argv[k], "--seed")) options.seed = number();
        else if (!std::strcmp(argv[k], "--trials")) options.trials = unsigned(number());
        else if (!std::strcmp(argv[k], "--instructions")) options.instructions = unsigned(number());
        else if (!std::strcmp(argv[k], "--threads")) options.threads = unsigned(number());
        else if (!std::strcmp(argv[k], "--failures")) options.failures = unsigned(number());
        else if (!std::strcmp(argv[k], "--entry")) options.only = uint32_t(number());
        else if (!std::strcmp(argv[k], "--trial")) options.only_trial = unsigned(number());
        else if (!std::strcmp(argv[k], "--cost") && k + 1 < argc) cost = argv[++k];
        else if (!std::strcmp(argv[k], "--count") && k + 1 < argc) {
            std::ifstream list(argv[++k]);
            std::string line;
            while (std::getline(list, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                const size_t space = line.find(' ');
                if (space != std::string::npos)
                    options.count.push_back({line.substr(space + 1), uint32_t(std::stoul(line.substr(0, space), nullptr, 16))});
            }
            if (options.count.empty()) { std::fprintf(stderr, "%s: no functions to count\n", argv[k]); return 2; }
        }
        else if (!std::strcmp(argv[k], "--out") && k + 1 < argc) out = argv[++k];
        else if (argv[k][0] != '-' && !programs) programs = argv[k];
        else programs = nullptr, k = argc;
    }
    if (!programs) {
        std::fprintf(stderr, "usage: %s PROGRAMS [--cost one|two|uneven] [--seed N] [--trials N] [--instructions N] [--threads N] [--failures N] [--out REPORT]\n"
                             "       %s PROGRAMS --count LIST [--seed N] [--trials N] [--instructions N] --out REPORT    (LIST: ADDRESS PROGRAM)\n"
                             "       %s PROGRAMS [--seed N] [--instructions N] --entry ADDRESS --trial N    (with a trace)\n", argv[0], argv[0], argv[0]);
        return 2;
    }
    try {
        options.cost = arm_function::named_cost(cost);
        const auto file = arm_function::read_programs(programs);
        const auto report = arm_function::run_harness(file.arch, FN_BUNDLE, file.programs, options);
        if (out) {
            std::ofstream to(out, std::ios::binary);
            write_report(to, report);
        }
        for (const auto& p : report.programs)
            std::printf("%s: %llu functions, %llu entries, %llu trials, %llu instructions compared, %.1f%% native, %.2f%% of the code reached\n",
                        p.name.c_str(), (unsigned long long)p.functions, (unsigned long long)p.entries, (unsigned long long)p.trials,
                        (unsigned long long)p.compared, p.compared ? 100.0 * double(p.native) / double(p.compared) : 0.0,
                        p.instructions ? 100.0 * double(p.covered) / double(p.instructions) : 0.0);
        for (const std::string& f : report.failures) std::printf("FAILED %s\n", f.c_str());
        return report.failures.empty() ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 2;
    }
}
