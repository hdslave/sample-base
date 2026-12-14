// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "drivers/platform.h"
#include <cstdlib>
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <sys/statvfs.h>

namespace {
std::string read_text(const std::filesystem::path& path, unsigned limit = 4096) {
    std::ifstream file(path, std::ios::binary);
    std::string value;
    char byte;
    while (value.size() < limit && file.get(byte)) value += byte;
    while (!value.empty() && (value.back() == '\n' || value.back() == '\0')) value.pop_back();
    return value;
}
std::vector<std::filesystem::path> entries(const std::filesystem::path& root) {
    std::vector<std::filesystem::path> result;
    std::error_code error;
    for (std::filesystem::directory_iterator it(root, error), end; !error && it != end && result.size() < 64; it.increment(error)) result.push_back(it->path());
    std::sort(result.begin(), result.end());
    return result;
}
// A whole decimal number from a sysfs file, or `missing` without one.
long read_number(const std::filesystem::path& path, long missing = -1) {
    auto text = read_text(path, 64);
    try {
        size_t end = 0;
        long value = std::stol(text, &end);
        return end == text.size() ? value : missing;
    } catch (...) { return missing; }
}
bool write_text(const std::filesystem::path& path, const std::string& value) {
    std::ofstream output(path); output << value << '\n'; output.close(); return bool(output);
}
std::string unescape_mount(const std::string& text) {
    std::string out;
    for (unsigned i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 3 < text.size() &&
            text[i+1] >= '0' && text[i+1] <= '7' && text[i+2] >= '0' && text[i+2] <= '7' && text[i+3] >= '0' && text[i+3] <= '7') {
            out += char((text[i+1]-'0')*64 + (text[i+2]-'0')*8 + text[i+3]-'0'); i += 3;
        } else out += text[i];
    }
    return out;
}
}
std::string json_string(const std::string& value) {
    std::ostringstream out; out << '"';
    for (unsigned char byte : value) {
        if (byte == '"' || byte == '\\') out << '\\' << char(byte);
        else if (byte < 32) out << "\\u" << std::hex << std::setfill('0') << std::setw(4) << unsigned(byte);
        else out << char(byte);
    }
    return out.str() + '"';
}
std::vector<StorageMount> parse_mountinfo(const std::string& text) {
    std::vector<StorageMount> result;
    std::istringstream input(text); std::string line;
    while (std::getline(input, line) && result.size() < 128) {
        std::istringstream fields(line);
        std::string id, parent, device, root, path, options, word, type, source, super_options;
        if (!(fields >> id >> parent >> device >> root >> path >> options)) continue;
        while (fields >> word && word != "-") {}
        if (word != "-" || !(fields >> type >> source >> super_options) || source.rfind("/dev/", 0) != 0) continue;
        std::string combined = "," + options + "," + super_options + ",";
        result.push_back({unescape_mount(source), unescape_mount(path), type, combined.find(",ro,") != std::string::npos});
    }
    return result;
}
std::vector<CpuTimes> parse_proc_stat(const std::string& text) {
    std::vector<CpuTimes> result;
    std::istringstream input(text); std::string line;
    while (std::getline(input, line) && result.size() < 65) {
        std::istringstream fields(line); std::string name;
        fields >> name;
        if (name.rfind("cpu", 0) != 0) continue;
        // user nice system idle iowait irq softirq steal; guest and guest_nice are inside user and nice.
        uint64_t value[8] {};
        unsigned count = 0;
        while (count < 8 && fields >> value[count]) ++count;
        if (count < 4) continue;
        uint64_t idle = value[3] + value[4];
        uint64_t busy = value[0] + value[1] + value[2] + value[5] + value[6] + value[7];
        result.push_back({busy, busy + idle});
    }
    return result;
}
double cpu_load(const CpuTimes& before, const CpuTimes& after) {
    if (after.total <= before.total || after.busy < before.busy) return 0;
    return std::min(1.0, double(after.busy - before.busy) / double(after.total - before.total));
}
MemoryReading parse_meminfo(const std::string& text) {
    MemoryReading result;
    uint64_t free_kb = 0;
    bool available = false;
    std::istringstream input(text); std::string line;
    while (std::getline(input, line)) {
        std::istringstream fields(line); std::string name; uint64_t value = 0;
        if (!(fields >> name >> value)) continue;
        if (name == "MemTotal:") result.total_kb = value;
        else if (name == "MemFree:") free_kb = value;
        else if (name == "MemAvailable:") { result.available_kb = value; available = true; }
    }
    if (!available) result.available_kb = free_kb;
    return result;
}
Platform::~Platform() {
    if (!changed_backlight.empty()) {
        write_text(changed_backlight / "brightness", saved_brightness);
        std::error_code error;
        std::filesystem::remove(run / "sample-base-backlight", error);
    }
    restore_cpu_limits();
}
namespace {
std::vector<std::filesystem::path> cpu_policies(const std::filesystem::path& sys) {
    std::vector<std::filesystem::path> result;
    for (const auto& path : entries(sys / "devices/system/cpu/cpufreq"))
        if (path.filename().string().rfind("policy", 0) == 0) result.push_back(path);
    return result;
}
// A policy's speeds, slowest first; without the list (a driver that gives none), its slowest and fastest.
std::vector<long> cpu_steps(const std::filesystem::path& policy) {
    std::vector<long> steps;
    std::istringstream list(read_text(policy / "scaling_available_frequencies"));
    for (long khz = 0; list >> khz;) if (khz > 0) steps.push_back(khz);
    if (steps.empty())
        for (const char* name : {"cpuinfo_min_freq", "cpuinfo_max_freq"})
            if (long khz = read_number(policy / name); khz > 0) steps.push_back(khz);
    std::sort(steps.begin(), steps.end());
    steps.erase(std::unique(steps.begin(), steps.end()), steps.end());
    return steps;
}
}
CpuSpeedReading Platform::cpu_speed() const {
    for (const auto& policy : cpu_policies(sys))
        return {read_number(policy / "scaling_max_freq"), read_number(policy / "cpuinfo_max_freq"), read_number(policy / "scaling_cur_freq"),
                read_text(policy / "scaling_governor", 64), cpu_steps(policy)};
    return {};
}
bool Platform::cpu_limit(long khz) {
    bool found = false, done = true;
    for (const auto& policy : cpu_policies(sys)) {
        const auto steps = cpu_steps(policy);
        const std::string before = read_text(policy / "scaling_max_freq", 64);
        if (steps.empty() || before.empty()) continue;
        found = true;
        long wanted = steps.back(); // no limit: the top speed
        if (khz > 0) {
            wanted = steps.front(); // never under the slowest
            for (long step : steps) if (step <= khz) wanted = step;
        }
        if (before == std::to_string(wanted)) continue;
        bool saved = std::any_of(saved_cpu_limits.begin(), saved_cpu_limits.end(), [&](const auto& kept) { return kept.first == policy; });
        if (!saved) {
            saved_cpu_limits.emplace_back(policy, before);
            // For install/restore-stock.sh, should this process end without its destructor: a line a policy.
            std::ofstream note(run / "sample-base-cpu-limit", std::ios::app);
            note << policy.string() << ' ' << before << '\n';
        }
        if (!write_text(policy / "scaling_max_freq", std::to_string(wanted))) done = false;
    }
    return found && done;
}
void Platform::restore_cpu_limits() {
    if (saved_cpu_limits.empty()) return;
    for (const auto& [policy, limit] : saved_cpu_limits) write_text(policy / "scaling_max_freq", limit);
    saved_cpu_limits.clear();
    std::error_code error;
    std::filesystem::remove(run / "sample-base-cpu-limit", error);
}
void Platform::recover() {
    if (!saved_cpu_limits.empty() || !changed_backlight.empty()) return; // the notes are this one's own
    struct Kept { const char* note; const char* attribute; std::filesystem::path under; };
    for (const Kept& kept : {Kept {"sample-base-cpu-limit", "scaling_max_freq", sys / "devices/system/cpu/cpufreq"},
                             Kept {"sample-base-backlight", "brightness", sys / "class/backlight"}}) {
        std::ifstream note(run / kept.note);
        if (!note) continue;
        std::string device, value;
        while (note >> device >> value) {
            // Read as data, though the file is this runtime's: only a device of the note's kind that has the
            // attribute, and only a whole number.
            const std::filesystem::path path(device);
            std::error_code error;
            if (path.parent_path() != kept.under || value.find_first_not_of("0123456789") != std::string::npos) continue;
            if (std::filesystem::exists(path / kept.attribute, error)) write_text(path / kept.attribute, value);
        }
        note.close();
        std::error_code error;
        std::filesystem::remove(run / kept.note, error);
    }
}
bool Platform::brightness(unsigned value) {
    for (const auto& path : entries(sys / "class/backlight")) {
        std::string maximum = read_text(path / "max_brightness"), current = read_text(path / "brightness");
        try {
            size_t end = 0;
            unsigned long max = std::stoul(maximum, &end);
            if (end != maximum.size() || value > max || current.empty()) continue;
        } catch (...) { continue; }
        if (!changed_backlight.empty() && changed_backlight != path) return false;
        if (changed_backlight.empty()) {
            changed_backlight = path; saved_brightness = current;
            // For install/restore-stock.sh, should this process end without its destructor (an app that dims an idle screen).
            std::ofstream note(run / "sample-base-backlight", std::ios::trunc);
            note << path.string() << ' ' << current << '\n';
        }
        return write_text(path / "brightness", std::to_string(value));
    }
    return false;
}
std::string Platform::json() const {
    std::ostringstream out;
    out << "{\"model\":" << json_string(read_text(sys / "firmware/devicetree/base/model")) << ",\"power\":[";
    bool first = true;
    for (const auto& path : entries(sys / "class/power_supply")) {
        if (!first) out << ',';
        first = false;
        out << "{\"name\":" << json_string(path.filename().string());
        for (const auto* key : {"type", "online", "status", "capacity", "voltage_now", "current_now", "temp"}) {
            auto value = read_text(path / key);
            if (!value.empty()) out << ',' << json_string(key) << ':' << json_string(value);
        }
        out << '}';
    }
    out << "],\"backlight\":["; first = true;
    for (const auto& path : entries(sys / "class/backlight")) {
        if (!first) out << ',';
        first = false;
        out << "{\"name\":" << json_string(path.filename().string()) << ",\"brightness\":" << json_string(read_text(path / "brightness"))
            << ",\"maximum\":" << json_string(read_text(path / "max_brightness")) << '}';
    }
    out << "],\"usb\":["; first = true;
    for (const auto& path : entries(sys / "class/udc")) {
        if (!first) out << ',';
        first = false;
        out << "{\"controller\":" << json_string(path.filename().string()) << ",\"state\":" << json_string(read_text(path / "state")) << '}';
    }
    out << "],\"storage\":["; first = true;
    for (const auto& mount : parse_mountinfo(read_text(proc / "self/mountinfo", 262144))) {
        if (!first) out << ',';
        first = false;
        out << "{\"device\":" << json_string(mount.device) << ",\"path\":" << json_string(mount.path)
            << ",\"type\":" << json_string(mount.type) << ",\"read_only\":" << (mount.read_only ? "true" : "false");
        struct statvfs stat {};
        if (statvfs(mount.path.c_str(), &stat) == 0)
            out << ",\"free_bytes\":" << uint64_t(stat.f_bavail) * stat.f_frsize;
        out << '}';
    }
    out << "],\"thermal\":["; first = true;
    for (const auto& path : entries(sys / "class/thermal")) {
        if (path.filename().string().rfind("thermal_zone", 0) != 0) continue;
        if (!first) out << ',';
        first = false;
        out << "{\"type\":" << json_string(read_text(path / "type")) << ",\"millidegrees\":" << json_string(read_text(path / "temp")) << '}';
    }
    out << "],\"network\":["; first = true;
    for (const auto& path : entries(sys / "class/net")) {
        if (!first) out << ',';
        first = false;
        out << "{\"name\":" << json_string(path.filename().string()) << ",\"state\":" << json_string(read_text(path / "operstate")) << '}';
    }
    return out.str() + "]}";
}

