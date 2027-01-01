#!/usr/bin/env python3

# test_isocline_optimizations.py
#
# This file is part of cjsh, CJ's Shell
#
# MIT License
#
# Copyright (c) 2027 Caden Finley
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.

import os
import pty
import select
import subprocess
import sys
import tempfile
import termios
import fcntl
import struct
import time

import test_isocline_pty as pty_tests
from test_isocline_pty import DOWN, F3, LEFT, RIGHT, UP, assert_case, assert_timed_case


def _run_preempt_session(binary: str, scenario: str, steps, rows: int = 30, cols: int = 80):
    with tempfile.TemporaryDirectory(prefix="ic-preempt-") as sigdir:
        master, slave = pty.openpty()
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
        env = os.environ.copy()
        env["TERM"] = "xterm-256color"
        env["IC_PREEMPT_SIGNAL_DIR"] = sigdir
        proc = subprocess.Popen(
            [binary, scenario],
            stdin=slave,
            stdout=slave,
            stderr=slave,
            env=env,
            start_new_session=True,
        )
        os.close(slave)
        output = bytearray()
        try:
            def drain_once(timeout_s: float) -> None:
                ready, _, _ = select.select([master], [], [], timeout_s)
                if ready:
                    try:
                        chunk = os.read(master, 65536)
                    except OSError:
                        chunk = b""
                    if chunk:
                        output.extend(chunk)

            def drain_until(predicate, timeout_s: float = 5.0) -> None:
                deadline = time.monotonic() + timeout_s
                while time.monotonic() < deadline:
                    drain_once(0.005)
                    if predicate():
                        return
                raise AssertionError(
                    f"{scenario}: timed out waiting for PTY state; output={bytes(output)!r}"
                )

            def wait_signal_lines(signal_file: str, expected_count: int,
                                  timeout_s: float = 5.0) -> list[str]:
                deadline = time.monotonic() + timeout_s
                while time.monotonic() < deadline:
                    # Keep draining PTY output so macOS's small PTY buffer never blocks the child.
                    drain_once(0.002)
                    if os.path.exists(signal_file):
                        with open(signal_file, "r", encoding="utf-8") as fh:
                            lines = [line.rstrip("\n") for line in fh.readlines()]
                        if len(lines) >= expected_count:
                            return lines
                raise AssertionError(
                    f"{scenario}: timed out waiting for {expected_count} entries in {signal_file}"
                )

            def norm_output() -> str:
                return pty_tests.normalize_terminal_output(
                    bytes(output).decode("utf-8", errors="replace")
                )

            drain_until(lambda: b"pty> " in output)
            for action, arg in steps:
                if action == "send":
                    os.write(master, arg)
                elif action == "wait_signal":
                    kind, count = arg
                    wait_signal_lines(os.path.join(sigdir, f"{kind}.log"), count)
                elif action == "wait_text":
                    drain_until(lambda text=arg: text in norm_output())
                elif action == "sleep":
                    deadline = time.monotonic() + arg
                    while time.monotonic() < deadline:
                        drain_once(0.002)

            drain_until(lambda: b"[IC_RESULT_END]" in output)
            rc = proc.wait(timeout=5.0)
            if rc != 0:
                raise AssertionError(f"{scenario}: driver exited with {rc}, output={bytes(output)!r}")
            raw = bytes(output)
            begin = raw.index(b"[IC_RESULT_BEGIN]") + len(b"[IC_RESULT_BEGIN]")
            end = raw.index(b"[IC_RESULT_END]", begin)
            return raw[begin:end].decode("utf-8"), raw.decode("utf-8", errors="replace")
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=2.0)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait(timeout=2.0)
            os.close(master)


def _parse_metrics(payload: str) -> tuple[str, dict[str, int]]:
    parts = payload.split("|")
    text = parts[0]
    metrics = {}
    for item in parts[1:]:
        k, v = item.split("=", 1)
        metrics[k] = int(v)
    return text, metrics


