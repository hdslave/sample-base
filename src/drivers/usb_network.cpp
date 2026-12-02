// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "drivers/usb_network.h"
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <net/if.h>
#include <sys/mount.h>
#include <systemd/sd-bus.h>

namespace {
constexpr const char* etc_id = "/etc/machine-id";
constexpr const char* run_id = "/run/machine-id"; // systemd's transient id, written at boot
constexpr const char* link_name = "usb0";
constexpr const char* networkd = "org.freedesktop.network1";

std::string read_file(const char* path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

// networkd's state for the link ("configured", "failed", ...): empty when networkd does not answer.
std::string admin_state(sd_bus* bus, unsigned index) {
    char *path = nullptr, *state = nullptr;
    if (sd_bus_path_encode("/org/freedesktop/network1/link", std::to_string(index).c_str(), &path) < 0) return {};
    sd_bus_error error = SD_BUS_ERROR_NULL;
    int got = sd_bus_get_property_string(bus, networkd, path, "org.freedesktop.network1.Link", "AdministrativeState", &error, &state);
    sd_bus_error_free(&error);
    std::free(path);
    std::string out = got >= 0 && state ? state : "";
    std::free(state);
    return out;
}
} // namespace

bool machine_id_text(const std::string& text) {
    if (text.size() != 32 && !(text.size() == 33 && text[32] == '\n')) return false;
    for (size_t n = 0; n < 32; ++n)
        if (!((text[n] >= '0' && text[n] <= '9') || (text[n] >= 'a' && text[n] <= 'f'))) return false;
    return true;
}

std::string keep_usb_network(std::string& error) {
    std::string done;
    if (!machine_id_text(read_file(etc_id)) && machine_id_text(read_file(run_id))) {
        if (mount(run_id, etc_id, nullptr, MS_BIND, nullptr) != 0
            || mount(nullptr, etc_id, nullptr, MS_REMOUNT | MS_BIND | MS_RDONLY, nullptr) != 0) {
            error = std::string(etc_id) + ": " + std::strerror(errno);
            return done;
        }
        done = "machine id shown again";
    }
    unsigned index = if_nametoindex(link_name);
    sd_bus* bus = nullptr;
    if (!index || sd_bus_open_system(&bus) < 0) return done;
    sd_bus_set_method_call_timeout(bus, 2000000);
    if (admin_state(bus, index) == "failed") {
        sd_bus_error bus_error = SD_BUS_ERROR_NULL;
        if (sd_bus_call_method(bus, networkd, "/org/freedesktop/network1", "org.freedesktop.network1.Manager", "ReconfigureLink",
                               &bus_error, nullptr, "i", int(index)) < 0)
            error = std::string(link_name) + ": " + (bus_error.message ? bus_error.message : "networkd refused to configure it");
        else
            done += (done.empty() ? "" : ", ") + std::string(link_name) + " configured again";
        sd_bus_error_free(&bus_error);
    }
    sd_bus_unref(bus);
    return done;
}
