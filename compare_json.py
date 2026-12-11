#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: Sven Eckelmann <sven@narfation.org>

import argparse
import json
import math
import re
import sys


def load(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def match_pattern_arrays(path_arrays, pattern_arrays):
    for path_idx, pattern_idx in zip(path_arrays, pattern_arrays):
        if pattern_idx != "" and path_idx != pattern_idx:
            return False
    return True


RE_PATH_ARRAYS = re.compile(r"\[(\d*)\]")


def last_matching_tol(tols, path, default):
    path_arrays = RE_PATH_ARRAYS.findall(path)
    path_noarrays = RE_PATH_ARRAYS.sub("[]", path)
    last_tol = default
    for pattern, tol in tols:
        pattern_arrays = re.findall(r"\[(\d*)\]", pattern)
        pattern_noarrays = re.sub(r"\[\d+\]", "[]", pattern)
        if pattern.startswith("$"):
            path_arrays = path_arrays[:len(pattern_arrays)]
            if path_noarrays.startswith(pattern_noarrays) and match_pattern_arrays(path_arrays, pattern_arrays):
                last_tol = tol
        else:
            path_arrays[-len(pattern_arrays):]
            if path_noarrays.endswith(pattern_noarrays) and match_pattern_arrays(path_arrays, pattern_arrays):
                last_tol = tol
    return last_tol


def numbers_equal(a, b, rel_tols, abs_tols, path):
    # exact match for integer fields (frequency, tsf, rssi, noise, ...)
    if isinstance(a, int) and isinstance(b, int):
        return a == b
    rel_tol = last_matching_tol(rel_tols, path, 1e-9)
    abs_tol = last_matching_tol(abs_tols, path, 0.0)
    return math.isclose(a, b, rel_tol=rel_tol, abs_tol=abs_tol)


def is_number(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool)


def compare(expected, actual, rel_tols, abs_tols, path, errors):
    if is_number(expected) and is_number(actual):
        if not numbers_equal(expected, actual, rel_tols, abs_tols, path):
            errors.append(f"{path}: expected {expected!r}, got {actual!r}")
        return

    if type(expected) is not type(actual):
        errors.append(
            f"{path}: expected type {type(expected).__name__}, "
            f"got {type(actual).__name__}"
        )
        return

    if isinstance(expected, list):
        if len(expected) != len(actual):
            errors.append(
                f"{path}: expected {len(expected)} entries, got {len(actual)}"
            )
            return
        for i, (e, a) in enumerate(zip(expected, actual)):
            compare(e, a, rel_tols, abs_tols, f"{path}[{i}]", errors)
    elif isinstance(expected, dict):
        if expected.keys() != actual.keys():
            errors.append(
                f"{path}: expected keys {sorted(expected)}, got {sorted(actual)}"
            )
            return
        for key in expected:
            compare(expected[key], actual[key], rel_tols, abs_tols, f"{path}.{key}", errors)
    elif expected != actual:
        errors.append(f"{path}: expected {expected!r}, got {actual!r}")


def parse_tol_args(tol_args):
    tols = []
    for arg in tol_args:
        arg_split = arg.split(":")
        if len(arg_split) != 2:
            raise ValueError(f"invalid tolerance: {arg!r}")
        path = arg_split[0].strip()
        tol = float(arg_split[1])
        tols.append((path, tol))
    return tols


def main():
    parser = argparse.ArgumentParser(
        description="Compare fft_eval_json output with float tolerance"
    )
    parser.add_argument("expected", help="reference JSON file")
    parser.add_argument("actual", help="JSON file to check")
    parser.add_argument(
        "--rel-tol",
        action="append",
        default=["$:1e-9"],
        help="allowed relative difference of floats matching a path (default: %(default)s)",
    )
    parser.add_argument(
        "--abs-tol",
        action="append",
        default=["$:1e-3"],
        help="allowed absolute difference of floats matching a path (default: %(default)s)",
    )
    parser.add_argument(
        "--max-errors",
        type=int,
        default=10,
        help="number of differences to print (default: %(default)s)",
    )
    args = parser.parse_args()

    try:
        rel_tol = parse_tol_args(args.rel_tol)
        abs_tol = parse_tol_args(args.abs_tol)
    except ValueError as e:
        print(f"{sys.argv[0]}: {e}", file=sys.stderr)
        return 2

    try:
        expected = load(args.expected)
        actual = load(args.actual)
    except (OSError, ValueError) as e:
        print(f"{sys.argv[0]}: {e}", file=sys.stderr)
        return 2

    errors = []
    compare(expected, actual, rel_tol, abs_tol, "$", errors)
    if not errors:
        return 0

    print(
        f"{args.actual} differs from {args.expected} ({len(errors)} differences):",
        file=sys.stderr,
    )
    for error in errors[: args.max_errors]:
        print(f"  {error}", file=sys.stderr)
    if len(errors) > args.max_errors:
        print("  ...", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
