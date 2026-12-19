# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 luiox
"""检查 E3119 递增台架信号的单段经典 CAN 导出文件，不连接硬件。"""
import argparse
import csv
import json
import sys


def check(stream, *, jitter, prescaler=1, tx_id=0x7E2, pid=0, minimum=2, bus_limit=None):
    if not (1 <= prescaler <= 255 and 0 <= pid < 124 and 0 <= tx_id <= 0x7FF):
        raise ValueError("invalid prescaler, PID or standard CAN ID")
    if minimum < 2 or jitter < 0 or (bus_limit is not None and bus_limit <= 0):
        raise ValueError("invalid sample count or time limit")
    rows = csv.DictReader(stream, strict=True)
    if rows.fieldnames != ["bus_us", "can_id", "data"]:
        raise ValueError("expected CSV header: bus_us,can_id,data")
    result = dict(samples=0, overload=0, sequence_errors=0, timing_errors=0,
                  max_sample_jitter_us=0, max_bus_gap_us=0, bus_gap_errors=0,
                  first_error_line=None)
    previous = None
    for row in rows:
        if None in row or None in row.values():
            raise ValueError(f"line {rows.line_num}: invalid field count")
        try:
            can_id = int(row["can_id"], 16)
            if not 0 <= can_id <= 0x7FF:
                raise ValueError("expected standard CAN ID")
            if can_id != tx_id:
                continue
            bus = int(row["bus_us"])
            data = bytes.fromhex(row["data"])
            if bus < 0 or len(data) != 8:
                raise ValueError("expected nonnegative bus time and 8 bytes")
            if data[0] >= 0xFC:  # CTO 不是采样帧，不把协议回复统计为丢样。
                continue
            if (data[0] & 0x7F) != pid or data[7] != 0xCC:
                raise ValueError("unexpected DTO PID or padding; check the board profile")
        except ValueError as exc:
            raise ValueError(f"line {rows.line_num}: {exc}") from exc
        stamp = int.from_bytes(data[1:5], "little")
        cycle = int.from_bytes(data[5:7], "little") ^ 0x5A5A
        overload = bool(data[0] & 0x80)
        result["overload"] += int(overload)
        bad = overload
        if previous is not None:
            old_bus, old_stamp, old_cycle = previous
            gap = bus - old_bus
            if gap < 0:
                raise ValueError(f"line {rows.line_num}: bus time went backwards")
            # 采样时钟和信号分别按 32 位、16 位回绕，不能拿采集卡时钟做减法。
            dt = (stamp - old_stamp) & 0xFFFFFFFF
            error = abs(dt - 1000 * prescaler)
            result["max_sample_jitter_us"] = max(result["max_sample_jitter_us"], error)
            result["max_bus_gap_us"] = max(result["max_bus_gap_us"], gap)
            if ((cycle - old_cycle) & 0xFFFF) != prescaler:
                result["sequence_errors"] += 1
                bad = True
            if dt == 0 or error > jitter:
                result["timing_errors"] += 1
                bad = True
            if bus_limit is not None and gap > bus_limit:
                result["bus_gap_errors"] += 1
                bad = True
        if bad and result["first_error_line"] is None:
            result["first_error_line"] = rows.line_num
        result["samples"] += 1
        previous = bus, stamp, cycle
    result["minimum_samples"] = minimum
    result["passed"] = result["samples"] >= minimum and result["first_error_line"] is None
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv_path")
    parser.add_argument("--max-jitter-us", type=int, required=True)
    parser.add_argument("--max-bus-gap-us", type=int)
    parser.add_argument("--min-samples", type=int, default=2)
    parser.add_argument("--prescaler", type=int, default=1)
    parser.add_argument("--tx-id", type=lambda s: int(s, 16), default=0x7E2)
    parser.add_argument("--pid", type=lambda s: int(s, 0), default=0)
    args = parser.parse_args()
    try:
        with open(args.csv_path, newline="", encoding="utf-8-sig") as stream:
            result = check(stream, jitter=args.max_jitter_us, prescaler=args.prescaler,
                           tx_id=args.tx_id, pid=args.pid, minimum=args.min_samples,
                           bus_limit=args.max_bus_gap_us)
    except (OSError, ValueError, csv.Error) as exc:
        print(str(exc), file=sys.stderr)
        return 2
    print(json.dumps(result, sort_keys=True))
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