def run_preemption_pty_tests(binary: str) -> None:
    # 1. Slow passive completer cancels immediately when new keys arrive mid-completion.
    #    Let 'ab' commit between the two bursts so each cancellation starts with a fresh 33 ms cap.
    print("Checking preempt_slow_completer", flush=True)
    payload, raw = _run_preempt_session(
        binary,
        "preempt_slow_completer",
        [
            ("send", b"a"),
            ("wait_signal", ("completer", 1)),
            ("send", b"b"),
            ("wait_text", "ab-hint"),
            ("send", b"c"),
            ("wait_signal", ("completer", 3)),
            ("send", b"d"),
            ("wait_text", "abcd-hint"),
            ("send", b"\r"),
        ],
    )
    text, m = _parse_metrics(payload)
    if text != "abcd":
        raise AssertionError(f"preempt_slow_completer expected 'abcd', got {payload!r}")
    if m["cx"] < 2:
        raise AssertionError(f"preempt_slow_completer expected >=2 cancellations, got {m}")
    norm = pty_tests.normalize_terminal_output(raw)
    if "a-hint" in norm or "abc-hint" in norm:
        raise AssertionError(f"preempt_slow_completer flushed stale intermediate hints: {norm!r}")
    pty_tests.PTY_CASE_COUNT += 1

    # 2. Slow syntax highlighter cancels mid-highlight and discards the uncommitted frame.
    #    Let 'ab' commit between bursts so CI load cannot trip the 33 ms starvation cap early.
    print("Checking preempt_slow_highlighter", flush=True)
    payload, raw = _run_preempt_session(
        binary,
        "preempt_slow_highlighter",
        [
            ("send", b"a"),
            ("wait_signal", ("highlighter", 1)),
            ("send", b"b"),
            ("wait_text", "pty> ab"),
            ("send", b"c"),
            ("wait_signal", ("highlighter", 3)),
            ("send", b"d"),
            ("wait_text", "pty> abcd"),
            ("send", b"\r"),
        ],
    )
    text, m = _parse_metrics(payload)
    if text != "abcd":
        raise AssertionError(f"preempt_slow_highlighter expected 'abcd', got {payload!r}")
    if m["hx"] < 2:
        raise AssertionError(f"preempt_slow_highlighter expected >=2 cancellations, got {m}")
    norm = pty_tests.normalize_terminal_output(raw)
    if norm.count("pty> abcd") < 1 or "pty> a\n" in norm or "pty> abc\n" in norm:
        raise AssertionError(f"preempt_slow_highlighter rendered unexpectedly: {norm!r}")
    pty_tests.PTY_CASE_COUNT += 1

    # 3. Auto-menu passive completion cancels on burst typing, then explicit Tab completes fully.
    print("Checking preempt_auto_menu_and_tab", flush=True)
    payload, _ = _run_preempt_session(
        binary,
        "preempt_auto_menu_and_tab",
        [
            ("send", b"a"),
            ("wait_signal", ("completer", 1)),
            ("send", b"b"),
            ("wait_signal", ("completer", 2)),
            ("send", b"\t"),
            ("wait_text", "ab-alpha"),
            ("send", b"\r\r"),
        ],
    )
    text, m = _parse_metrics(payload)
    if text != "ab-alpha":
        raise AssertionError(f"preempt_auto_menu_and_tab expected 'ab-alpha', got {payload!r}")
    if m["cx"] < 1:
        raise AssertionError(f"preempt_auto_menu_and_tab expected passive cancellation, got {m}")
    pty_tests.PTY_CASE_COUNT += 1

    # 4. Right arrow after a preempted burst still accepts the final inline hint.
    print("Checking preempt_hint_right_accept", flush=True)
    payload, _ = _run_preempt_session(
        binary,
        "preempt_hint_right_accept",
        [
            ("send", b"a"),
            ("wait_signal", ("completer", 1)),
            ("send", b"b"),
            ("wait_text", "ab-hint"),
            ("send", RIGHT + b"\r"),
        ],
    )
    text, m = _parse_metrics(payload)
    if text != "ab-hint":
        raise AssertionError(f"preempt_hint_right_accept expected 'ab-hint', got {payload!r}")
    if m["cx"] < 1:
        raise AssertionError(f"preempt_hint_right_accept expected cancellation on 'a', got {m}")
    pty_tests.PTY_CASE_COUNT += 1

    # 5. Starvation guard: after 33 ms of deferral, an in-flight pass completes and commits
    #    even if another key arrives before it finishes (regression for I2).
    print("Checking preempt_starvation_guard", flush=True)
    payload, raw = _run_preempt_session(
        binary,
        "preempt_starvation_guard",
        [
            ("send", b"a"),
            ("wait_signal", ("highlighter", 1)),
            # Preempt 'a' immediately; starts the 33 ms deferral clock.
            ("send", b"b"),
            ("wait_signal", ("highlighter", 2)),
            # Let the 33 ms cap expire while 'ab' is highlighting (~200 ms pass), then send 'c'.
            ("sleep", 0.050),
            ("send", b"c"),
            # 'ab' must finish and commit (never discarded after the cap expired), followed by 'abc'.
            ("wait_text", "pty> ab"),
            ("wait_text", "pty> abc"),
            ("send", b"\r"),
        ],
    )
    text, m = _parse_metrics(payload)
    if text != "abc":
        raise AssertionError(f"preempt_starvation_guard expected 'abc', got {payload!r}")
    if m["hx"] != 1:
        raise AssertionError(
            f"preempt_starvation_guard expected exactly 1 cancelled pass ('a'), got {m}"
        )
    norm = pty_tests.normalize_terminal_output(raw).split("[IC_RESULT_BEGIN]", 1)[0]
    if "pty> ab" not in norm or norm.count("pty> ab") < 2:
        # Must show both the committed 'ab' frame AND the later 'abc' frame.
        raise AssertionError(f"preempt_starvation_guard discarded finished 'ab' frame: {norm!r}")
    pty_tests.PTY_CASE_COUNT += 1

    # 6. Left arrow and Delete bursts preempt cleanly and preserve exact edits.
    print("Checking preempt_cursor_delete_burst", flush=True)
    payload, _ = _run_preempt_session(
        binary,
        "preempt_cursor_delete_burst",
        [
            # Wait for initial_input highlight pass (#1).
            ("wait_signal", ("highlighter", 1)),
            ("wait_text", "0123456789abcdef"),
            ("send", LEFT),
            ("wait_signal", ("highlighter", 2)),
            ("send", LEFT * 3),
            ("wait_signal", ("highlighter", 3)),
            ("send", b"\x1b[3~" * 4),
            ("wait_text", "0123456789ab"),
            ("send", b"\r"),
        ],
    )
    text, m = _parse_metrics(payload)
    if text != "0123456789ab":
        raise AssertionError(f"preempt_cursor_delete_burst expected '0123456789ab', got {payload!r}")
    if m["hx"] < 1:
        raise AssertionError(f"preempt_cursor_delete_burst expected cancellation, got {m}")
    pty_tests.PTY_CASE_COUNT += 1

    # 7. Large frame (>4,000 bytes) with inline right prompt aborts with zero partial output.
    print("Checking preempt_large_frame_inline_right", flush=True)
    payload, raw = _run_preempt_session(
        binary,
        "preempt_large_frame_inline_right",
        [
            ("wait_signal", ("highlighter", 1)),
            ("wait_text", "[12:34:56]"),
            ("wait_text", "r" * 32),
            ("send", b"X"),
            ("wait_signal", ("highlighter", 2)),
            ("send", b"Y"),
            ("wait_text", "XY"),
            ("send", b"\r"),
        ],
        rows=50,
        cols=120,
    )
    text, m = _parse_metrics(payload)
    if not text.endswith("XY"):
        raise AssertionError(f"preempt_large_frame_inline_right expected suffix 'XY', got {payload!r}")
    if m["hx"] < 1:
        raise AssertionError(f"preempt_large_frame_inline_right expected cancellation, got {m}")
    # Ensure 'X' alone was never flushed before 'XY'.
    norm = pty_tests.normalize_terminal_output(raw)
    if "X" in norm.split("XY", 1)[0]:
        raise AssertionError(f"preempt_large_frame_inline_right leaked partial 'X' frame: {norm!r}")
    pty_tests.PTY_CASE_COUNT += 1

    # 8. Bound burst keys (Ctrl+B and Left bound to completion) never drop completions (C1).
    print("Checking preempt_bound_burst_key_completion", flush=True)
    for label, trigger in (("ctrl_b", b"\x02"), ("left", LEFT)):
        payload, _ = _run_preempt_session(
            binary,
            "preempt_bound_burst_key_completion",
            [
                ("send", b"echo zf"),
                ("wait_text", "pty> echo zf"),
                ("send", trigger + b"\r\r"),
            ],
        )
        text, _ = _parse_metrics(payload)
        if text != "echo zfoo1":
            raise AssertionError(
                f"preempt_bound_burst_key_completion ({label}) expected 'echo zfoo1', got {payload!r}"
            )
    pty_tests.PTY_CASE_COUNT += 1

    # 9. Discarded terminal reply (OSC 11) arriving mid-highlight must not freeze redraw (I1).
    print("Checking preempt_discarded_osc_reply", flush=True)
    payload, _ = _run_preempt_session(
        binary,
        "preempt_slow_highlighter",
        [
            ("send", b"a"),
            ("wait_signal", ("highlighter", 1)),
            ("send", b"\x1b]11;rgb:0000/0000/0000\x1b\\"),
            # Even with no subsequent key, the deferred draw must flush cleanly.
            ("wait_text", "pty> a"),
            ("send", b"\r"),
        ],
    )
    text, m = _parse_metrics(payload)
    if text != "a" or m["hx"] < 1:
        raise AssertionError(f"preempt_discarded_osc_reply unexpected result: {payload!r}")
    pty_tests.PTY_CASE_COUNT += 1

    # 10. Preemption with hint_delay > 0 aborts slow hint generation without corrupting input.
    print("Checking preempt_hint_delay", flush=True)
    payload, _ = _run_preempt_session(
        binary,
        "preempt_hint_delay",
        [
            ("send", b"a"),
            ("wait_signal", ("completer", 1)),
            ("send", b"b"),
            ("wait_text", "ab-hint"),
            ("send", b"\r"),
        ],
    )
    text, m = _parse_metrics(payload)
    if text != "ab" or m["cx"] < 1:
        raise AssertionError(f"preempt_hint_delay unexpected result: {payload!r}")
    pty_tests.PTY_CASE_COUNT += 1

    # 11. Preemption inside complete_autotab cancels chained hint generation cleanly.
    print("Checking preempt_complete_autotab", flush=True)
    payload, _ = _run_preempt_session(
        binary,
        "preempt_complete_autotab",
        [
            ("send", b"a"),
            ("wait_signal", ("completer", 1)),
            ("send", b"b"),
            ("wait_text", "ab-done"),
            ("send", b"\r"),
        ],
    )
    text, m = _parse_metrics(payload)
    if text != "ab" or m["cx"] < 1:
        raise AssertionError(f"preempt_complete_autotab unexpected result: {payload!r}")
    pty_tests.PTY_CASE_COUNT += 1

    # 12. Vi insert mode preempts; Escape into Vi normal mode flushes deferred refresh cleanly.
    print("Checking preempt_vi_modes", flush=True)
    payload, _ = _run_preempt_session(
        binary,
        "preempt_vi_modes",
        [
            ("send", b"a"),
            ("wait_signal", ("highlighter", 1)),
            ("send", b"b"),
            ("wait_text", "pty> ab"),
            ("send", b"c"),
            ("wait_signal", ("highlighter", 3)),
            ("send", b"\x1b"),
            ("wait_text", "pty> abc"),
            ("send", b"x\r"),
        ],
    )
    text, m = _parse_metrics(payload)
    if text != "ab" or m["hx"] < 2:
        raise AssertionError(f"preempt_vi_modes unexpected result: {payload!r}")
    pty_tests.PTY_CASE_COUNT += 1

    # 13. Bracketed paste arriving while a draw is deferred flushes and renders full paste.
    print("Checking preempt_paste_while_deferred", flush=True)
    payload, _ = _run_preempt_session(
        binary,
        "preempt_slow_highlighter",
        [
            ("send", b"a"),
            ("wait_signal", ("highlighter", 1)),
            ("send", b"\x1b[200~-pasted-\x1b[201~"),
            ("wait_text", "pty> a-pasted-"),
            ("send", b"\r"),
        ],
    )
    text, m = _parse_metrics(payload)
    if text != "a-pasted-" or m["hx"] < 1:
        raise AssertionError(f"preempt_paste_while_deferred unexpected result: {payload!r}")
    pty_tests.PTY_CASE_COUNT += 1


