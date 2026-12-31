// SPDX-License-Identifier: MIT
#include <cstdio>
#include <ostream>

#include "discovery.h"

namespace arm_function {

namespace {

std::string hex(uint32_t v) {
    char text[16];
    std::snprintf(text, sizeof text, "\"%08X\"", v);
    return text;
}

std::string item(uint32_t v) { return hex(v); }
std::string item(const Range& r) { return "[" + hex(r.first) + "," + hex(r.second) + "]"; }

std::string item(const Site& s) {
    std::string out = "[" + hex(s.at) + "," + (s.back ? hex(s.back) : "null") + ",[";
    for (size_t k = 0; k < s.targets.size(); ++k) out += (k ? "," : "") + hex(s.targets[k]);
    return out + "]]";
}

template <class List> void field(std::ostream& out, const char* name, const List& list) {
    if (list.empty()) return;
    out << ",\"" << name << "\":[";
    const char* comma = "";
    for (const auto& v : list) { out << comma << item(v); comma = ","; }
    out << "]";
}

std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        if (static_cast<unsigned char>(c) >= 0x20) out += c;
    }
    return out + "\"";
}

}  // namespace

void write_map(std::ostream& out, Arch arch, const std::vector<ProgramMap>& maps) {
    out << "{\"schema\":1,\"arch\":\"" << (arch == Arch::V4T ? "armv4t" : "armv5te") << "\",\"programs\":[";
    const char* between = "\n";
    for (const ProgramMap& map : maps) {
        out << between << "{\"name\":" << quoted(map.name) << ",\"base\":" << hex(map.base) << ",\"size\":" << map.size
            << ",\"tried\":" << map.tried << ",\"refused\":" << map.refused << ",\"withdrawn\":" << map.withdrawn;
        field(out, "conflicts", map.conflicts);
        out << ",\"functions\":[";
        const char* comma = "\n";
        for (const Function& f : map.functions) {
            out << comma << "{\"start\":" << hex(f.start) << ",\"evidence\":\"" << evidence_text(f.evidence) << "\"";
            field(out, "code", f.code);
            field(out, "pairs", f.pairs);
            field(out, "entries", f.entries);
            field(out, "literals", f.literals);
            field(out, "tables", f.tables);
            field(out, "calls", f.calls);
            field(out, "leads", f.leads);
            // A plain return says nothing that its instruction does not.
            std::vector<Site> sites;
            for (const Site& s : f.sites) if (s.back || !s.targets.empty()) sites.push_back(s);
            field(out, "sites", sites);
            field(out, "cuts", f.cuts);
            field(out, "unresolved", f.unresolved);
            field(out, "faults", f.faults);
            if (!f.returns) out << ",\"returns\":false";
            out << "}";
            comma = ",\n";
        }
        out << "]}";
        between = ",\n";
    }
    out << "\n]}\n";
}

}  // namespace arm_function
