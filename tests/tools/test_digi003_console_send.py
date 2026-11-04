import json
import subprocess
import sys
import unittest


BINARY = sys.argv.pop(1)


class ConsoleSendTests(unittest.TestCase):
    def invoke(self, *args):
        return subprocess.run(
            [BINARY, *args], capture_output=True, text=True, timeout=5, check=False
        )

    def preview(self, args, expected):
        result = self.invoke(*args)
        self.assertEqual(result.returncode, 0, result.stderr)
        payload = json.loads(result.stdout)
        self.assertTrue(payload["dryRun"])
        self.assertEqual(payload["length"], len(expected.split()))
        self.assertEqual(payload["bytes"], expected)

    def test_typed_feedback_previews_without_driver(self):
        cases = [
            (["--ring-bitmap", "3", "0x400"], "F0 13 02 00 43 00 F7"),
            (["--ring-bitmap", "0", "0"], "F0 13 02 00 00 00 F7"),
            (["--meter-bitmap", "15", "31", "31"], "F0 13 02 10 7F 7F F7"),
            (["--button-led", "7", "2", "1"], "90 02 27"),
            (["--button-led", "10", "19", "3"], "90 13 6A"),
            (["--lcd-bytes", "19", "54 72 61 63 6B 20 31"],
             "F0 13 02 40 13 7F 00 54 72 61 63 6B 20 31 F7"),
            (["--lcd-bytes", "0", "80 80 80 80 80 80 80"],
             "F0 13 02 40 00 7F 7F 00 00 00 00 00 00 00 F7"),
        ]
        for args, expected in cases:
            with self.subTest(args=args):
                self.preview(args, expected)

    def test_dry_run_overrides_explicit_transmission_and_clear(self):
        args = ["--ring-bitmap", "7", "2047", "--transmit-feedback",
                "--clear", "--dry-run"]
        self.preview(args, "F0 13 02 00 7F 7F F7")
        self.assertTrue(json.loads(self.invoke(*args).stdout)["clearRequested"])
        self.preview(["--dry-run", "--port", "1", "--send", "90 00 40"],
                     "90 00 40")

    def test_new_native_features_only_preview(self):
        cases = [
            (["--motor-fader", "7", "1023"], "B0 3F 7F"),
            (["--motor-fader", "0", "512", "--transmit-feedback", "--dry-run"], "B0 00 40"),
            (["--ring-pattern", "0", "3", "5"], "F0 13 02 00 78 7F F7"),
            (["--meter-planes", "7", "31", "3", "28"], "F0 13 02 10 07 7C F7"),
            (["--meter-levels", "0", "4", "0", "1", "0"], "F0 13 02 10 30 78 F7"),
            (["--led-property", "10", "19", "1", "0", "1"], "90 13 4A"),
            (["--led-property", "12", "7", "2", "0", "0"], "90 07 4C"),
            (["--lcd-text", "0", "Hi"], "F0 13 02 40 00 7F 00 48 69 20 20 20 20 20 F7"),
            (["--system-lcd-text", "0", "Hi"], "F0 13 00 40 00 7F 00 48 69 20 20 20 20 20 F7"),
            (["--system-lcd-text", "23", "123456"], "F0 13 00 40 17 7E 00 31 32 33 34 35 36 20 F7"),
            (["--ring-bitmap", "0", "0", "--native-driver"], "F0 13 02 00 00 00 F7"),
            (["--button-led", "0", "2", "1", "--flash", "2", "100"], "90 02 20"),
        ]
        for args, expected in cases:
            with self.subTest(args=args):
                self.preview(args, expected)

    def test_flash_previews_both_class_specific_phases_without_waiting(self):
        result = self.invoke("--led-property", "12", "7", "2", "0", "1", "--flash", "3", "100")
        self.assertEqual(result.returncode, 0, result.stderr)
        payload = json.loads(result.stdout)
        self.assertEqual(payload["bytes"], "90 07 6C")
        self.assertEqual(payload["alternateBytes"], "90 07 4C")
        self.assertEqual(payload["flashPulses"], 3)
        self.assertEqual(payload["phaseMilliseconds"], 100)
        self.assertTrue(payload["dryRun"])

    def test_invalid_arguments_never_reach_driver(self):
        cases = [
            [], ["--dry-run"], ["--status", "--dry-run"],
            ["--transmit-feedback", "--send", "90 00 40"],
            ["--ring-bitmap", "8", "0"], ["--ring-bitmap", "0", "2048"],
            ["--ring-bitmap", "0"], ["--ring-bitmap", "-1", "0"],
            ["--ring-bitmap", "0", "1junk"], ["--ring-bitmap", "0x", "0"],
            ["--ring-bitmap", "4294967296", "0"],
            ["--ring-bitmap", "9999999999999999999999999999", "0"],
            ["--meter-bitmap", "0", "32", "0"],
            ["--meter-bitmap", "0", "0", "32"],
            ["--meter-bitmap", "16", "0", "0"],
            ["--button-led", "16", "0", "0"],
            ["--button-led", "0", "32", "0"],
            ["--button-led", "0", "0", "4"],
            ["--lcd-bytes", "32", "00 00 00 00 00 00 00"],
            ["--lcd-bytes", "0", "00 00"],
            ["--lcd-bytes", "0", "00 00 00 00 00 00 00 00"],
            ["--lcd-bytes", "0", "GG 00 00 00 00 00 00"],
            ["--ring-bitmap", "0", "0", "--port", "1"],
            ["--port", "2", "--ring-bitmap", "0", "0"],
            ["--ring-bitmap", "0", "0", "--send", "90 00 40"],
            ["--ring-bitmap", "0", "0", "--unknown"],
            ["--motor-fader", "0", "512", "--transmit-feedback"],
            ["--motor-fader", "8", "0"],
            ["--motor-fader", "0", "1024"],
            ["--motor-fader", "0", "0", "--ring-bitmap", "0", "1"],
            ["--motor-fader", "0", "0", "--send", "90 00 40"],
            ["--motor-fader", "0", "0", "--port", "1"],
            ["--motor-fader", "0", "0", "--clear"],
            ["--ring-pattern", "0", "3", "6"],
            ["--meter-planes", "0", "31", "32", "0"],
            ["--meter-levels", "0", "5", "0", "0", "0"],
            ["--led-property", "0", "0", "3", "0", "1"],
            ["--led-property", "0", "0", "0", "1", "1"],
            ["--led-property", "0", "0", "1", "0", "2"],
            ["--lcd-text", "0", "12345678"],
            ["--lcd-text", "0", "\n"],
            ["--system-lcd-text", "7", "1234567"],
            ["--system-lcd-text", "8", "Hi"],
            ["--system-lcd-text", "24", "Hi"],
            ["--system-lcd-text", "0", "\n"],
            ["--system-lcd-text", "0", "é"],
            ["--system-lcd-text", "0", "Hi", "--clear"],
            ["--system-lcd-text", "0", "Hi", "--port", "1"],
            ["--system-lcd-text", "0", "Hi", "--allow-motor"],
            ["--native-driver", "--status"],
            ["--allow-motor", "--ring-bitmap", "0", "0"],
            ["--ring-bitmap", "0", "0", "--flash", "2", "100"],
            ["--button-led", "0", "0", "0", "--flash", "2", "100"],
            ["--button-led", "0", "0", "1", "--flash", "21", "100"],
            ["--button-led", "0", "0", "1", "--flash", "2", "99"],
        ]
        for args in cases:
            with self.subTest(args=args):
                result = self.invoke(*args)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertTrue(result.stderr)
                self.assertNotIn("IOService", result.stderr)
                self.assertNotIn("Driver not found", result.stderr)
                self.assertEqual(result.stdout, "")


if __name__ == "__main__":
    unittest.main()
