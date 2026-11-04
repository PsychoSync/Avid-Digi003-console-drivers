import json
import subprocess
import sys
import tempfile
import unittest


BINARY = sys.argv.pop(1)


class CaptureDecodeTests(unittest.TestCase):
    def decode(self, data):
        with tempfile.NamedTemporaryFile() as file:
            file.write(bytes(data))
            file.flush()
            return subprocess.run(
                [BINARY, "--decode-file", file.name],
                text=True, capture_output=True, timeout=5, check=False
            )

    def test_native_release_running_status_and_realtime(self):
        result = self.decode([0x90, 3, 0x40, 3, 0xF8, 0, 0xB0, 0x4E, 0x3F, 0x5E, 8])
        self.assertEqual(result.returncode, 0, result.stderr)
        events = [json.loads(line) for line in result.stdout.splitlines()]
        self.assertEqual([e["kind"] for e in events], ["switch", "switch", "jog", "shuttle"])
        self.assertEqual([e["value"] for e in events], [1, 0, -1, 0])
        self.assertEqual(events[1]["column"], 0)
        self.assertEqual(events[1]["row"], 3)

    def test_all_fader_positions(self):
        data = []
        for channel in range(8):
            for position in range(1024):
                data += [0xB0, ((position & 7) << 3) | channel, position >> 3]
        result = self.decode(data)
        self.assertEqual(result.returncode, 0, result.stderr)
        events = [json.loads(line) for line in result.stdout.splitlines()]
        self.assertEqual(len(events), 8192)
        self.assertEqual([(e["column"], e["value"]) for e in events],
                         [(c, p) for c in range(8) for p in range(1024)])

    def test_discontinuities_are_not_success_shaped(self):
        for data in ([0x90, 3], [0x90, 3, 0xB0, 0, 0], [3, 0],
                     [0xF0, 1], [0xF0] + [1] * 257 + [0xF7]):
            with self.subTest(data=data[:8]):
                result = self.decode(data)
                self.assertEqual(result.returncode, 1)
                self.assertTrue(result.stderr)

    def test_sysex_is_bounded_and_does_not_emit_spurious_switches(self):
        result = self.decode([0xF0, 0x13, 2, 0xF8, 0x40, 0xF7, 0x90, 3, 0])
        self.assertEqual(result.returncode, 0, result.stderr)
        events = [json.loads(line) for line in result.stdout.splitlines()]
        self.assertEqual(len(events), 1)
        self.assertEqual(events[0]["value"], 0)


if __name__ == "__main__":
    unittest.main()
