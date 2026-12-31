// SPDX-License-Identifier: MIT
#include "programs.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>

namespace arm_function {
namespace {

constexpr char magic[] = "arm-function-programs 2\n";

void put(std::ostream& out, uint32_t v) {
    const char bytes[4] = {char(v), char(v >> 8), char(v >> 16), char(v >> 24)};
    out.write(bytes, 4);
}
uint32_t get(std::istream& in) {
    unsigned char b[4];
    if (!in.read(reinterpret_cast<char*>(b), 4)) throw std::runtime_error("the program file ends early");
    return b[0] | uint32_t(b[1]) << 8 | uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24;
}
std::vector<uint32_t> get_words(std::istream& in, uint32_t count) {
    if (count > 0x1000000u) throw std::runtime_error("the program file is damaged");
    std::vector<uint32_t> out(count);
    for (uint32_t& v : out) v = get(in);
    return out;
}
std::string get_bytes(std::istream& in, uint32_t size) {
    if (size > 0x10000000u) throw std::runtime_error("the program file is damaged");
    std::string out(size, '\0');
    if (size && !in.read(out.data(), size)) throw std::runtime_error("the program file ends early");
    return out;
}

}  // namespace

void write_programs(const std::string& path, Arch arch, const std::vector<Program>& programs) {
    std::ofstream out(path, std::ios::binary);
    out << magic;
    put(out, arch == Arch::V4T ? 4 : 5);
    put(out, uint32_t(programs.size()));
    for (const Program& p : programs) {
        put(out, uint32_t(p.name.size()));
        out << p.name;
        put(out, p.base);
        put(out, uint32_t(p.bytes.size()));
        out.write(reinterpret_cast<const char*>(p.bytes.data()), std::streamsize(p.bytes.size()));
        put(out, uint32_t(p.roots.size()));
        for (Entry e : p.roots) put(out, e);
        put(out, uint32_t(p.elsewhere.size() * 2));
        for (const Range& r : p.elsewhere) { put(out, r.first); put(out, r.second); }
    }
    out.close();
    if (!out) throw std::runtime_error("cannot write " + path);
}

ProgramFile read_programs(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in || get_bytes(in, sizeof magic - 1) != magic) throw std::runtime_error(path + ": not a program file");
    ProgramFile file;
    file.arch = get(in) == 4 ? Arch::V4T : Arch::V5TE;
    for (uint32_t n = get(in); n--;) {
        Program p;
        p.name = get_bytes(in, get(in));
        p.base = get(in);
        const std::string bytes = get_bytes(in, get(in));
        p.bytes.assign(bytes.begin(), bytes.end());
        p.roots = get_words(in, get(in));
        const std::vector<uint32_t> ends = get_words(in, get(in));
        for (size_t k = 0; k + 1 < ends.size(); k += 2) p.elsewhere.push_back({ends[k], ends[k + 1]});
        file.programs.push_back(std::move(p));
    }
    return file;
}

void write_emission(const std::string& directory, const std::string& prefix, Arch arch, const std::vector<Program>& programs,
                    const Emission& emission) {
    const std::filesystem::path to(directory);
    std::filesystem::create_directories(to);
    auto write = [&](const std::string& name, const std::string& text) {
        // One that would not change keeps its time, so nothing compiles it again.
        if (std::ifstream old(to / name, std::ios::binary); old) {
            std::string before{std::istreambuf_iterator<char>(old), {}};
            if (before == text) return;
        }
        std::ofstream out(to / name, std::ios::binary);
        out << text;
        out.close();
        if (!out) throw std::runtime_error("cannot write " + (to / name).string());
    };
    for (const EmittedFile& f : emission.files) write(f.name, f.text);
    write_programs((to / (prefix + ".programs")).string(), arch, programs);

    std::string json = "{\"bundle\":\"" + emission.bundle + "\",\n\"sources\":[";
    const char* comma = "";
    for (const EmittedFile& f : emission.files)
        if (f.name.ends_with(".c")) { json += comma + ("\"" + f.name) + "\""; comma = ","; }
    json += "],\n\"path_limit\":" + std::to_string(emission.path_limit) + ",\n\"programs\":[";
    comma = "";
    for (const EmitStats& s : emission.stats) {
        std::string name;
        for (char c : s.name) if (c != '"' && c != '\\' && c >= ' ') name += c;
        json += comma + ("\n{\"name\":\"" + name) + "\"";
        auto field = [&](const char* key, uint64_t v) { json += ",\"" + std::string(key) + "\":" + std::to_string(v); };
        field("functions", s.functions);
        field("instructions", s.instructions);
        field("polls", s.polls);
        field("longest_path", s.longest_path);
        field("without_code", s.without_code);
        const char* kinds[] = {"start", "back", "loop", "poll", "resume"};
        json += ",\"entries\":{";
        for (int k = 0; k < 5; ++k) json += (k ? ",\"" : "\"") + std::string(kinds[k]) + "\":" + std::to_string(s.entries[k]);
        json += "}";
        for (const auto& [key, list] : {std::pair{"lowered", &s.lowered}, std::pair{"stepped", &s.stepped}}) {
            json += ",\"" + std::string(key) + "\":{";
            const char* between = "";
            for (const auto& [op, n] : *list) { json += between + ("\"" + op) + "\":" + std::to_string(n); between = ","; }
            json += "}";
        }
        json += "}";
        comma = ",";
    }
    write(prefix + ".json", json + "]}\n");
}

}  // namespace arm_function
