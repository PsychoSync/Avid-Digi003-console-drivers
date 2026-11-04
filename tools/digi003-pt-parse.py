#!/usr/bin/env python
# SPDX-License-Identifier: Apache-2.0
"""Offline, per-source MIDI framing and known native 003 input decoding.

Compatible with Python 2.7 and Python 3; does not access hardware.
"""
from __future__ import print_function
import argparse
import json
import sys
import unittest


def decode(message):
    if len(message) != 3:
        return None
    status, first, second = message
    if status == 0x90:
        return dict(kind="switch", column=second & 31, row=first & 31,
                    value=(second >> 6) & 1)
    if status != 0xb0:
        return None
    if first < 0x40:
        return dict(kind="fader", column=first & 7, row=3,
                    value=(second << 3) | ((first >> 3) & 7))
    if first < 0x60:
        column = first & 15
        if column != 14:
            return dict(kind="encoder", column=column, row=4, value=second - 64)
        if not first & 0x10:
            return dict(kind="jog", column=14, row=14, value=second - 64)
        return dict(kind="shuttle", column=14, row=13,
                    value=max(-7, min(7, second - 8)))
    return None


class Framer(object):
    def __init__(self):
        self.reset()

    def reset(self):
        self.status = None
        self.data = []
        self.sysex = None
        self.sysex_overflow = False

    def feed(self, byte):
        output = []
        if byte >= 0xf8:
            if byte == 0xff:
                self.reset()
            return [dict(event="realtime", hex="%02X" % byte)]
        if self.sysex is not None:
            if byte == 0xf7:
                if not self.sysex_overflow:
                    output.append(self.message(self.sysex + [byte]))
                self.reset()
                return output
            if byte < 0x80:
                if len(self.sysex) < 65536:
                    self.sysex.append(byte)
                elif not self.sysex_overflow:
                    self.sysex_overflow = True
                    output.append(dict(event="parse_error", reason="sysex_too_long"))
                return output
            output.append(dict(event="parse_error", reason="interrupted_sysex"))
            self.reset()
        if byte & 0x80:
            if self.data:
                output.append(dict(event="parse_error", reason="interrupted_message"))
            self.data = []
            if byte == 0xf0:
                self.status = None
                self.sysex = [byte]
            elif byte in (0xf6, 0xf7):
                self.status = None
                output.append(self.message([byte]))
            elif byte in (0xf4, 0xf5):
                self.status = None
                output.append(dict(event="parse_error", reason="undefined_status"))
            else:
                self.status = byte
            return output
        if self.status is None:
            return output + [dict(event="parse_error", reason="unexpected_data")]
        needed = (1 if (self.status < 0xf0 and self.status & 0xe0 == 0xc0)
                  or self.status in (0xf1, 0xf3) else 2)
        self.data.append(byte)
        if len(self.data) == needed:
            output.append(self.message([self.status] + self.data))
            self.data = []
            if self.status >= 0xf0:
                self.status = None
        return output

    @staticmethod
    def message(values):
        result = dict(event="midi_message", hex=" ".join("%02X" % b for b in values))
        native = decode(values)
        if native is not None:
            result["native_input_candidate"] = native
        return result


