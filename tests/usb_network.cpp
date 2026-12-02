// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
// What counts as a machine id: the empty file firmware 1.4's Developer Mode
// overlay shows does not, systemd's transient id does.
#include "drivers/usb_network.h"
#include <cassert>
#include <string>

int main() {
    const std::string id = "056379eee9df4cbfa4ef23fc021d4877";
    assert(machine_id_text(id));
    assert(machine_id_text(id + "\n"));
    assert(!machine_id_text(""));
    assert(!machine_id_text("uninitialized\n"));
    assert(!machine_id_text(id + "\n\n"));
    assert(!machine_id_text(id.substr(1)));
    assert(!machine_id_text("056379EEE9DF4CBFA4EF23FC021D4877"));
    assert(!machine_id_text(id.substr(0, 31) + "g"));
    return 0;
}
