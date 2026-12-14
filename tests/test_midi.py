# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Kerem Kilic (Ellic Studio)
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class MidiTests(unittest.TestCase):
    def test_stream_parser_and_overflow_recovery(self):
        with tempfile.TemporaryDirectory() as temp:
            binary = Path(temp) / "midi"
            subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            "-I" + str(ROOT / "src"), str(ROOT / "tests/midi.cpp"), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

    def test_surface_light_map_and_change_updates(self):
        with tempfile.TemporaryDirectory() as temp:
            binary = Path(temp) / "leds"
            subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            "-I" + str(ROOT / "src"), str(ROOT / "tests/leds.cpp"), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

    def test_light_show_scenes_use_every_light_within_hardware_values(self):
        with tempfile.TemporaryDirectory() as temp:
            binary = Path(temp) / "light-show"
            subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            "-I" + str(ROOT / "src"), str(ROOT / "tests/light_show.cpp"), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=20)

    def test_gamepad_names_command_and_display_canvas(self):
        with tempfile.TemporaryDirectory() as temp:
            binary = Path(temp) / "gamepad"
            subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            "-I" + str(ROOT / "src"), str(ROOT / "tests/gamepad.cpp"), "-o", str(binary)], check=True)
            result = subprocess.run([str(binary)], capture_output=True, text=True, check=True)
            self.assertIn("gamepad ok", result.stdout)

    def test_move_surface_decoded_and_its_command(self):
        with tempfile.TemporaryDirectory() as temp:
            binary = Path(temp) / "move_surface"
            subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            "-I" + str(ROOT / "src"), str(ROOT / "tests/move_surface.cpp"), "-o", str(binary)], check=True)
            result = subprocess.run([str(binary)], capture_output=True, text=True, check=True)
            self.assertIn("move surface ok", result.stdout)

    def test_pad_touch_force_colours_and_pressure_trace(self):
        with tempfile.TemporaryDirectory() as temp:
            binary = Path(temp) / "pad-touch"
            subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            "-I" + str(ROOT / "src"), str(ROOT / "tests/pad_touch.cpp"), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=20)