def parse(lines):
    framers = {}
    previous = None
    for number, line in enumerate(lines, 1):
        try:
            record = json.loads(line)
            if record["event"] == "capture_end":
                dropped = int(record["droppedChunks"])
                attempted = int(record["attemptedChunks"])
                if dropped < 0 or attempted < (previous or 0):
                    raise ValueError("invalid capture summary")
                if attempted > (previous or 0):
                    yield dict(event="capture_gap", expected=(previous or 0) + 1,
                               observed="end", attemptedChunks=attempted)
                    for framer in framers.values():
                        framer.reset()
                yield record
                continue
            if record["event"] != "midi_packet":
                raise ValueError("expected midi_packet")
            source = int(record["source"]["uniqueID"])
            sequence = int(record["sequence"])
            values = [int(part, 16) for part in record["hex"].split()]
            if len(values) != record["byteCount"] or any(v < 0 or v > 255 for v in values):
                raise ValueError("byteCount/hex mismatch")
            if sequence < 1:
                raise ValueError("invalid sequence")
        except (ValueError, TypeError, KeyError) as error:
            raise ValueError("line %d: %s" % (number, error))
        if previous is not None and sequence != previous + 1:
            yield dict(event="capture_gap", expected=previous + 1, observed=sequence)
            for framer in framers.values():
                framer.reset()
        elif previous is None and sequence != 1:
            yield dict(event="capture_gap", expected=1, observed=sequence)
        previous = sequence
        framer = framers.setdefault(source, Framer())
        for value in values:
            for message in framer.feed(value):
                message.update(sourceID=source, sequence=sequence,
                               packetHostTicks=record.get("packetHostTicks"),
                               receivedHostTicks=record.get("receivedHostTicks"))
                yield message
    for source, framer in framers.items():
        if framer.data or framer.sysex is not None:
            yield dict(event="parse_error", sourceID=source, reason="partial_at_capture_end")


class Tests(unittest.TestCase):
    def test_running_status_and_realtime(self):
        f = Framer()
        events = [event for b in [0x90, 1, 0xf8, 0x40, 2, 0] for event in f.feed(b)]
        self.assertEqual(events[1]["native_input_candidate"]["value"], 1)
        self.assertEqual(events[2]["native_input_candidate"]["value"], 0)

    def test_all_native_types(self):
        self.assertEqual(decode([0xb0, 0x3f, 127])["value"], 1023)
        self.assertEqual(decode([0xb0, 0x40, 63])["value"], -1)
        self.assertEqual(decode([0xb0, 0x4e, 65])["kind"], "jog")
        self.assertEqual(decode([0xb0, 0x5e, 127])["value"], 7)
        self.assertIsNone(decode([0x91, 1, 64]))

    def test_fragmented_long_sysex(self):
        f = Framer()
        events = [event for b in [0xf0, 0x7d] + [1] * 300 + [0xf8, 0xf7]
                  for event in f.feed(b)]
        self.assertEqual(events[-1]["hex"].split()[0], "F0")
        self.assertEqual(len(events[-1]["hex"].split()), 303)

    def test_sequence_gap_resets_partial(self):
        records = [dict(event="midi_packet", sequence=n, source=dict(uniqueID=7),
                        hex=data, byteCount=len(data.split()))
                   for n, data in [(1, "90 01"), (3, "40"), (4, "90 02 40")]]
        events = list(parse(json.dumps(r) for r in records))
        self.assertEqual(events[0]["event"], "capture_gap")
        self.assertEqual(events[1]["reason"], "unexpected_data")
        self.assertEqual(events[2]["native_input_candidate"]["row"], 2)

    def test_bad_hex(self):
        with self.assertRaises(ValueError):
            list(parse([json.dumps(dict(event="midi_packet", sequence=1,
                                       source=dict(uniqueID=1), hex="100", byteCount=1))]))

    def test_interrupted_and_partial(self):
        f = Framer()
        for b in [0x90, 1]:
            f.feed(b)
        self.assertEqual(f.feed(0xb0)[0]["reason"], "interrupted_message")

    def test_tail_drop_is_reported(self):
        events = list(parse([json.dumps(dict(event="capture_end", attemptedChunks=3,
                                            droppedChunks=3))]))
        self.assertEqual(events[0]["event"], "capture_gap")
        self.assertEqual(events[1]["droppedChunks"], 3)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", nargs="?")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        result = unittest.TextTestRunner().run(unittest.defaultTestLoader.loadTestsFromTestCase(Tests))
        return 0 if result.wasSuccessful() else 1
    if not args.capture:
        parser.error("capture JSONL path required")
    try:
        with open(args.capture) as source:
            for event in parse(source):
                print(json.dumps(event, sort_keys=True))
    except (IOError, ValueError) as error:
        print(str(error), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
