# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 luiox
import io
import unittest

from tools.e3119_trace import check


def dto(bus, stamp, cycle, pid=0):
    data = bytes([pid]) + stamp.to_bytes(4, "little") + (cycle ^ 0x5A5A).to_bytes(2, "little") + b"\xcc"
    return f"{bus},7E2,{data.hex()}\n"


def report(*rows, **options):
    return check(io.StringIO("bus_us,can_id,data\n" + "".join(rows)), jitter=5, **options)


class TraceTest(unittest.TestCase):
    def test_wrap_and_filter(self):
        r = report("0,7E1,ff00\n", dto(10, 2**32 - 500, 65535),
                   "30,7E2,FF 00 CC CC CC CC CC CC\n", dto(1200, 500, 0))
        self.assertTrue(r["passed"])
        self.assertEqual(r["samples"], 2)
        self.assertEqual(r["max_bus_gap_us"], 1190)
        self.assertEqual(r["max_sample_jitter_us"], 0)

    def test_limits_and_prescaler(self):
        frames = (dto(0, 0, 0), dto(10050, 10005, 10))
        self.assertTrue(report(*frames, prescaler=10)["passed"])
        self.assertFalse(report(*frames, prescaler=10, bus_limit=10049)["passed"])
        self.assertFalse(report(*frames, prescaler=10, minimum=3)["passed"])
        self.assertFalse(report()["passed"])

    def test_drop_duplicate_and_overload(self):
        r = report(dto(0, 0, 0), dto(1000, 1000, 2, 0x80), dto(2000, 1000, 2))
        self.assertFalse(r["passed"])
        self.assertEqual(r["first_error_line"], 3)
        self.assertEqual(r["sequence_errors"], 2)
        self.assertEqual(r["timing_errors"], 1)
        self.assertEqual(r["overload"], 1)

    def test_invalid_capture(self):
        for row in ("0,7E2,00\n", "0,7E2,xx\n", dto(0, 1000, 1), dto(2, 1000, 1, 1)):
            with self.assertRaises(ValueError):
                report(dto(1, 0, 0), row)