def main(binary: str) -> None:
    compressed_undo_cases = [
        (
            "undo_utf8_middle_edit",
            "λ🌍abcdef".encode() + LEFT * 3 + b"X\x1a\x19\r",
            "λ🌍abcXdef",
        ),
        (
            "undo_delete_and_branch",
            b"abcdef" + LEFT * 3 + b"\x1b[3~\x1a\x19\x1aX\x19\r",
            "abcXdef",
        ),
        (
            "undo_whole_line_delete",
            b"abcdefgh\x15\x1a\x19\x1aq\r",
            "abcdefghq",
        ),
        (
            "undo_large_paste_keeps_character_steps",
            b"\x1b[200~" + b"x" * 2048 + b"\x1b[201~\x1a\x1a\x19\r",
            "x" * 2047,
        ),
        (
            "undo_unicode_paste_roundtrip",
            b"\x1b[200~" + ("λ🐈" * 128).encode() + b"\x1b[201~\x1a\x19\r",
            "λ🐈" * 128,
        ),
    ]
    for label, key_bytes, expected in compressed_undo_cases:
        print(f"Checking {label}", flush=True)
        assert_case(binary, label, "insert_backspace", key_bytes, expected)

    assert_case(
        binary,
        "history_cache_observes_external_writer",
        "history_cache_external_update",
        UP + F3 + DOWN + UP + b"\r",
        "external update",
    )

    output = pty_tests.run_resize_case(
        binary, "completion_menu_width",
        [("send", b"x\t"), ("wait", "xb"),
         ("send", b"y"), ("wait", "xy-long-candidate"),
         ("resize", 80), ("wait", "xy-long-candidate-with-a-visible-ending")],
        initial_cols=32, return_after_actions=True,
    )
    redraw = pty_tests.normalize_terminal_output(output).split("xy-long-candidate", 1)[0]
    if redraw.count("pty> xy") != 1:
        raise AssertionError(f"The editor must draw the filtered menu once. Output was {redraw!r}")

    timed_history_cases = [
        (
            "history_cache_repeated_navigation",
            "history_prev",
            [b"one\r", b"two\r", b"draft" + (b"\x10\x0e" * 12) + b"\r"],
            "draft",
        ),
        (
            "history_cache_updates_pending_draft",
            "history_prev",
            [b"one\r", b"two\r", b"draft\x10\x0eX\x10\x0e\r"],
            "draftX",
        ),
    ]
    for label, scenario, chunks, expected in timed_history_cases:
        assert_timed_case(
            binary,
            label,
            scenario,
            chunks,
            expected,
            initial_delay_s=0.12,
            step_delay_s=0.5,
            wait_for_reprompt=True,
        )
    run_preemption_pty_tests(binary)
    print(f"All {pty_tests.PTY_CASE_COUNT} PTY optimization tests passed")


if __name__ == "__main__":
    main(sys.argv[1])