std::vector<SupplyReading> Platform::supplies() const {
    std::vector<SupplyReading> result;
    for (const auto& path : entries(sys / "class/power_supply"))
        result.push_back({path.filename().string(), read_text(path / "type"), int(read_number(path / "online")), read_number(path / "voltage_now")});
    return result;
}
std::vector<ThermalReading> Platform::temperatures() const {
    std::vector<ThermalReading> result;
    for (const auto& path : entries(sys / "class/thermal"))
        if (path.filename().string().rfind("thermal_zone", 0) == 0) result.push_back({read_text(path / "type"), read_number(path / "temp", 0)});
    return result;
}
BacklightReading Platform::backlight() const {
    for (const auto& path : entries(sys / "class/backlight")) return {read_number(path / "brightness"), read_number(path / "max_brightness")};
    return {};
}
std::string Platform::usb_state() const {
    for (const auto& path : entries(sys / "class/udc")) return read_text(path / "state");
    return {};
}
std::vector<StorageSpace> Platform::storage() const {
    std::vector<StorageSpace> result;
    for (const auto& mount : parse_mountinfo(read_text(proc / "self/mountinfo", 262144))) {
        if (std::any_of(result.begin(), result.end(), [&](const auto& seen) { return seen.device == mount.device; })) continue;
        StorageSpace space {mount.device, mount.path, mount.type, mount.read_only};
        struct statvfs stat {};
        if (statvfs(mount.path.c_str(), &stat) == 0) {
            space.free_bytes = uint64_t(stat.f_bavail) * stat.f_frsize;
            space.total_bytes = uint64_t(stat.f_blocks) * stat.f_frsize;
        }
        result.push_back(space);
    }
    // Folders a device names as its storage where it mounts none of its own (Ableton Move's user data):
    // SAMPLE_BASE_STORAGE, paths separated by ':', each a space of its own on whatever holds it.
    if (const char* extra = std::getenv("SAMPLE_BASE_STORAGE")) {
        std::string list = extra;
        for (size_t at = 0; at <= list.size();) {
            size_t end = list.find(':', at);
            if (end == std::string::npos) end = list.size();
            const std::string path = list.substr(at, end - at);
            at = end + 1;
            if (path.empty() || path[0] != '/') continue;
            StorageSpace space {"folder:" + path, path, "folder", false};
            struct statvfs stat {};
            if (statvfs(path.c_str(), &stat) != 0) continue;
            space.free_bytes = uint64_t(stat.f_bavail) * stat.f_frsize;
            space.total_bytes = uint64_t(stat.f_blocks) * stat.f_frsize;
            space.read_only = (stat.f_flag & ST_RDONLY) != 0;
            result.push_back(space);
        }
    }
    return result;
}
std::vector<CpuTimes> Platform::cpu_times() const { return parse_proc_stat(read_text(proc / "stat", 8192)); }
MemoryReading Platform::memory() const { return parse_meminfo(read_text(proc / "meminfo", 16384)); }
