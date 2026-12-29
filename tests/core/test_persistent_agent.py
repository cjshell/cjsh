#!/usr/bin/env python3

# test_persistent_agent.py
#
# This file is part of cjsh, CJ's Shell
#
# MIT License
#
# Copyright (c) 2026 Caden Finley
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

from __future__ import annotations

from contextlib import contextmanager
import fcntl
import json
import os
from pathlib import Path
import re
import select
import shlex
import signal
import struct
import sys
import tempfile
import termios
import time

from pty_support import cjsh_binary_argument, normalize_terminal_output
from test_agent_mode_interactive import (
    COMMAND_OUTPUT_END,
    PROMPT_INPUT_START,
    Session,
    assert_waiting_shimmer,
)


def send(**message):
    print(json.dumps(message, ensure_ascii=False), flush=True)


# Two servers can share a workspace. Each server keeps its control files in its own directory.
WORKSPACE = os.getcwd()


def hold(name):
    """Wait until the test writes to the FIFO, if the test created it."""
    if Path(name).exists():
        with open(name, "rb", buffering=0) as gate:
            gate.read(1)


SKILLS = [dict(name="demo-skill", path="/skills/demo/SKILL.md", enabled=True, scope="user",
               description="A long description", interface=dict(shortDescription="Show [red]a demo[/]")),
          dict(name="disabled-skill", path="/skills/off/SKILL.md", enabled=False, scope="user",
               description="Not available")]


def models(*items):
    return [dict(id=name, model=name, displayName=name.title(), description=f"The {name} model",
                 hidden=name == "secret", isDefault=name == "auto", defaultReasoningEffort=efforts[0],
                 supportedReasoningEfforts=[dict(reasoningEffort=effort, description=f"{effort} effort")
                                            for effort in efforts])
            for name, *efforts in items]


def serve():
    """The test controls progress through a FIFO while cjsh owns the terminal."""
    if Path("reserved").exists():
        try:
            descriptor = os.fstat(8)
        except OSError:
            pass
        else:
            assert not os.path.samestat(descriptor, os.stat("reserved"))
    Path("server.pid").write_text(str(os.getpid()))
    gate = os.open("gate", os.O_RDWR)
    thread = "fixture-thread"
    turn = 0
    current = "0"
    waiting = []
    pending = b""

    def opened(model="auto", effort=None):
        return dict(thread=dict(id=thread, cwd=WORKSPACE), model=model, reasoningEffort=effort)

    while True:
        ready, _, _ = select.select([gate, 0], [], [], 20)
        if not ready:
            raise TimeoutError("The test did not release the server.")
        context = dict(threadId=thread, turnId=current, itemId="reply")
        if gate in ready:
            action = os.read(gate, 1)
            if action == b"u":
                send(method="item/agentMessage/delta",
                     params=dict(context, delta="first line\nsecond line\n"))
            elif action in (b"f", b"i"):
                status = "completed" if action == b"f" else "interrupted"
                send(method="turn/completed",
                     params=dict(threadId=thread, turn=dict(id=current, status=status)))
            elif action == b"a":
                send(id="r1", method="item/commandExecution/requestApproval",
                     params=dict(context, command="printf safe", cwd=WORKSPACE, reason="fixture",
                                 networkApprovalContext=dict(host="example.invalid", protocol="https"),
                                 environmentId="remote-fixture"))
                send(id=73, method="item/permissions/requestApproval",
                     params=dict(context, permissions=dict(network=dict(enabled=True)), cwd=WORKSPACE))
            elif action == b"p":
                send(method="item/started", params=dict(context, item=dict(
                    id="patch", type="fileChange", changes=[dict(path="sample.txt", diff="+approved")])))
                send(id=74, method="item/fileChange/requestApproval",
                     params=dict(context, itemId="patch", reason="Edit sample.txt"))
            elif action == b"q":
                send(id=75, method="item/tool/requestUserInput", params=dict(context, questions=[
                    dict(id="color", header="Color", question="Which color?", options=[
                        dict(label="Blue", description="Ocean"),
                        dict(label="Green", description="Grass")])]))
            elif action == b"c":
                send(method="item/fileChange/patchUpdated", params=dict(
                    context, itemId="patch", changes=[dict(path="other.txt", diff="+changed")]))
            elif action == b"v":
                for method, fields in [
                    ("execCommandApproval", {}),
                    ("applyPatchApproval", {}),
                    ("item/tool/call", {}),
                    ("mcpServer/elicitation/request", {}),
                    ("item/tool/requestUserInput", dict(questions=[dict(
                        id="secret", question="Secret?", isSecret=True, options=[dict(label="yes")])])),
                    ("item/fileChange/requestApproval", dict(grantRoot="/")),
                    ("item/commandExecution/requestApproval", dict(kind="writeStdin", command="yes")),
                    ("item/permissions/requestApproval", dict(permissions=dict(unknown=True))),
                ]:
                    send(method=method, id=method, params=dict(context, **fields))
            elif action == b"r":
                # JSON strings with different escapes can identify the same request.
                print(r'{"method":"serverRequest/resolved","params":{"threadId":"fixture-thread","requestId":"r\u0031"}}', flush=True)
                # The next response proves that cjsh processed the resolution.
                send(method="fixture/sync", id="sync", params={})
            elif action == b"l":
                send(id="late", method="item/commandExecution/requestApproval",
                     params=dict(context, command="printf late", cwd=WORKSPACE))
            elif action == b"M":
                send(method="item/started", params=dict(context, item=dict(
                    id="cmd", type="commandExecution", command="printf demo")))
                send(method="thread/tokenUsage/updated", params=dict(
                    context, tokenUsage=dict(total=dict(totalTokens=12345))))
                send(method="thread/tokenUsage/updated", params=dict(
                    context, turnId="old", tokenUsage=dict(total=dict(totalTokens=99999))))
            elif action == b"P":
                send(method="item/completed", params=dict(context, item=dict(
                    id="cmd", type="commandExecution", exitCode=0)))
                send(method="thread/settings/updated", params=dict(
                    threadId=thread, threadSettings=dict(model="tiny", effort="high")))
                send(method="thread/settings/updated", params=dict(
                    threadId="other", threadSettings=dict(model="foreign", effort="wrong")))
                send(method="model/rerouted", params=dict(context, fromModel="tiny", toModel="small"))
                send(method="account/rateLimits/updated", params=dict(rateLimits=dict(
                    primary=dict(usedPercent=100, windowDurationMins=300))))
                send(method="turn/plan/updated", params=dict(context, plan=[
                    dict(step="Ignore this step", status="completed"),
                    dict(step="Check [red]files[/]", status="inProgress")]))
            elif action == b"E":
                send(method="thread/settings/updated", params=dict(
                    threadId=thread, threadSettings=dict(model="auto", effort=None)))
            elif action == b"o":
                send(method="item/agentMessage/delta", params=dict(context, delta="visible update\n"))
                send(method="fixture/sync", id="sync", params={})
            elif action == b"s":
                delta = dict(method="item/agentMessage/delta",
                             params=dict(context, itemId="split", delta="π🙂 "))
                frame = json.dumps(delta, ensure_ascii=False).encode() + b"\n"
                for b in frame:
                    os.write(1, bytes([b]))
                send(method="item/agentMessage/delta",
                     params=dict(context, itemId="split", delta="partial-visible"))
            elif action == b"e":
                send(method="item/completed", params=dict(context, item=dict(
                    type="agentMessage", id="split", text="π🙂 partial-visible and final")))
                send(method="item/started", params=dict(context, item=dict(
                    type="commandExecution", id="cmd", command="printf check")))
                send(method="item/commandExecution/outputDelta",
                     params=dict(context, itemId="cmd", delta="output once\ntrailing"))
                send(method="item/completed", params=dict(context, item=dict(
                    type="commandExecution", id="cmd",
                    aggregatedOutput="output once\ntrailing line\n", exitCode=4)))
                for method in ("item/started", "item/completed"):
                    send(method=method, params=dict(context, item=dict(
                        type="webSearch", id="search", query="fixture docs")))
                send(method="item/completed", params=dict(context, item=dict(
                    type="commandExecution", id="read", command="cat notes.txt", exitCode=0,
                    commandActions=[dict(type="read", name="notes.txt", path="notes.txt")],
                    aggregatedOutput="raw file contents")))
                for method, status in (("item/started", "inProgress"), ("item/completed", "completed")):
                    send(method=method, params=dict(context, item=dict(
                        type="mcpToolCall", id="tool", tool="list_files", status=status)))
                send(method="item/completed", params=dict(context, item=dict(
                    type="fileChange", id="patch", changes=[dict(
                        path="report.txt", diff="-old record\n+new record\n")])))
                send(method="item/agentMessage/delta", params=dict(context,
                     delta="\x1b[2Ksafe\x1b]52;c;hidden-data\x07\x9b2K text\n"))
                send(method="item/agentMessage/delta", params=dict(context, delta="done streaming\n"))
            elif action == b"C":
                for item in [
                    dict(type="commandExecution", id="one", status="failed", exitCode=5,
                         command="python3 - <<'PY'\nprint('private script')\nPY"),
                    dict(type="commandExecution", id="two", status="declined", command="touch x"),
                    dict(type="commandExecution", id="three", status="completed", exitCode=0,
                         commandActions=[dict(type="listFiles", path="src")]),
                    dict(type="commandExecution", id="four", status="completed", exitCode=0,
                         commandActions=[dict(type="search", query="needle")]),
                    dict(type="collabAgentToolCall", id="five", tool="review", status="interrupted"),
                    dict(type="dynamicToolCall", id="six", tool="test\x1b]52;c;secret\x07", success=False),
                    dict(type="fileChange", id="seven", status="completed", changes=[
                        dict(path="a.txt", kind=dict(type="add"), diff="+private edit"),
                        dict(path="b.txt", kind=dict(type="add"), diff="+another edit")]),
                ]:
                    send(method="item/completed", params=dict(context, item=item))
                send(method="item/completed", params=dict(context, item=dict(
                    type="agentMessage", id="summary", text="Finished tools")))
            elif action == b"D":
                text = Path("reply.md").read_text(encoding="utf-8")
                for at in range(0, len(text), 7):
                    send(method="item/agentMessage/delta",
                         params=dict(context, itemId="document", delta=text[at:at + 7]))
                send(method="item/completed", params=dict(context, item=dict(
                    type="agentMessage", id="document", text=text)))
            elif action == b"t":
                for _ in range(1024):
                    send(method="item/agentMessage/delta",
                         params=dict(context, itemId="long", delta="unbroken" * 64))
                send(method="turn/completed",
                     params=dict(threadId=thread, turn=dict(id=current, status="completed")))
                Path("long-done").touch()
            elif action == b"w":
                send(method="item/agentMessage/delta", params=dict(
                    context, itemId="corrected", delta="preliminary"))
                send(method="item/completed", params=dict(context, item=dict(
                    type="agentMessage", id="corrected", text="revised answer")))
                send(method="item/agentMessage/delta", params=dict(
                    context, itemId="multiline", delta="first version kept\nold tail"))
                send(method="item/completed", params=dict(context, item=dict(
                    type="agentMessage", id="multiline", text="first version kept\nnew tail")))
                send(method="item/agentMessage/delta", params=dict(
                    context, itemId="update", delta="earlier line\npartial"))
                send(method="item/completed", params=dict(context, item=dict(
                    type="agentMessage", id="update", text="corrected line\nfinal text")))
                send(method="item/completed", params=dict(context, item=dict(
                    type="agentMessage", id="whole", text="begin-" + "猫" * 7000 + "-end")))
                send(method="turn/completed", params=dict(
                    threadId=thread, turn=dict(id=current, status="completed")))
            elif action == b"b":
                sys.stderr.buffer.write(b"private-diagnostic\n" * 100000)
                sys.stderr.buffer.flush()
                for _ in range(8):
                    send(method="item/agentMessage/delta",
                         params=dict(context, delta=("x" * 100 + "\n") * 4000))
                send(id="limit", method="item/commandExecution/requestApproval",
                     params=dict(context, command="printf after-load", cwd=WORKSPACE))
                Path("flooded").touch()
            elif action == b"x":
                return
            elif action == b"k":
                # A helper can keep the protocol pipes open after the server exits.
                holder = os.open("holder", os.O_WRONLY)
                child = os.fork()
                if child == 0:
                    signal.alarm(15)
                    signal.pause()
                    os._exit(0)
                os.write(holder, str(child).encode())
                return
            elif action == b"m":
                os.write(1, b'{"method":"bad",}\n')
            elif action == b"z":
                sys.stdout.buffer.write(b"z" * (5 * 1024 * 1024))
                sys.stdout.buffer.flush()
            elif action == b"h":
                signal.signal(signal.SIGTERM, signal.SIG_IGN)
                Path("stalled").touch()
                signal.pause()
            elif action == b"d":
                send(method="item/agentMessage/delta",
                     params=dict(context, delta="before command returns\n"))
                sys.stderr.buffer.write(b"diagnostic-canary" * 20000)
                sys.stderr.buffer.flush()
                Path("drained").touch()
            elif action == b"S":
                for request in waiting:
                    send(id=request["id"], result=dict(data=[dict(
                        cwd=WORKSPACE, errors=[], skills=SKILLS)]))
                waiting.clear()
            elif action == b"N":
                # The server continues an active goal without a message from the user.
                current = "goal-turn"
                goal = dict(status="active", objective="fix the [b]tests[/]")
                for _ in range(3):
                    send(method="thread/goal/updated", params=dict(threadId=thread, goal=goal))
                send(method="turn/started", params=dict(
                    threadId=thread, turn=dict(id=current, status="inProgress", items=[])))
                send(method="item/completed", params=dict(threadId=thread, turnId=current, item=dict(
                    id="summary", type="contextCompaction")))
                send(method="item/agentMessage/delta", params=dict(
                    threadId=thread, turnId=current, itemId="next", delta="goal continues\n"))
            elif action == b"G":
                send(method="thread/goal/updated", params=dict(threadId=thread, goal=dict(
                    status="budgetLimited", objective="fix the [b]tests[/]")))
            elif action == b"j":
                send(method="item/agentMessage/delta",
                     params=dict(context, delta="after menu\n"))
                Path("menu-sent").touch()
        if 0 not in ready:
            continue
        block = os.read(0, 65536)
        if not block:
            Path("eof").touch()
            return
        pending += block
        while b"\n" in pending:
            line, pending = pending.split(b"\n", 1)
            request = json.loads(line)
            if request.get("id") == "sync":
                assert request["error"]["code"] == -32601
                Path("resolved").touch()
                continue
            with open("requests", "a", encoding="utf-8") as log:
                print(line.decode(), file=log)
            method = request.get("method")
            params = request.get("params", {})
            if method == "initialize":
                if not Path("hold-start").exists():
                    send(id=request["id"], result=dict(userAgent="fixture"))
            elif method in ("skills/list", "model/list") and Path("old-server").exists():
                send(id=request["id"], error=dict(code=-32600, message="Unknown method"))
            elif method == "skills/list":
                assert params == dict(cwds=[str(Path(WORKSPACE).resolve())]), params
                if Path("hold-skills").exists():
                    waiting.append(request)
                    continue
                send(id=request["id"], result=dict(data=[dict(
                    cwd=WORKSPACE, errors=[], skills=SKILLS)]))
            elif method == "model/list":
                first = "cursor" not in params
                assert first or params == dict(cursor="more")
                send(id=request["id"], result=dict(
                    data=models(("auto", "medium", "high"), ("secret", "low")) if first
                    else models(("tiny", "low"), ("small", "low", "high")),
                    nextCursor="more" if first else None))
            elif method == "account/rateLimits/read":
                if Path("limits").exists():
                    send(id=request["id"], result=dict(rateLimits=dict(
                        primary=dict(usedPercent=25, windowDurationMins=300),
                        secondary=dict(usedPercent=8, windowDurationMins=10080))))
                else:
                    send(id=request["id"], error=dict(code=-32601, message="No account limits"))
            elif method == "thread/list":
                assert os.path.samefile(params["cwd"], WORKSPACE) and params["sortKey"] == "recency_at"
                if Path("refuse-list").exists():
                    send(id=request["id"], error=dict(code=-32601, message="No list"))
                    continue
                if "cursor" not in params:
                    hold("hold-list")
                saved = json.loads(Path("saved.json").read_text())
                start = int(params.get("cursor", 0))
                more = str(start + 2) if len(saved) > start + 2 else None
                send(id=request["id"], result=dict(data=saved[start:start + 2], nextCursor=more))
            elif method == "thread/read":
                known = params["threadId"] == thread or Path("saved.json").exists()
                info = dict(id=params["threadId"], cwd=WORKSPACE if known else "/",
                            preview="Saved question")
                send(id=request["id"], result=dict(thread=info))
            elif method == "thread/resume":
                assert "cwd" not in params
                thread = params["threadId"]
                send(id=request["id"], result=opened(effort="medium"))
                send(method="thread/tokenUsage/updated", params=dict(
                    threadId=thread, turnId="old", tokenUsage=dict(total=dict(totalTokens=777))))
            elif method == "thread/turns/list":
                assert params == dict(threadId=thread, limit=1)
                if not Path("saved.json").exists():
                    send(id=request["id"], error=dict(code=-32601, message="Unknown method"))
                    continue
                send(id=request["id"], result=dict(data=[dict(id="old", items=[
                    dict(type="userMessage", content=[dict(type="text", text="Saved question")]),
                    dict(type="agentMessage", text="Saved **answer**\n\n- one\n- two")])]))
            elif method == "thread/start":
                hold("hold-thread")
                assert os.path.samefile(params["cwd"], WORKSPACE)
                model = "other" if Path("wrong-model").exists() else params.get("model", "auto")
                send(id=request["id"], result=opened(model, "low" if model == "tiny" else None))
            elif method == "turn/start":
                assert params["threadId"] == thread
                turn += 1
                current = str(turn)
                hold("hold-turn")
                info = dict(id=current, status="inProgress")
                send(id=request["id"], result=dict(turn=info))
                send(method="turn/started", params=dict(threadId=thread, turn=info))
                send(method="item/agentMessage/delta",
                     params=dict(threadId=thread, turnId=current, itemId="reply",
                                 delta=f"received turn {turn}\n"))

            elif method == "turn/steer":
                assert params["expectedTurnId"] == current
                assert params["threadId"] == thread
                text = params["input"][0]["text"]
                if text == "reject me":
                    send(id=request["id"], error=dict(code=-32000, message="cannot steer"))
                elif text == "too late":
                    send(method="turn/completed", params=dict(
                        threadId=thread, turn=dict(id=current, status="completed")))
                    send(id=request["id"], result=dict(turnId=current))
                else:
                    send(id=request["id"], result=dict(turnId=current))
                    send(method="item/agentMessage/delta", params=dict(context, delta="steered\n"))
            elif method == "turn/interrupt":
                assert params == dict(threadId=thread, turnId=current)
                if turn == 2:
                    send(id=request["id"], error=dict(code=-32000, message="Still running"))
                    continue
                send(id=request["id"], result={})
                send(method="item/agentMessage/delta", params=dict(context, delta="interrupt ack\n"))
            elif method is None:
                send(method="item/agentMessage/delta",
                     params=dict(context, delta=f"reply to {request['id']}\n"))


def acp_server():
    Path("server.pid").write_text(str(os.getpid()))
    gate = os.open("gate", os.O_RDWR)
    pending = b""
    session = "acp-fixture"
    running = None
    options = json.loads(Path("options.json").read_text()) if Path("options.json").exists() else dict(
        configOptions=[dict(id="effort", type="select", currentValue="default")],
        models=dict(currentModelId="auto", availableModels=[dict(modelId="small")]))

    def commands():
        update("available_commands_update", availableCommands=[
            dict(name="review", description="Review a file"),
            dict(name="test", description="Run a [red]test[/]", input=dict(hint="test name")),
            dict(name="two words", description="Not a command")])

    def result(request, **values):
        send(jsonrpc="2.0", id=request["id"], result=values)

    def update(event, **fields):
        send(jsonrpc="2.0", method="session/update",
             params=dict(sessionId=session, update=dict(sessionUpdate=event, **fields)))

    def chunk(text):
        update("agent_message_chunk", content=dict(type="text", text=text + "\n"))

    while True:
        ready, _, _ = select.select([gate, 0], [], [], 20)
        if not ready:
            raise TimeoutError("The test did not release the ACP server.")
        if gate in ready:
            action = os.read(gate, 1)
            if action == b"f":
                result(running, stopReason="end_turn")
                running = None
            if action == b"a":
                send(jsonrpc="2.0", method="session/request_permission", id="perm:1",
                     params=dict(sessionId=session, toolCall=dict(
                         toolCallId="edit1", title="test edit", kind="edit", rawInput={"file":"sample.txt"}),
                         options=[dict(optionId="wide", kind="allow_always", name="Always"),
                                  dict(optionId="once", kind="allow_once", name="Allow"),
                                  dict(optionId="no", kind="reject_once", name="Deny")]))
            if action == b"S":
                commands()
            if action == b"m":
                update("current_mode_update", currentModeId="plan")
            if action == b"T":
                update("agent_thought_chunk", content=dict(type="text", text="private thought"))
            if action == b"M":
                update("config_option_update", configOptions=[
                    dict(category="model", id="model", type="select", currentValue="fast"),
                    dict(category="thought_level", id="depth", type="select", currentValue="high")])
                update("usage_update", used=400, size=8000, cost=dict(amount=0.011999999999999999, currency="USD"))
                update("tool_call", toolCallId="list", kind="read", title="Inspect files",
                       status="in_progress")
            if action == b"R":
                update("tool_call", toolCallId="one", title="read", kind="read", status="pending")
                update("tool_call_update", toolCallId="one", status="in_progress",
                       locations=[dict(path=os.path.join(WORKSPACE, "notes.txt"))])
                update("tool_call", toolCallId="two", title="compile", status="pending")
                update("tool_call_update", toolCallId="one", status="completed",
                       content=[dict(type="content", content=dict(type="text", text="private file"))])
                update("tool_call_update", toolCallId="two", status="failed")
                chunk("Finished checks")
            if action == b"P":
                update("tool_call_update", toolCallId="list", status="completed")
                update("config_option_update", configOptions=[
                    dict(category="model", id="model", type="select", currentValue="fast")])
                update("plan", entries=[dict(content="Check the report", status="in_progress")])
            if action == b"d":
                update("tool_call", toolCallId="edit1", title="Update sample", kind="edit",
                       status="pending")
                update("tool_call_update", toolCallId="edit1", status="in_progress")
                update("tool_call_update", toolCallId="edit1", status="completed", content=[
                    dict(type="content", content=dict(type="text", text="edit succeeded")),
                    dict(type="diff", path="sample.txt", oldText="before", newText="after")])
                chunk("After the edit")
                chunk("Next step\n\n    Keep this indent")
        if 0 not in ready:
            continue
        data = os.read(0, 65536)
        if not data:
            Path("eof").touch()
            return
        pending += data
        while b"\n" in pending:
            raw, pending = pending.split(b"\n", 1)
            request = json.loads(raw)
            with open("requests", "a", encoding="utf-8") as log:
                print(raw.decode(), file=log)
            assert request["jsonrpc"] == "2.0"
            params = request.get("params", {})
            method = request.get("method")
            if method == "initialize":
                assert params["protocolVersion"] == 1
                assert params["clientCapabilities"] == {}
                caps = {} if Path("no-list").exists() else {"list": {}}
                if not Path("load-only").exists():
                    caps["resume"] = {}
                result(request, protocolVersion=1, agentCapabilities=dict(
                    loadSession=not Path("resume-only").exists(), sessionCapabilities=caps))
            elif method == "session/list":
                if Path("refuse-list").exists():
                    send(jsonrpc="2.0", id=request["id"], error=dict(code=-32603, message="No list"))
                elif Path("saved.json").exists():
                    start = int(params.get("cursor", 0))
                    saved = json.loads(Path("saved.json").read_text())
                    more = dict(nextCursor=str(start + 2)) if len(saved) > start + 2 else {}
                    result(request, sessions=saved[start:start + 2], **more)
                elif "cursor" not in params:
                    result(request, sessions=[], nextCursor="page2")
                else:
                    assert params["cursor"] == "page2"
                    cwd = "/" if Path("wrong-cwd").exists() else WORKSPACE
                    result(request, sessions=[dict(sessionId=session, cwd=cwd)])
            elif method in ("session/new", "session/resume", "session/load"):
                assert os.path.samefile(params["cwd"], WORKSPACE) and params["mcpServers"] == []
                if method != "session/new":
                    assert params["sessionId"] == session or Path("saved.json").exists()
                    session = params["sessionId"]
                if Path("no-login").exists():
                    send(jsonrpc="2.0", id=request["id"],
                         error=dict(code=-32000, message="Login required"))
                    continue
                if method == "session/load":
                    for event, text in [("user_message_chunk", "first question"),
                                        ("agent_message_chunk", "old transcript"),
                                        ("user_message_chunk", "last "),
                                        ("user_message_chunk", "question"),
                                        ("agent_message_chunk", "old transcript, part two"),
                                        ("tool_call", None),
                                        ("agent_message_chunk", "last "),
                                        ("agent_message_chunk", "answer")]:
                        update(event, content=dict(type="text", text=text)) if text else update(
                            event, toolCallId="old", title="old tool", status="completed")
                    update("usage_update", used=700, size=8000)
                if Path("early-commands").exists():
                    commands()
                result(request, sessionId="different" if Path("wrong-id").exists() else session,
                       **options)
                if not Path("hold-commands").exists() and not Path("early-commands").exists():
                    commands()
            elif method in ("session/set_config_option", "session/set_mode") and (
                    "broken" in params.values()):
                send(jsonrpc="2.0", id=request["id"], error=dict(code=-32603, message="Not [b]now"))
            elif method == "session/set_config_option":
                assert params["sessionId"] == session
                for option in options["configOptions"]:
                    if option["id"] == params["configId"]:
                        option["currentValue"] = params["value"]
                result(request, configOptions=options["configOptions"])
            elif method == "session/set_mode":
                options["modes"]["currentModeId"] = params["modeId"]
                result(request)
            elif method == "session/set_model":
                assert params == dict(sessionId=session, modelId="small")
                result(request)
            elif method == "session/prompt":
                assert params["sessionId"] == session
                query = params["prompt"][0]["text"]
                if running:
                    if query == "reject me":
                        send(jsonrpc="2.0", id=request["id"], error=dict(code=-32603, message="Busy"))
                        continue
                    assert query == "steer it"
                    if Path("replace-prompt").exists():
                        result(running, stopReason="end_turn")
                        running = request
                    else:
                        result(request, stopReason="end_turn")
                    chunk("ACP steered")
                elif query == "no updates":
                    result(request, stopReason="max_tokens")
                elif query == "expired":
                    send(jsonrpc="2.0", id=request["id"], error=dict(code=-32000, message="Expired"))
                else:
                    running = request
                    chunk("ACP got " + query)
            elif method == "session/cancel":
                assert "id" not in request and params["sessionId"] == session
                result(running, stopReason="cancelled")
                running = None
            elif method is None:
                chunk("permission reply")


def wait_for_usage(shell, start, timeout=4):
    """Return the usage row that follows a reply, and check that cjsh prints it once."""
    # A redraw of the prompt can precede the row without a line break.
    row = re.compile(r" {10}(Model .*) · \d+(?:s|m \d+s)\n+cjsh> ".encode())
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        shell.pump()
        text = normalize_terminal_output(bytes(shell.output[start:]))
        if match := row.search(text):
            assert len(row.findall(text)) == 1, text[-400:]
            return match[1].decode()
    raise AssertionError(f"missing usage row: {text[-400:]!r}")


def idle_row(shell):
    """Return the status row of the open session below a new prompt."""
    start = len(shell.output)
    shell.run_command(b"true")
    shell.pump()
    text = normalize_terminal_output(bytes(shell.output[start:]))
    rows = re.findall(r"^(.*\S)  (\S+ /quit to leave)$".encode(), text, re.MULTILINE)
    assert b"Ctrl+C to interrupt" not in text, text
    return b"  ".join(rows[-1]).decode() if rows else ""


def complete_turn(shell, gate):
    start = len(shell.output)
    gate.write(b"f")
    usage = wait_for_usage(shell, start)
    assert b"Turn completed" not in shell.output[start:]
    return usage


def check_acp(binary, root):
    for app in ("opencode", "agy"):
        case = root / app
        case.mkdir()
        options = "--resume acp-fixture" if app == "agy" else ""
        with fixture(binary, case, protocol="acp", name=app,
                     steer=app == "agy", options=options) as (shell, gate):
            shell.enter_text(b"@@ first")
            shell.wait_for_normalized(b"ACP got first")
            shell.run_command(b"printf ok > shell")
            assert (case / "shell").read_text() == "ok"
            if app == "opencode":
                shell.enter_text(b"printf retained > draft", SEND)
                shell.wait_for_normalized(b"busy")
                start = len(shell.output)
                shell.write(b"\r")
                shell.wait_for_next_prompt(start)
                assert (case / "draft").read_text() == "retained"
            else:
                shell.enter_text(b"steer it", SEND)
                shell.wait_for_normalized(b"ACP steered")
            gate.write(b"a")
            shell.wait_for_normalized(b"test edit")
            shell.write(REVIEW + DOWN * 2 + b"\r")
            shell.wait_for_normalized(b"to confirm")
            shell.write(REVIEW)
            shell.wait_for_normalized(b"permission reply")
            assert responses(case)["perm:1"] == {
                "outcome": {"outcome": "selected", "optionId": "once"}}
            start = len(shell.output)
            gate.write(b"d")
            shell.wait_for_normalized(b"Keep this indent", start=start)
            text = normalize_terminal_output(bytes(shell.output[start:]))
            assert text.count("• Edited sample.txt\n".encode()) == 1, text[-420:]
            assert re.search(rb"\d\d:\d\d:\d\d  After the edit\n", text), text[-420:]
            assert b"          Next step\n\n              Keep this indent\n" in text
            for noise in (b"edit1", b"edit succeeded", b"+after", b"-before", b"in_progress"):
                assert noise not in text, noise
            complete_turn(shell, gate)
            shell.run_command(b"cjshopt agent-mode status > status")
            status = (case / "status").read_text()
            assert "idle in" in status and " /review /test" in status, status
            shell.enter_text(b"second", SEND)
            shell.wait_for_normalized(b"ACP got second")
            shell.run_command(b"cjshopt agent-mode interrupt")
            shell.wait_for_normalized(b"Turn interrupted")
            sent = [r.get("method") for r in requests(case)]
            assert sent.count("session/prompt") == (3 if app == "agy" else 2), sent
            assert sent.count("session/load" if app == "agy" else "session/new") == 1
            shell.run_command(b"history -w saved")
            history = (case / "saved").read_text().splitlines()
            assert history.count("@@ first") == 1 and history.count("@@ second") == 1
            assert ("@@ steer it" in history) == (app == "agy")
            assert "@@ printf retained > draft" not in history


def check_acp_without_updates(binary, root):
    with fixture(binary, root, protocol="acp", steer=False) as (shell, _):
        shell.enter_text(b"@@ no updates")
        shell.wait_for_normalized(b"Stop reason max_tokens")
        shell.enter_text(b"@@ expired")
        shell.wait_for_normalized(b"Sign in to the harness before you send")
        shell.run_command(b"history -w saved")
        history = (root / "saved").read_text().splitlines()
        assert history.count("@@ no updates") == 1 and "@@ expired" not in history
        start = len(shell.output)
        shell.write(REVIEW)
        shell.wait_for_normalized(b"@@ expired", start=start)
        shell.write(b"\x15")


def check_steering_order(binary, root):
    # Antigravity can acknowledge the original prompt before the steering prompt.
    (root / "replace-prompt").touch()
    with fixture(binary, root, protocol="acp", name="custom", steer=True) as (shell, gate):
        shell.enter_text(b"@@ first")
        shell.wait_for_normalized(b"ACP got first")
        shell.enter_text(b"reject me", SEND)
        shell.wait_for_normalized(b"rejected the steering message")
        shell.enter_text(b"still here", SEND)
        shell.wait_for_normalized(b"Review the unsent message")
        shell.write(b"\x15")
        start = len(shell.output)
        shell.write(REVIEW)
        shell.wait_for_normalized(b"@@ reject me", start=start)
        shell.write(b"\x15")
        shell.enter_text(b"steer it", SEND)
        shell.wait_for_normalized(b"ACP steered")
        shell.run_command(b"cjshopt agent-mode status > state")
        assert "running in" in (root / "state").read_text()
        shell.run_command(b"cjshopt agent-mode interrupt")
        shell.wait_for_normalized(b"Turn interrupted.")
        assert requests(root)[-1]["method"] == "session/cancel"
        shell.run_command(b"history -w saved")
        history = (root / "saved").read_text().splitlines()
        assert history.count("@@ first") == 1 and history.count("@@ steer it") == 1
        assert "@@ reject me" not in history and "@@ still here" not in history
        assert [r["params"]["prompt"][0]["text"] for r in requests(root)
                if r.get("method") == "session/prompt"] == ["first", "reject me", "steer it"]


def check_session_options(binary, root):
    errors = {
        "wrong-cwd": b"did not list this session",
        "wrong-id": b"different session or directory",
        "no-list": b"cannot verify and resume",
        "no-login": b"Sign in to the harness",
        "unavailable": b"did not offer the requested model",
        "wrong-model": b"did not select the requested model",
    }
    for scenario in ("load-only", "resume-only", "codex", *errors):
        case = root / scenario
        case.mkdir()
        (case / scenario).touch()
        app = "codex" if scenario in ("codex", "wrong-model") else "acp"
        options = "--model missing" if scenario == "unavailable" else "--model small"
        if app == "acp":
            options += " --resume acp-fixture"
        # A familiar name must not select a protocol or enable steering.
        with fixture(binary, case, protocol=app, name="codex", steer=False,
                     options=options) as (shell, gate):
            shell.run_command(b"cjshopt agent-mode status")
            shell.wait_for_normalized(b"Protocol: " + app.encode())
            shell.wait_for_normalized(b"Steering: off")
            shell.wait_for_normalized(b"Requested model " + options.split()[1].encode())
            if app == "acp":
                shell.wait_for_normalized(b"Resume acp-fixture")
            assert not (case / "server.pid").exists()
            shell.enter_text(b"@@ literal message")
            if scenario in errors:
                shell.wait_for_normalized(errors[scenario])
                shell.wait_for_normalized(b"Session lost")
                assert "literal message" not in (case / "requests").read_text()
                if scenario == "no-list":
                    assert [r["method"] for r in requests(case)] == ["initialize"]
                start = len(shell.output)
                shell.write(REVIEW)
                shell.wait_for_normalized(b"@@ literal message", start=start)
                shell.write(b"\x15")
                continue
            if app == "codex":
                shell.wait_for_normalized(b"received turn 1")
                assert requests(case)[-3]["params"]["model"] == "small"
                shell.enter_text(b"@@ keep this")
                shell.wait_for_normalized(b"busy")
                shell.write(b"\x15")
                assert requests(case)[-1]["method"] == "turn/start"
            else:
                shell.wait_for_normalized(b"  ACP got literal message")
                method = "session/resume" if scenario == "resume-only" else "session/load"
                assert [r["method"] for r in requests(case)][-3:] == [
                    method, "session/set_model", "session/prompt"]
                # Only the end of the replayed conversation is useful.
                assert b"old transcript" not in shell.output
                recap = b"> last question\n          last answer\n" in normalize_terminal_output(
                    bytes(shell.output))
                assert recap == (scenario == "load-only")
                shell.enter_text(b"@@ preserve me")
                shell.wait_for_normalized(b"busy")
                shell.write(b"\x15")
            usage = "Model small · Context 700/8000 tokens" if scenario == "load-only" else "Model small"
            assert usage_fields(shell, case) == usage


def requests(root, lookups=False):
    """Return the messages from cjsh. The requests for the lists can have any position."""
    log = [json.loads(line) for line in (root / "requests").read_text().splitlines()]
    return [r for r in log if lookups or r.get("method") not in ("skills/list", "model/list")]


def responses(root):
    return {r["id"]: r.get("result") for r in requests(root) if "method" not in r}


def wait_for_exit(shell):
    # Keep reading the final redraws and answer terminal queries until the shell exits.
    deadline = time.monotonic() + 5
    while shell.process.poll() is None:
        assert time.monotonic() < deadline, "The shell did not exit."
        shell.pump()
    return shell.process.returncode


@contextmanager
def fixture(binary, root, *, flags=(), config="", options="", name="codex", protocol="codex",
            steer=True, controls="--trigger-prefix '@@' --key alt-g --review-key alt-v", color=False):
    os.mkfifo(root / "gate")
    command = shlex.join([sys.executable, str(Path(__file__).resolve()),
                          "--server" if protocol == "codex" else "--acp"])
    (root / ".cjshrc").write_text(
        config + f"cjshopt agent-mode session {name} --protocol {protocol} "
        f"--command {shlex.quote(command)} {controls} {'--steer' if steer else ''} {options}\n"
    )
    shell = Session(binary, str(root), cwd=str(root), no_color=not color, shell_args=flags)
    try:
        shell.wait_for(PROMPT_INPUT_START)
        assert not (root / "server.pid").exists()
        with open(root / "gate", "r+b", buffering=0) as gate:
            yield shell, gate
        if shell.process.poll() is None:
            shell.enter_text(b"exit --force 0")
            assert wait_for_exit(shell) == 0
    finally:
        clean_exit = shell.process.poll() is not None
        shell.close()
        if (root / "server.pid").exists():
            pid = int((root / "server.pid").read_text())
            try:
                os.kill(pid, 0)
            except ProcessLookupError:
                pass
            else:
                os.kill(pid, signal.SIGKILL)
                if clean_exit:
                    raise AssertionError("The server survived shell exit.")


def usage_fields(shell, root):
    shell.run_command(b"cjshopt agent-mode status > stats")
    # The directory and program can contain words that also occur in the usage fields.
    stats = (root / "stats").read_text()
    return stats.partition("  Pending 0  ")[2].partition("\n")[0].partition(" /")[0]


def check_live_status(binary, root):
    root = root / "7d"
    root.mkdir()
    (root / "limits").touch()
    with fixture(binary, root, name="work", options="--model tiny", color=True) as (shell, gate):
        shell.enter_text(b"@@ observe")
        shell.wait_for_normalized(b"received turn 1")
        start = len(shell.output)
        gate.write(b"M")
        shell.wait_for_normalized(b"Running [1s]: printf demo", start=start)
        output = bytes(shell.output[start:])
        assert_waiting_shimmer(output, b"printf demo")
        text = normalize_terminal_output(output)
        assert "Model tiny · Effort low · Tokens 12345".encode() in text, text[-350:]
        assert b"Quota 5h 75% left" in text and b"7d 92% left" in text
        assert b"99999" not in text
        shell.paste(b"printf intact > draft")
        start = len(shell.output)
        for width, label in [(48, "tiny · low · 12345 tok · 5h 75%, 7d 92% left"),
                             (24, "tiny · low · 12345 ..."),
                             (95, "Model tiny · Effort low · Tokens 12345 · Quota 5h 75% left, 7d 92% left")]:
            fcntl.ioctl(shell.master_fd, termios.TIOCSWINSZ, struct.pack("HHHH", 40, width, 0, 0))
            os.kill(shell.process.pid, signal.SIGWINCH)
            shell.wait_for_normalized(label.encode(), start=start)
            start = len(shell.output)
        gate.write(b"P")
        shell.wait_for_normalized(b"Check [red]files[/]", start=start)
        shell.wait_for_normalized(b"Quota 5h 0% left", start=start)
        shell.wait_for_normalized("Model small · Effort high".encode(), start=start)
        shell.wait_for_normalized("• Ran printf demo\n".encode(), start=start)
        # A tool summary redraws the prompt before the shell executes the draft.
        assert COMMAND_OUTPUT_END not in shell.output[start:]
        shell.write(b"\r")
        shell.wait_for_next_prompt(start)
        assert (root / "draft").read_text() == "intact"
        gate.write(b"a")
        shell.wait_for_normalized(b"alt-v (2 pending)")
        usage = complete_turn(shell, gate)
        start = len(shell.output)
        stats = usage_fields(shell, root)
        assert usage == stats, usage
        assert stats == "Model small · Effort high · Tokens 12345 · Quota 5h 0% left", stats
        text = normalize_terminal_output(bytes(shell.output[start:])).replace(b"\r", b"\n")
        assert b"Running [" not in text, text
        # The user can continue the conversation, so its row stays until the user leaves.
        assert idle_row(shell) == stats + "  @@ /quit to leave"
        # Text on the prompt hides the hint and keeps the row.
        start = len(shell.output)
        shell.paste(b"echo half")
        shell.wait_for_normalized(b"echo half", start=start)
        shell.wait_for_normalized(b"Tokens 12345", start=start + shell.output[start:].rfind(b"half"))
        text = normalize_terminal_output(bytes(shell.output[start:])).rpartition(b"half")[2]
        assert b"to leave" not in text, text
        shell.write(b"\x15")
        assert sum(r.get("method") == "account/rateLimits/read" for r in requests(root)) == 1
        # The next turn shows the usage again while it runs.
        gate.write(b"E")
        start = len(shell.output)
        shell.enter_text(b"@@ observe again")
        shell.wait_for_normalized("\nModel auto · Tokens 12345".encode(), start=start)
        assert usage_fields(shell, root) == "Model auto · Tokens 12345 · Quota 5h 0% left"
        shell.run_command(b"cjshopt agent-mode stop")
        start = len(shell.output)
        shell.run_command(b"true")
        assert b"Tokens 12345" not in normalize_terminal_output(bytes(shell.output[start:]))


def check_status_toggle(binary, root):
    with fixture(binary, root, config="cjshopt status-line off\n", color=True) as (shell, gate):
        shell.enter_text(b"@@ observe")
        shell.wait_for_normalized(b"received turn 1")
        gate.write(b"Mo")
        shell.wait_for_normalized(b"visible update")
        text = normalize_terminal_output(bytes(shell.output))
        assert b"Running [" not in text and b"Model auto" not in text
        assert b"Tokens 12345" not in text and b"Writing reply" not in text
        start = len(shell.output)
        shell.run_command(b"cjshopt status-line on")
        shell.wait_for_normalized(b"Tokens 12345", start=start)
        text = normalize_terminal_output(bytes(shell.output[start:]))
        assert b"Model auto" in text and b"Quota" not in text and b"Effort" not in text


def check_acp_status(binary, root):
    root = root / "Quota"
    root.mkdir()
    with fixture(binary, root, name="work", protocol="acp") as (shell, gate):
        shell.enter_text(b"@@ observe")
        shell.wait_for_normalized(b"ACP got observe")
        assert usage_fields(shell, root) == "Model auto · Effort default"
        text = normalize_terminal_output(bytes(shell.output))
        assert re.search(rb"\d\d:\d\d:\d\d  ACP got observe\n", text), text[-300:]
        assert b"[work] ACP got" not in text
        start = len(shell.output)
        gate.write(b"T")
        shell.wait_for_normalized(b"Thinking [", start=start)
        assert b"private thought" not in shell.output
        gate.write(b"M")
        shell.wait_for_normalized(b"Inspect files", start=start)
        shell.wait_for_normalized(b"Context 400/8000 tokens", start=start)
        shell.wait_for_normalized(b"Cost 0.0120 USD", start=start)
        shell.wait_for_normalized("Model fast · Effort high".encode(), start=start)
        shell.wait_for_normalized(b"[1s]: Inspect files", start=start)
        output = bytes(shell.output[start:])
        assert b"Quota" not in output and b"38;2;" not in output
        gate.write(b"P")
        shell.wait_for_normalized(b"Check the report", start=start)
        output = normalize_terminal_output(bytes(shell.output[start:]))
        assert output.count("• Inspect files\n".encode()) == 1
        assert b"Tool list" not in output and b"in_progress" not in output
        start = len(shell.output)
        gate.write(b"R")
        shell.wait_for_normalized(b"Finished checks", start=start)
        output = normalize_terminal_output(bytes(shell.output[start:]))
        assert output.count("• Read notes.txt\n".encode()) == 1, output[-500:]
        assert output.count("• Failed compile\n".encode()) == 1, output[-500:]
        assert b"private file" not in output
        complete_turn(shell, gate)
        stats = usage_fields(shell, root)
        assert stats == "Model fast · Context 400/8000 tokens · Cost 0.0120 USD", stats


def check_exit_guard(binary, root):
    warning = b"An agent is still running."
    for action in ("repeat", "force", "starting", "idle", "never"):
        case = root / action
        case.mkdir()
        if action == "starting":
            (case / "hold-start").touch()
        with fixture(binary, case) as (shell, gate):
            shell.enter_text(b"@@ hold")
            if action == "starting":
                shell.wait_for_file(str(case / "requests"))
                shell.wait_for_normalized(b"Starting [")
                shell.enter_text(b"exit")
                shell.wait_for_normalized(warning)
                shell.enter_text(b"exit -f 23")
                assert wait_for_exit(shell) == 23
                assert (case / "eof").exists()
                continue
            shell.wait_for_normalized(b"received turn 1")
            if action == "repeat":
                gate.write(b"a")
                shell.wait_for_normalized(b"printf safe")
                shell.write(b"\x04")
                shell.wait_for_normalized(warning)
                assert not responses(case) and not (case / "eof").exists()
                shell.run_command(b"printf alive > marker")
                assert (case / "marker").read_text() == "alive"
                start = len(shell.output)
                shell.enter_text(b"exit 23")
                shell.wait_for_normalized(warning, start=start)
                shell.wait_for_normalized(b"exit --force", start=start)
                shell.enter_text(b"exit")
            else:
                if action == "idle":
                    complete_turn(shell, gate)
                elif action == "never":
                    shell.run_command(b"cjshopt exit-confirmation never")
                shell.enter_text(b"exit --force 23" if action == "force" else b"exit 23")
            assert wait_for_exit(shell) == 23
            assert (case / "eof").exists()
            assert not responses(case)
            if action != "repeat":
                assert warning not in shell.output


def check_conversation(binary: str, root: Path):
    with fixture(binary, root) as (shell, gate):
        query = b"'$HOME' $(touch expanded) \nsecond \"line\""
        shell.enter_text(b"@@ " + query)
        shell.wait_for_normalized(b"  received turn 1")
        assert not (root / "expanded").exists()
        text = normalize_terminal_output(bytes(shell.output))
        assert re.search(rb"\d\d:\d\d:\d\d  received turn 1\n", text), text[-300:]
        assert b"[codex] received turn" not in text
        start = len(shell.output)
        shell.run_command(b"printf 'shell-ready\\n'")
        assert b"\nshell-ready\n" in normalize_terminal_output(bytes(shell.output[start:]))
        shell.paste(b"printf 'ac\\n'")
        shell.write(b"\x1b[D" * 4)
        shell.wait_for_normalized(b"printf 'ac\\n'", start=start)
        gate.write(b"u")
        shell.wait_for_normalized(b"  second line", start=start)
        lines = normalize_terminal_output(bytes(shell.output[start:]))
        assert b"          first line\n          second line\n" in lines, lines[-320:]
        shell.write(b"b\r")
        shell.wait_for_normalized(b"\nabc\n", start=start)
        output = normalize_terminal_output(bytes(shell.output[start:]))
        assert output.index(b"\nshell-ready\n") < output.index(b"  first line")
        assert output.index(b"  second line") < output.index(b"\nabc\n")
        complete_turn(shell, gate)
        shell.enter_text(b"continue here", b"\x1bg")
        shell.wait_for_normalized(b"  received turn 2", start=start)
        log = requests(root)
        assert [r["method"] for r in log] == [
            "initialize", "initialized", "thread/start", "account/rateLimits/read", "turn/start", "turn/start"
        ]
        assert [r["params"]["input"][0]["text"] for r in log[-2:]] == [
            query.decode(), "continue here"
        ]
        shell.enter_text(b"exit -f 0")
        assert wait_for_exit(shell) == 0
        assert (root / "eof").exists()
        assert termios.tcgetattr(shell.master_fd)[3] & termios.ICANON


SEND = b"\x1bg"
REVIEW = b"\x1bv"
DOWN = b"\x1b[B"


def executor():
    return shlex.quote(shlex.join([sys.executable, str(Path(__file__).resolve()), "--answer"]))


def wait_for_request(shell, root, method, count=1):
    """Return the parameters of a request after the server receives it."""
    deadline = time.monotonic() + 5
    while True:
        found = [r.get("params") for r in requests(root, True) if r.get("method") == method] if (
            root / "requests").exists() else []
        if len(found) >= count:
            return found[count - 1]
        assert time.monotonic() < deadline, (method, methods(root) if found else found)
        shell.pump()


def ask(shell, text, reply, key=b"\r"):
    """Send a message or a command, and return the output that ends with the reply."""
    assert reply not in text, "The typed text already contains this reply."
    start = len(shell.output)
    shell.enter_text(text, key)
    shell.wait_for_normalized(reply, start=start)
    return normalize_terminal_output(bytes(shell.output[start:]))


def check_prefix_space(binary, root):
    config = f"cjshopt agent-mode set --trigger-prefix 'ask:' --command {executor()}\n"
    with fixture(binary, root, config=config) as (shell, gate):
        def type_text(text, shown):
            start = len(shell.output)
            shell.write(text)
            shell.wait_for_normalized(shown, start=start)

        def message():
            return requests(root)[-1]["params"]["input"][0]["text"]

        type_text(b"@@hi", b"@@ hi")
        type_text(b"\r", b"received turn 1")
        assert message() == "hi"
        complete_turn(shell, gate)
        # The user can type the space from habit, and only the first one has no effect.
        type_text(b"@@ from habit\r", b"received turn 2")
        assert message() == "from habit"
        complete_turn(shell, gate)
        type_text(b"@@  indented\r", b"received turn 3")
        assert message() == " indented"
        complete_turn(shell, gate)
        # A character after a bare prefix also gets the space.
        type_text(b"@@\x7f", b"@@")
        type_text(b"next\r", b"received turn 4")
        shell.wait_for_normalized(b"@@ next")
        assert message() == "next"
        complete_turn(shell, gate)
        # Existing text supplies the space, and a paste stays as it is.
        type_text(b" existing\x01@@", b"@@ existing")
        type_text(b"\r", b"received turn 5")
        assert message() == "existing"
        complete_turn(shell, gate)
        start = len(shell.output)
        shell.paste(b"@@pasted")
        shell.wait_for_normalized(b"@@pasted", start=start)
        shell.write(b"\x15")
        type_text(b"ask:question", b"ask: question")
        shell.write(b"\x15")
        shell.run_command(b"cjshopt agent-mode off")
        type_text(b"@@off", b"@@off")
        shell.write(b"\x15")
    case = root / "longer"
    case.mkdir()
    config = ("cjshopt agent-mode session wide --protocol acp --command false "
              "--trigger-prefix '@@@' --key alt-g --review-key alt-v\n")
    with fixture(binary, case, config=config) as (shell, gate):
        for text, shown in [(b"@@@wide", b"@@@ wide"), (b"@@short", b"@@ short")]:
            start = len(shell.output)
            shell.write(text)
            shell.wait_for_normalized(shown, start=start)
            shell.write(b"\x15")
        assert not (case / "server.pid").exists()


def check_codex_commands(binary, root):
    (root / "hold-start").touch()
    with fixture(binary, root) as (shell, gate):
        ask(shell, b"@@ /quit", b"The session does not run.")
        shell.write(b"\x15")
        ask(shell, b"@@ /status", b"The session does not run. Your next message starts it.")
        assert not (root / "server.pid").exists()
        (root / "hold-start").unlink()
        ask(shell, b"@@ hello", b"received turn 1")
        complete_turn(shell, gate)
        # The protocol has no list of the commands in the native interface.
        for command in (b"/compact", b"/review", b"/goal", b"/permissions"):
            ask(shell, b"@@ " + command, b"Unknown command " + command + b".")
            shell.write(b"\x15")
        assert methods(root).count("turn/start") == 1

        # A resumed conversation can have a goal. The server then starts turns, and the user can
        # add to them or interrupt them.
        start = len(shell.output)
        gate.write(b"N")
        shell.wait_for_normalized(b"goal continues", start=start)
        text = normalize_terminal_output(bytes(shell.output[start:]))
        assert text.count(b"Goal active: fix the [b]tests[/]") == 1, text
        assert "• Compacted the conversation".encode() in text, text
        ask(shell, b"@@ next", b"steered")
        shell.write(CTRL_C)
        shell.wait_for_normalized(b"interrupt ack", start=start)
        assert wait_for_request(shell, root, "turn/interrupt")["turnId"] == "goal-turn"
        gate.write(b"i")
        shell.wait_for_normalized(b"Turn interrupted.", start=start)
        # The server continues an active goal, so a new conversation needs another server.
        server = (root / "server.pid").read_text()
        ask(shell, b"@@ /new", b"Started a new conversation.")
        assert (root / "server.pid").read_text() != server
        start = len(shell.output)
        gate.write(b"NG")
        shell.wait_for_normalized(b"Goal budget limited: fix the", start=start)
        complete_turn(shell, gate)
        text = ask(shell, b"@@ /status", b"Goal budget limited: fix the")
        assert b"idle in" in text and b"ID fixture-thread" in text, text
        server = (root / "server.pid").read_text()
        ask(shell, b"@@ /new", b"Started a new conversation.")
        assert (root / "server.pid").read_text() == server

        # A name that is not a command can be the start of a path.
        ask(shell, b"@@ /unknown thing", b"Unknown command /unknown.")
        shell.write(b"\x15")
        ask(shell, b"@@ /tmp has old files", b"received turn 1")
        complete_turn(shell, gate)
        ask(shell, b"@@ /demo-skill now", b"received turn 2")
        skill = dict(type="skill", name="demo-skill", path="/skills/demo/SKILL.md")
        assert wait_for_request(shell, root, "turn/start", 3)["input"] == [
            dict(type="text", text="$demo-skill now"), skill]
        complete_turn(shell, gate)
        ask(shell, b"@@ use $demo-skill: a$demo-skill $disabled-skill", b"received turn 3")
        assert wait_for_request(shell, root, "turn/start", 4)["input"][1:] == [skill]
        complete_turn(shell, gate)
        ask(shell, b"@@ /quit", b"Session ended.")
        assert (root / "eof").exists()
        shell.run_command(b"history -w saved")
        history = (root / "saved").read_text().splitlines()
        for line in ("hello", "/new", "/status", "/demo-skill now", "/quit"):
            assert "@@ " + line in history, (line, history)
        for line in ("/unknown thing", "/compact"):
            assert "@@ " + line not in history, (line, history)


def check_held_message(binary, root):
    """A message that can name a skill waits for the list of skills."""
    (root / "hold-skills").touch()
    with fixture(binary, root) as (shell, gate):
        shell.enter_text(b"@@ run $demo-skill")
        wait_for_request(shell, root, "account/rateLimits/read")
        shell.run_command(b"true")
        assert "turn/start" not in methods(root)
        gate.write(b"S")
        shell.wait_for_normalized(b"received turn 1")
        assert len(wait_for_request(shell, root, "turn/start")["input"]) == 2
    case = root / "wrong"
    case.mkdir()
    (case / "hold-skills").touch()
    with fixture(binary, case) as (shell, gate):
        shell.enter_text(b"@@ /missing")
        wait_for_request(shell, case, "account/rateLimits/read")
        gate.write(b"S")
        shell.wait_for_normalized(b"Unknown command /missing.")
        start = len(shell.output)
        shell.write(REVIEW)
        shell.wait_for_normalized(b"@@ /missing", start=start)
        shell.write(b"\x15")
    case = root / "old"
    case.mkdir()
    (case / "old-server").touch()
    with fixture(binary, case) as (shell, gate):
        # An older server has no lists. The user can still send messages and select a model.
        ask(shell, b"@@ costs $demo-skill", b"received turn 1")
        complete_turn(shell, gate)
        ask(shell, b"@@ /model", b"Type the value after /model.")
        ask(shell, b"@@ /model tiny", b"Model: tiny.")
        ask(shell, b"@@ next", b"received turn 2")
        assert wait_for_request(shell, case, "turn/start", 2)["model"] == "tiny"


def check_codex_settings(binary, root):
    with fixture(binary, root) as (shell, gate):
        # The first message can be a setting.
        ask(shell, b"@@ /effort HIGH", b"Effort: high. Your next message applies this setting.")
        start = len(shell.output)
        shell.enter_text(b"@@ /model")
        shell.wait_for_normalized(b"model: ", start=start)
        shell.wait_for_normalized(b"small", start=start)
        text = normalize_terminal_output(bytes(shell.output[start:]))
        assert re.search("auto.*current · Auto: The auto model".encode(), text), text
        assert b"secret" not in text
        shell.write(DOWN + b"\r")
        shell.wait_for_normalized("Model: tiny · Effort: low. Your next message".encode(), start=start)
        ask(shell, b"@@ /effort high", b"The harness does not offer high.")
        ask(shell, b"@@ /model nothing", b"does not offer nothing.")
        # The server does not have the settings yet, so the rows show the earlier ones.
        text = ask(shell, b"@@ /status", b"ID fixture-thread")
        assert b"Model auto" in text, text
        assert "Next message: model tiny · effort low".encode() in text, text
        ask(shell, b"@@ go", b"received turn 1")
        params = wait_for_request(shell, root, "turn/start")
        assert (params["model"], params["effort"]) == ("tiny", "low")
        # The user can select a setting during a turn. The server receives each setting one time.
        ask(shell, b"@@ /model small", b"Model: small.")
        complete_turn(shell, gate)
        ask(shell, b"@@ again", b"received turn 2")
        params = wait_for_request(shell, root, "turn/start", 2)
        assert params["model"] == "small" and "effort" not in params
        complete_turn(shell, gate)
        ask(shell, b"@@ third", b"received turn 3")
        params = wait_for_request(shell, root, "turn/start", 3)
        assert "model" not in params and "effort" not in params
        complete_turn(shell, gate)
        # A new conversation keeps the settings that the user selected.
        ask(shell, b"@@ /effort high", b"Effort: high.")
        server = (root / "server.pid").read_text()
        ask(shell, b"@@ /new", b"Started a new conversation.")
        assert (root / "server.pid").read_text() == server
        assert wait_for_request(shell, root, "thread/start", 2)["model"] == "small"
        ask(shell, b"@@ fresh", b"received turn 4")
        params = wait_for_request(shell, root, "turn/start", 4)
        assert params["effort"] == "high" and "model" not in params
        ask(shell, b"@@ /new", b"Interrupt or finish the current turn")
        shell.write(b"\x15")
        complete_turn(shell, gate)
        # A conversation in another directory needs another server.
        (root / "sub").mkdir()
        shell.run_command(b"cd sub")
        shell.enter_text(b"@@ /clear")
        shell.wait_for_file(str(root / "eof"))


def acp_options():
    return dict(
        configOptions=[
            dict(id="model", category="model", type="select", currentValue="lab/auto", options=[
                dict(group="lab", name="Lab", options=[
                    dict(value="lab/auto", name="Auto"),
                    dict(value="lab/small", name="Small", description="A [b]small[/] model")])]),
            dict(id="depth", category="thought_level", type="select", currentValue="low", options=[
                dict(value="low", name="Low"), dict(value="high", name="High"),
                dict(value="broken", name="Broken")]),
            dict(id="style", type="select", currentValue="plain", options=[
                dict(value="plain", name="Plain"), dict(value="brief", name="Brief")])],
        modes=dict(currentModeId="build", availableModes=[
            dict(id="build", name="Build"), dict(id="plan", name="Plan", description="Edit nothing")]))


def check_completion(binary, root):
    (root / "hold-skills").touch()
    (root / "notes.txt").touch()
    with fixture(binary, root, color=True) as (shell, gate):
        def complete(text, *shown):
            start = len(shell.output)
            shell.write(text + b"\t")
            for label in shown:
                shell.wait_for_normalized(label, start=start)
            return normalize_terminal_output(bytes(shell.output[start:]))

        # A preview of a completion must not start the server.
        shell.write(b"@@/")
        shell.wait_for_normalized(b"@@ /new")
        shell.pump(0.3)
        assert not (root / "server.pid").exists()
        text = complete(b"", b"/resume (Choose a saved session")
        assert b"/compact" not in text, text
        shell.wait_for_file(str(root / "server.pid"))
        assert b"demo-skill" not in normalize_terminal_output(bytes(shell.output))
        # The menu adds the names after the server lists them.
        wait_for_request(shell, root, "skills/list")
        start = len(shell.output)
        gate.write(b"S")
        shell.wait_for_normalized(b"/demo-skill (Show [red]a demo[/])", start=start)
        start = len(shell.output)
        shell.write(b"skill")
        shell.wait_for_normalized(b"@@ /skill\n", start=start)
        shell.wait_for_normalized(b"/demo-skill (Show [red]a demo[/])", start=start)
        assert b"disabled-skill" not in shell.output
        shell.write(b"\r")
        shell.wait_for_normalized(b"@@ /demo-skill ", start=start)
        assert "thread/start" in methods(root) and "turn/start" not in methods(root)
        shell.write(b"now\r")
        shell.wait_for_normalized(b"received turn 1", start=start)
        assert wait_for_request(shell, root, "turn/start")["input"][0]["text"] == "$demo-skill now"
        shell.run_command(b"history -w saved")
        assert "@@ /demo-skill now" in (root / "saved").read_text().splitlines()
        complete_turn(shell, gate)

        text = complete(b"@@/mod", b"@@ /model ")
        assert b"Completions" not in text, text
        text = complete(b"", b"small (Small: The small model)")
        assert b"secret" not in text and re.search(rb"auto \(current . Auto", text.replace(
            "·".encode(), b".")), text
        shell.write(b"tin\r\r")
        shell.wait_for_normalized("Model: tiny · Effort: low".encode())
        for text, shown in [(b"@@ use $dem", b"@@ use $demo-skill "),
                            (b"@@ read @not", b"@@ read @notes.txt "),
                            (b"@@ read not", b"@@ read notes.txt "),
                            (b"@@ /tm", b"@@ /tmp/")]:
            complete(text, shown)
            shell.write(ESCAPE)
            shell.write(b"\x15")
        # A command that the session knows has its own style.
        for text, known in [(b"@@ /status ", True), (b"@@ /demo-skill ", True),
                            (b"@@ /missing ", False), (b"/status ", False)]:
            start = len(shell.output)
            shell.paste(text)
            shell.wait_for_normalized(text, start=start)
            shell.pump(0.1)
            assert (b"38;2;255;121;198m" in shell.output[start:]) == known, (text, shell.output[start:])
            shell.write(b"\x15")
    case = root / "late"
    case.mkdir()
    (case / "hold-skills").touch()
    (case / "notes.txt").touch()
    with fixture(binary, case) as (shell, gate):
        # The list arrives after the word. The only match completes, and nothing follows it.
        shell.write(b"@@ /skill\t")
        shell.wait_for_normalized(b"Loading completion options...")
        wait_for_request(shell, case, "skills/list")
        gate.write(b"S")
        shell.wait_for_normalized(b"@@ /demo-skill ")
        shell.write(b"now\r")
        shell.wait_for_normalized(b"received turn 1")
        assert wait_for_request(shell, case, "turn/start")["input"][0]["text"] == "$demo-skill now"
    case = root / "acp"
    case.mkdir()
    (case / "hold-commands").touch()
    (case / "options.json").write_text(json.dumps(acp_options()))
    with fixture(binary, case, protocol="acp") as (shell, gate):
        start = len(shell.output)
        shell.write(b"@@ /\t")
        shell.wait_for_normalized(b"/resume (Choose a saved session", start=start)
        gate.write(b"S")
        shell.wait_for_normalized(b"/style (Change this setting. Now: plain)", start=start)
        shell.write(b"te")
        shell.wait_for_normalized(b"/test (Run a [red]test[/] (test name))", start=start)
        text = normalize_terminal_output(bytes(shell.output[start:]))
        assert b"two words" not in text, text
        shell.write(b"\r")
        shell.wait_for_normalized(b"@@ /test ", start=start)
        shell.write(b"\x15")
        start = len(shell.output)
        shell.write(b"@@ /model small\t")
        shell.wait_for_normalized(b"@@ /model lab/small ", start=start)
        shell.write(b"\r")
        shell.wait_for_normalized(b"Model: lab/small", start=start)
        assert "session/prompt" not in methods(case)


def check_warm_start(binary, root):
    """The completion key starts the server. The user does not have to wait for it."""
    os.mkfifo(root / "hold-thread")
    with fixture(binary, root, options="--resume fixture-thread") as (shell, gate):
        shell.write(b"@@ /\t")
        shell.wait_for_normalized(b"/resume (")
        shell.write(ESCAPE)
        shell.write(b"\x15")
        shell.wait_for_normalized(b"Resumed: Saved question")
        # The first new conversation opens while the user types.
        shell.enter_text(b"@@ /new")
        shell.enter_text(b"@@ first message")
        ask(shell, b"@@ second message", b"busy")
        shell.write(b"\x15")
        assert "turn/start" not in methods(root)
        release(root / "hold-thread")
        shell.wait_for_normalized(b"received turn 1")
        output = normalize_terminal_output(bytes(shell.output))
        assert output.index(b"Started a new conversation.") < output.index(b"received turn 1")
        assert wait_for_request(shell, root, "turn/start")["input"][0]["text"] == "first message"
        complete_turn(shell, gate)
        assert methods(root).count("initialize") == 1
    case = root / "exit"
    case.mkdir()
    (case / "hold-start").touch()
    with fixture(binary, case) as (shell, gate):
        shell.write(b"@@ /\t")
        shell.wait_for_normalized(b"/resume (")
        shell.write(ESCAPE)
        shell.write(b"\x15")
        shell.wait_for_normalized(b"Starting [")
        # A server without a request does not have a turn to interrupt.
        start = len(shell.output)
        shell.write(CTRL_C)
        shell.wait_for_next_prompt(start, cancelled=True)
        shell.run_command(b"cjshopt agent-mode interrupt")
        shell.wait_for_normalized(b"No turn accepts an interrupt", start=start)
        shell.enter_text(b"exit 7")
        assert wait_for_exit(shell) == 7
    case = root / "login"
    case.mkdir()
    (case / "no-login").touch()
    (case / "early-commands").touch()
    with fixture(binary, case, protocol="acp") as (shell, gate):
        ask(shell, b"@@ hello", b"Session lost.")
        (case / "no-login").unlink()
        start = len(shell.output)
        shell.write(REVIEW)
        shell.wait_for_normalized(b"@@ hello", start=start)
        # The user can send the message again. No command is necessary after a failed start.
        shell.write(b"\r")
        shell.wait_for_normalized(b"ACP got hello", start=start)
        start = len(shell.output)
        shell.write(b"@@ /rev\t")
        shell.wait_for_normalized(b"@@ /review ", start=start)
        shell.write(b"\x15")


def check_open_sessions(binary, root):
    """An idle session keeps its status row until the user leaves it."""
    other = root / "other"
    other.mkdir()
    os.mkfifo(other / "gate")
    server = shlex.join([sys.executable, str(Path(__file__).resolve()), "--acp", str(other)])
    config = (f"cjshopt agent-mode session open --protocol acp --command {shlex.quote(server)} "
              "--trigger-prefix 'ai ' --key alt-g --review-key alt-v\n")
    with fixture(binary, root, name="work", config=config) as (shell, gate), \
            open(other / "gate", "r+b", buffering=0) as other_gate:
        # The completion key opens an ACP conversation, but the user did not send a message.
        shell.write(b"ai /\t")
        shell.wait_for_normalized(b"/review (")
        shell.write(ESCAPE)
        shell.write(b"\x15")
        assert idle_row(shell) == ""
        assert "session/new" in methods(other)
        shell.enter_text(b"ai hello")
        shell.wait_for_normalized(b"ACP got hello")
        start = len(shell.output)
        other_gate.write(b"f")
        wait_for_usage(shell, start)
        assert idle_row(shell) == "Model auto · Effort default  ai /quit to leave"
        shell.enter_text(b"@@ hello")
        shell.wait_for_normalized(b"received turn 1")
        start = len(shell.output)
        gate.write(b"f")
        wait_for_usage(shell, start)
        # Each open session has a row with its own name and prefix.
        assert idle_row(shell).startswith("work: Model auto"), idle_row(shell)
        start = len(shell.output)
        shell.run_command(b"true")
        shell.wait_for_normalized(b"\nopen: Model auto", start=start)
        shell.wait_for_normalized(b"  ai /quit to leave\nwork: Model auto", start=start)
        ask(shell, b"@@ /new", b"Started a new conversation.")
        assert idle_row(shell).startswith("work: Model auto"), idle_row(shell)
        ask(shell, b"@@ /quit", b"[work] Session ended.")
        assert idle_row(shell) == "Model auto · Effort default  ai /quit to leave"
        ask(shell, b"ai /quit", b"[open] Session ended.")
        assert idle_row(shell) == ""


def check_acp_settings(binary, root):
    (root / "options.json").write_text(json.dumps(acp_options()))
    with fixture(binary, root, protocol="acp", options="--model lab/small") as (shell, gate):
        ask(shell, b"@@ hello", b"ACP got hello")
        assert wait_for_request(shell, root, "session/set_config_option") == dict(
            sessionId="acp-fixture", configId="model", value="lab/small")
        assert usage_fields(shell, root) == "Model lab/small · Effort low · Mode build"
        # The user can change a setting while the harness works.
        ask(shell, b"@@ /mode plan", b"Mode: plan")
        assert wait_for_request(shell, root, "session/set_mode")["modeId"] == "plan"
        complete_turn(shell, gate)
        start = len(shell.output)
        shell.enter_text(b"@@ /effort")
        shell.wait_for_normalized(b"effort: ", start=start)
        shell.write(DOWN + b"\r")
        shell.wait_for_normalized(b"Effort: high", start=start)
        assert wait_for_request(shell, root, "session/set_config_option", 2)["configId"] == "depth"
        ask(shell, b"@@ /effort broken", b"The harness rejected /effort broken: Not [b]now")
        ask(shell, b"@@ /style brief", b"Style: brief")
        assert usage_fields(shell, root) == "Model lab/small · Effort high · Mode plan"
        text = ask(shell, b"@@ /status", b"ID acp-fixture")
        assert b"/style brief" in text, text
        # The harness receives its own commands and the commands that cjsh does not know.
        for command in (b"/test one", b"/compact"):
            ask(shell, b"@@ " + command, b"ACP got " + command)
            complete_turn(shell, gate)
        # A new conversation gets the selected settings again.
        saved = acp_options()
        saved["configOptions"].pop()
        (root / "options.json").write_text(json.dumps(saved))
        ask(shell, b"@@ /new", b"Started a new conversation.")
        assert methods(root).count("session/new") == 2
        ask(shell, b"@@ again", b"ACP got again")
        start = len(shell.output)
        gate.write(b"m")
        shell.wait_for_normalized(b"Mode plan", start=start)


def check_new_applies_settings(binary, root):
    (root / "options.json").write_text(json.dumps(acp_options()))
    with fixture(binary, root, protocol="acp") as (shell, gate):
        for command, notice in ((b"/model lab/small", b"Model: lab/small"),
                                (b"/mode plan", b"Mode: plan"), (b"/style brief", b"Style: brief")):
            ask(shell, b"@@ " + command, notice)
            shell.run_command(b"true")
        # The next server starts with other values, and it does not offer one of them.
        saved = acp_options()
        saved["configOptions"].pop()
        (root / "options.json").write_text(json.dumps(saved))
        (root / "sub").mkdir()
        before = len(requests(root))
        shell.run_command(b"cjshopt agent-mode status > state")
        os.kill(int((root / "server.pid").read_text()), signal.SIGKILL)
        shell.wait_for_normalized(b"Session lost")
        text = ask(shell, b"@@ /new", b"Started a new conversation.")
        assert b"The harness no longer offers /style brief." in text, text
        sent = [r["params"] for r in requests(root)[before:] if "set_" in r.get("method", "")]
        assert [r.get("value", r.get("modeId")) for r in sent] == ["lab/small", "plan"], sent


def check_history(binary, root):
    config = (f"cjshopt agent-mode set --command {executor()}\n"
              f"cjshopt agent-mode set --trigger-prefix 'ask:' --command {executor()}\n")
    with fixture(binary, root, config=config) as (shell, gate):
        for query, key in [(b"ask: typed", b"\r"), (b"one shot", b"\x1ba"),
                           (b"ask: direct", b"\x1ba")]:
            start = len(shell.output)
            shell.enter_text(query, key)
            shell.wait_for_normalized(b"fixture answer", start=start)
        shell.run_command(b"history -w before")
        history = (root / "before").read_text().splitlines()
        for line in ("ask: typed", "@ one shot", "ask: direct"):
            assert history.count(line) == 1, history
        shell.enter_text(b"@@ ")
        shell.enter_text(b"@@ by prefix")
        shell.wait_for_normalized(b"  received turn 1")
        shell.enter_text(b"by key", SEND)
        shell.wait_for_normalized(b"  steered")
        complete_turn(shell, gate)
        shell.enter_text(b"@@ no duplicate", SEND)
        shell.wait_for_normalized(b"  received turn 2")
        start = len(shell.output)
        complete_turn(shell, gate)
        shell.write(b"\x1b[A\r")
        shell.wait_for_normalized(b"  received turn 3", start=start)
        shell.enter_text(b"reject me", SEND)
        shell.wait_for_normalized(b"rejected the message")
        start = len(shell.output)
        shell.write(REVIEW)
        shell.wait_for_normalized(b"@@ reject me", start=start)
        shell.write(b"\x03")
        shell.run_command(b"history -w after")
        history = (root / "after").read_text().splitlines()
        assert [s for s in history if s.startswith("@@")] == [
            "@@ by prefix", "@@ by key", "@@ no duplicate"
        ], history
        assert [r["params"]["input"][0]["text"] for r in requests(root)
                if r.get("method") in ("turn/start", "turn/steer")] == [
                    "by prefix", "by key", "no duplicate", "no duplicate", "reject me"
                ]


def check_decisions(binary, root):
    with fixture(binary, root) as (shell, gate):
        shell.enter_text(b"@@ decisions")
        shell.wait_for_normalized(b"received turn 1")
        gate.write(b"a")
        shell.wait_for_normalized(b"printf safe")
        shell.wait_for_normalized(b"network")
        shell.wait_for_normalized(b"example.invalid")
        shell.wait_for_normalized(b"remote-fixture")
        shell.run_command(b"printf 'allow\\n'")
        shell.paste(b"printf 'draft\\n'")
        shell.write(REVIEW)
        shell.wait_for_normalized(b"Allow once")
        assert not responses(root)
        shell.write(DOWN * 2 + b"\r")
        shell.wait_for_normalized(b"to confirm")
        assert not responses(root)
        gate.write(b"u")
        shell.wait_for_normalized(b"second line")
        shell.write(REVIEW)
        shell.wait_for_normalized(b"reply to r1")
        assert responses(root) == {"r1": {"decision": "accept"}}
        shell.write(REVIEW + DOWN + b"\r")
        shell.wait_for_normalized(b"reply to 73")
        assert responses(root)[73] == {"permissions": {}, "scope": "turn"}
        shell.write(b"\r")
        shell.wait_for_normalized(b"\ndraft\n")
        gate.write(b"p")
        shell.wait_for_normalized(b"sample.txt")
        shell.wait_for_normalized(b"+approved")
        shell.write(REVIEW + DOWN + b"\r")
        shell.wait_for_normalized(b"reply to 74")
        assert responses(root)[74] == {"decision": "decline"}
        gate.write(b"q")
        shell.wait_for_normalized(b"Which color?")
        shell.write(REVIEW + DOWN * 2 + b"\r")
        shell.wait_for_normalized(b"reply to 75")
        assert responses(root)[75] == {"answers": {"color": {"answers": ["Green"]}}}


def check_cancel(binary, root):
    with fixture(binary, root) as (shell, gate):
        shell.enter_text(b"@@ cancel")
        shell.wait_for_normalized(b"received turn 1")
        shell.write(b"unused\x03")
        shell.run_command(b"cjshopt agent-mode status")
        shell.wait_for_normalized(b"running in")
        assert not any(r.get("method") == "turn/interrupt" for r in requests(root))
        gate.write(b"a")
        shell.wait_for_normalized(b"printf safe")
        shell.write(REVIEW)
        shell.wait_for_normalized(b"Allow once")
        gate.write(b"r")
        shell.wait_for_file(str(root / "resolved"))
        shell.write(DOWN * 2 + b"\r")
        shell.wait_for_normalized(b"no longer pending")
        assert not responses(root)
        shell.run_command(b"cjshopt agent-mode interrupt")
        shell.wait_for_normalized(b"interrupt ack")
        shell.wait_for_normalized(b"Interrupting [")
        assert b"Turn interrupted" not in shell.output
        gate.write(b"l")
        shell.wait_for_normalized(b"reply to late")
        assert responses(root)["late"]["decision"] in ("cancel", "decline")
        gate.write(b"i")
        shell.wait_for_normalized(b"Turn interrupted")
        shell.write(REVIEW)
        shell.wait_for_normalized(b"No request awaits review")
        shell.enter_text(b"@@ retained")
        shell.wait_for_normalized(b"received turn 2")
        shell.run_command(b"cjshopt agent-mode interrupt")
        shell.wait_for_normalized(b"did not accept the interrupt")
        shell.enter_text(b"too late", SEND)
        shell.wait_for_normalized(b"turn ended before")
        start = len(shell.output)
        shell.write(REVIEW)
        shell.wait_for_normalized(b"@@ too late", start=start)
        shell.write(b"\x15")
        shell.run_command(b"history -w saved")
        assert "@@ too late" not in (root / "saved").read_text().splitlines()
        methods = [r.get("method") for r in requests(root)]
        assert methods.count("thread/start") == 1 and methods.count("turn/start") == 2
        assert methods[-1] == "turn/steer"


CTRL_C = b"\x03"
ESCAPE = b"\x1b[27u"


def release(path):
    with open(path, "wb", buffering=0) as gate:
        gate.write(b"g")


def methods(root):
    return [r.get("method") for r in requests(root)]


def check_interrupt_key(binary, root):
    with fixture(binary, root) as (shell, gate):
        shell.enter_text(b"@@ interrupt")
        shell.wait_for_normalized(b"received turn 1")
        shell.wait_for_normalized(b"]  Ctrl+C to interrupt")
        # With text on the prompt, the key clears only that text.
        start = len(shell.output)
        shell.paste(b"half a command")
        shell.write(CTRL_C)
        shell.wait_for_next_prompt(start, cancelled=True)
        shell.run_command(b"true")
        assert "turn/interrupt" not in methods(root)
        shell.write(CTRL_C)
        shell.wait_for_normalized(b"Interrupting [")
        shell.wait_for_normalized(b"interrupt ack")
        assert methods(root).count("turn/interrupt") == 1
        # The harness decides when the turn ends. A second key press starts a new line.
        start = len(shell.output)
        shell.write(CTRL_C)
        shell.wait_for_normalized(b"has not confirmed the interrupt", start=start)
        assert methods(root).count("turn/interrupt") == 1
        start = len(shell.output)
        gate.write(b"i")
        shell.wait_for_normalized(b"Turn interrupted.", start=start)
        wait_for_usage(shell, start)
        shell.write(CTRL_C)
        shell.wait_for_next_prompt(start, cancelled=True)
        shell.run_command(b"set -o vi")
        for turn in (2, 3):
            shell.enter_text(b"@@ vi mode")
            shell.wait_for_normalized(b"received turn %d" % turn)
            shell.write(ESCAPE + CTRL_C)
            # The fixture refuses the interrupt of the second turn.
            shell.wait_for_normalized(b"did not accept" if turn == 2 else b"Interrupting [")
            if turn == 2:
                complete_turn(shell, gate)
        assert methods(root).count("turn/interrupt") == 3


def check_early_interrupt(binary, root):
    for stage in ("hold-thread", "hold-turn"):
        case = root / stage
        case.mkdir()
        os.mkfifo(case / stage)
        with fixture(binary, case) as (shell, gate):
            shell.enter_text(b"@@ too soon")
            shell.wait_for_normalized(b"Starting [")
            shell.wait_for_file(str(case / "requests"))
            shell.write(CTRL_C)
            shell.wait_for_normalized(b"Interrupting [")
            release(case / stage)
            if stage == "hold-turn":
                # cjsh sends the interrupt when the turn has an ID.
                shell.wait_for_normalized(b"interrupt ack")
                assert methods(case)[-1] == "turn/interrupt"
                continue
            shell.wait_for_normalized(b"to recover your draft")
            assert "turn/start" not in methods(case)
            start = len(shell.output)
            shell.write(REVIEW)
            shell.wait_for_normalized(b"@@ too soon", start=start)
            shell.write(b"\r")
            shell.wait_for_normalized(b"received turn 1", start=start)
            assert methods(case).count("thread/start") == 1


MARKDOWN = """# Result

Use **bold**, *care* and `git status`.

```python
def answer():
    return "yes"  # done
```

| Name | Count |
|------|------:|
| one | 1 |
| second | 20 |

- [cjsh](https://example.com/cjsh)
"""


def check_markdown(binary, root):
    for color in (True, False):
        case = root / str(color)
        case.mkdir()
        (case / "reply.md").write_text(MARKDOWN)
        with fixture(binary, case, color=color) as (shell, gate):
            shell.enter_text(b"@@ document")
            shell.wait_for_normalized(b"received turn 1")
            start = len(shell.output)
            gate.write(b"D")
            shell.wait_for_normalized(b"example.com/cjsh", start=start)
            complete_turn(shell, gate)
            output = bytes(shell.output[start:])
            text = normalize_terminal_output(output).decode()
            if not color:
                for line in MARKDOWN.splitlines():
                    assert line in text, (line, text)
                assert b"\x1b[1m" not in output and b"38;2;" not in output
                continue
            for row in ("Result", "Use bold, care and git status.", "  def answer():",
                        '      return "yes"  # done', "Name   │ Count", "one    │     1",
                        "second │    20", "- https://example.com/cjsh"):
                assert re.search(rf"(?: {{10}}|\d\d:\d\d:\d\d  ){re.escape(row)}\n", text), (row, text)
            # The status row shows the source of a line that is not complete.
            printed = re.sub(r"Writing reply \[.*", "", text)
            for source in ("**", "`", "# Result", "|"):
                assert source not in printed, (source, printed)
            assert re.search(rb"\x1b\[[0-9;]*1m[^\x1b]*bold", output), output
            # The keyword and the string have the colors of the syntax highlighter.
            assert re.search(rb"38;2;189;147;249m(?:\x1b\[1m)?def", output), output
            assert re.search(rb"38;2;241;250;140m[^\x1b]*\"yes\"", output), output


def saved_sessions(case, protocol):
    """Save three sessions of this directory and one session of another directory."""
    now = int(time.time())
    saved = []
    for name, age, cwd in [("older", 7200, case), ("foreign", 1, "/"), ("newest", 65, case),
                           ("yester", 90000, case)]:
        stamp = time.strftime("%Y-%m-%dT%H:%M:%S", time.gmtime(now - age))
        saved.append(
            dict(id=name, preview=f"Task {name}\nmore text", cwd=str(cwd), recencyAt=now - age)
            if protocol == "codex" else
            dict(sessionId=name, title=f"Task {name}", cwd=str(cwd), updatedAt=stamp + ".123Z"))
    (case / "saved.json").write_text(json.dumps(saved))


def check_saved_sessions(binary, root):
    for protocol in ("codex", "acp"):
        case = root / protocol
        case.mkdir()
        saved_sessions(case, protocol)
        codex = protocol == "codex"
        with fixture(binary, case, name="work", protocol=protocol) as (shell, gate):
            # Escape closes the menu and changes nothing.
            shell.run_command(b"cjshopt agent-mode resume")
            shell.wait_for_normalized(b"resume session:")
            shell.wait_for_normalized(b"yester")
            text = normalize_terminal_output(bytes(shell.output)).decode()
            rows = re.findall(r"Task (\w+).*?(\d+[mhd] \d+[smh]) ago", text)
            assert [name for name, _ in rows[:3]] == ["newest", "older", "yester"], rows
            assert rows[0][1].startswith("1m ") and rows[1][1] == "2h 0m" and rows[2][1] == "1d 1h"
            assert "foreign" not in text
            shell.write(ESCAPE)
            opening = ("thread/resume", "thread/start") if codex else ("session/load", "session/new")
            assert not set(opening) & set(methods(case))
            start = len(shell.output)
            shell.enter_text(b"@@ /resume")
            shell.wait_for_normalized(b"yester", start=start)
            shell.write(DOWN + b"\r")
            shell.wait_for_normalized(b"[work] Resumed: ", start=start)
            shell.wait_for_normalized(b"          > " + (b"Saved question" if codex else b"last question"),
                                      start=start)
            shell.wait_for_normalized(b"          - two" if codex else b"          last answer",
                                      start=start)
            assert methods(case).count("initialize") == 1
            # The restored session shows its usage at the idle prompt.
            usage = ("Model auto · Effort medium · Tokens 777" if codex else
                     "Model auto · Effort default · Context 700/8000 tokens")
            shell.wait_for_normalized(f"cjsh> \n{usage}".encode(), start=start)
            sent = requests(case)[-3 if codex else -1]["params"]
            assert sent["threadId" if codex else "sessionId"] == "older"
            start = len(shell.output)
            shell.enter_text(b"continue", SEND)
            shell.wait_for_normalized(b"received turn 1" if codex else b"ACP got continue", start=start)
            start = len(shell.output)
            shell.run_command(b"cjshopt agent-mode resume")
            shell.wait_for_normalized(b"finish the current turn", start=start)
            assert complete_turn(shell, gate) == usage
            # Another conversation needs another server process.
            start = len(shell.output)
            shell.run_command(b"cjshopt agent-mode resume")
            shell.wait_for_normalized(b"current session", start=start)
            shell.write(b"\r")
            shell.wait_for_normalized(b"[work] Resumed: ", start=start)
            assert methods(case).count("initialize") == 2 and (case / "eof").exists()
            shell.enter_text(b"and here", SEND)
            shell.wait_for_normalized(b"received turn 1" if codex else b"ACP got and here", start=start)
            sent = requests(case)[-1]["params"]
            assert sent["threadId" if codex else "sessionId"] == "newest"
            complete_turn(shell, gate)
            start = len(shell.output)
            shell.run_command(b"cjshopt agent-mode resume --id yester")
            shell.wait_for_normalized(b"[work] Resumed: ", start=start)
            shell.run_command(b"cjshopt agent-mode status > status")
            assert "ID yester" in (case / "status").read_text()
            (case / "refuse-list").touch()
            start = len(shell.output)
            shell.run_command(b"cjshopt agent-mode resume")
            shell.wait_for_normalized(b"cannot list saved sessions", start=start)
            shell.enter_text(b"still open", SEND)
            shell.wait_for_normalized(b"received turn 1" if codex else b"ACP got still open", start=start)


def check_resume_options(binary, root):
    saved_sessions(root, "codex")
    with fixture(binary, root) as (shell, gate):
        for arguments, message in [
            (b"unknown", b"No session has the name 'unknown'"), (b"codex work", b"Supply one session name"),
            (b"--id", b"Supply one session ID"), (b"--id a --id b", b"Supply one session ID"),
        ]:
            start = len(shell.output)
            shell.run_command(b"cjshopt agent-mode resume " + arguments)
            shell.wait_for_normalized(message, start=start)
        assert not (root / "server.pid").exists()
        # A list that arrives while the user types must not open a menu.
        os.mkfifo(root / "hold-list")
        shell.run_command(b"cjshopt agent-mode resume")
        shell.wait_for_normalized(b"Listing sessions [")
        shell.paste(b"printf kept > draft")
        release(root / "hold-list")
        shell.wait_for_normalized(b"Press alt-v to choose a saved session.")
        assert b"resume session:" not in shell.output
        start = len(shell.output)
        shell.write(REVIEW)
        shell.wait_for_normalized(b"resume session:", start=start)
        shell.write(ESCAPE + b"\r")
        shell.wait_for_next_prompt(start)
        assert (root / "draft").read_text() == "kept"
        # Ctrl+C ends the wait for the list.
        start = len(shell.output)
        shell.run_command(b"cjshopt agent-mode resume")
        shell.wait_for_normalized(b"Listing sessions [", start=start)
        shell.write(CTRL_C)
        shell.wait_for_normalized(b"Interrupting [", start=start)
        idle = len(shell.output)
        release(root / "hold-list")
        (root / "hold-list").unlink()
        shell.wait_for_normalized(b"complete: tab", start=idle)
        shell.enter_text(b"@@ start here")
        shell.wait_for_normalized(b"received turn 1", start=start)
        assert b"resume session:" not in normalize_terminal_output(bytes(shell.output[start:]))
        complete_turn(shell, gate)
        (root / "saved.json").write_text("[]")
        shell.run_command(b"cjshopt agent-mode resume")
        shell.wait_for_normalized(b"no saved session in this directory")
        start = len(shell.output)
        shell.run_command(b"mkdir next && cd next && cjshopt agent-mode resume")
        shell.wait_for_normalized(b"The session uses another directory.", start=start)


def check_several_sessions(binary, root):
    other = root / "other"
    other.mkdir()
    os.mkfifo(other / "gate")
    server = shlex.join([sys.executable, str(Path(__file__).resolve()), "--acp", str(other)])
    config = (f"cjshopt agent-mode session open --protocol acp --command {shlex.quote(server)} "
              "--trigger-prefix '@o' --key alt-g --review-key alt-v --steer\n")
    with fixture(binary, root, name="work", config=config) as (shell, gate), \
            open(other / "gate", "r+b", buffering=0) as other_gate:
        for command, message in [
            (b"session third --protocol acp --command x --trigger-prefix @o --key alt-g --review-key alt-v",
             b"Session 'open' uses this prefix."),
            (b"session third --protocol acp --command x --trigger-prefix @3 --key alt-v --review-key alt-g",
             b"for another purpose"),
            (b"resume", b"Supply a session name"), (b"stop third", b"No session has the name 'third'"),
            (b"interrupt", b"No turn accepts an interrupt"),
        ]:
            start = len(shell.output)
            shell.run_command(b"cjshopt agent-mode " + command)
            shell.wait_for_normalized(message, start=start)
        # The first configured session receives the first message without a prefix.
        shell.enter_text(b"alpha", SEND)
        shell.wait_for_normalized(b"  ACP got alpha")
        assert b"[open]" not in shell.output
        start = len(shell.output)
        shell.enter_text(b"@@ beta")
        shell.wait_for_normalized(b"received turn 1", start=start)
        text = normalize_terminal_output(bytes(shell.output[start:]))
        assert re.search(rb"\[work\]\n\d\d:\d\d:\d\d  received turn 1\n", text), text[-400:]
        shell.wait_for_normalized(b"\nwork: Model auto", start=start)
        shell.wait_for_normalized(b"\nopen: Model auto", start=start)
        # Only the session that Ctrl+C interrupts shows the key.
        shell.wait_for_normalized(b"\nwork: Writing reply [1s]  Ctrl+C to interrupt\n", start=start)
        start = len(shell.output)
        shell.wait_for_normalized(b"\nopen: Writing reply [", start=start)
        assert not re.search(rb"open: Writing reply \[\d+s\]  Ctrl",
                             normalize_terminal_output(bytes(shell.output[start:])))
        start = len(shell.output)
        other_gate.write(b"d")
        shell.wait_for_normalized("[open]\n  • Edited sample.txt\n".encode(), start=start)
        shell.wait_for_normalized(b"Keep this indent", start=start)
        text = normalize_terminal_output(bytes(shell.output[start:]))
        assert text.count(b"[open]\n") == 1, text
        # The send key continues the session that the user used last. A prefix selects a session.
        shell.enter_text(b"more", SEND)
        shell.wait_for_normalized(b"steered", start=start)
        assert requests(root)[-1]["method"] == "turn/steer"
        shell.enter_text(b"@osteer it", SEND)
        shell.wait_for_normalized(b"ACP steered", start=start)
        # The review key opens the oldest request first.
        gate.write(b"a")
        shell.wait_for_normalized(b"Permissions for this turn", start=start)
        other_gate.write(b"a")
        shell.wait_for_normalized(b"test edit", start=start)
        for reply in (b"reply to r1", b"reply to 73", b"permission reply"):
            shell.write(REVIEW + DOWN + b"\r")
            shell.wait_for_normalized(reply, start=start)
        # Ctrl+C interrupts one session at a time, and the last used session is first.
        start = len(shell.output)
        shell.write(CTRL_C)
        shell.wait_for_normalized(b"[open] Turn interrupted.", start=start)
        assert "turn/interrupt" not in methods(root)
        shell.write(CTRL_C)
        shell.wait_for_normalized(b"work: Interrupting [", start=start)
        gate.write(b"i")
        shell.wait_for_normalized(b"[work] Turn interrupted.", start=start)
        shell.run_command(b"cjshopt agent-mode stop open")
        assert (other / "eof").exists() and not (root / "eof").exists()
        shell.run_command(b"cjshopt agent-mode status > status")
        status = (root / "status").read_text()
        assert "Session: open  stopped" in status and "Session: work  idle" in status, status
        # A subshell must not hold the pipes of a server or control a session.
        shell.run_command(b"(cjshopt agent-mode stop; cjshopt agent-mode status > inner)")
        assert not (root / "eof").exists()
        shell.run_command(b"cjshopt agent-mode session work off")
        assert (root / "eof").exists()
        start = len(shell.output)
        shell.enter_text(b"@o gamma", SEND)
        shell.wait_for_normalized(b"ACP got gamma", start=start)
        os.kill(int((other / "server.pid").read_text()), 0)
        shell.run_command(b"cjshopt agent-mode session off")
        shell.run_command(b"cjshopt agent-mode status > status")
        assert "Session:" not in (root / "status").read_text()


def check_scope(binary, root):
    with fixture(binary, root) as (shell, gate):
        shell.enter_text(b"@@ decisions")
        shell.wait_for_normalized(b"received turn 1")
        gate.write(b"p")
        shell.wait_for_normalized(b"sample.txt")
        shell.write(REVIEW + DOWN * 2 + b"\r")
        shell.wait_for_normalized(b"to confirm")
        gate.write(b"c")
        shell.wait_for_normalized(b"reply to 74")
        shell.write(REVIEW)
        shell.wait_for_normalized(b"No request awaits review")
        assert responses(root)[74] == {"decision": "cancel"}
        gate.write(b"v")
        shell.wait_for_normalized(b"reply to item/permissions/requestApproval")
        replies = responses(root)
        for method in ("execCommandApproval", "applyPatchApproval"):
            assert replies[method] == {"decision": "abort"}
        for method in ("item/fileChange/requestApproval", "item/commandExecution/requestApproval"):
            assert replies[method] == {"decision": "cancel"}
        assert replies["item/tool/call"]["success"] is False
        assert replies["mcpServer/elicitation/request"] == {"action": "decline"}
        assert replies["item/tool/requestUserInput"] == {"answers": {}}
        assert replies["item/permissions/requestApproval"] == {"permissions": {}, "scope": "turn"}
        assert b"Secret?" not in shell.output


def check_pasted_keys(binary, root):
    with fixture(binary, root) as (shell, gate):
        shell.enter_text(b"@@ check permissions")
        shell.wait_for_normalized(b"received turn 1")
        gate.write(b"a")
        shell.wait_for_normalized(b"printf safe")
        shell.write(REVIEW + DOWN * 2 + b"\r")
        shell.wait_for_normalized(b"to confirm")
        shell.paste(REVIEW)
        shell.write(b"\x15")
        start = len(shell.output)
        shell.write(REVIEW)
        shell.wait_for_normalized(b"Allow once", start=start)
        assert not responses(root)
        shell.write(DOWN + b"\r")
        shell.wait_for_normalized(b"reply to r1")
        assert responses(root)["r1"] == {"decision": "decline"}


def check_resume(binary, root):
    with fixture(binary, root, options="--resume fixture-thread") as (shell, gate):
        shell.enter_text(b"@@ resume explicitly")
        shell.wait_for_normalized(b"received turn 1")
        assert usage_fields(shell, root) == "Model auto · Effort medium · Tokens 777"
        assert [r["method"] for r in requests(root)] == [
            "initialize", "initialized", "thread/read", "thread/resume",
            "account/rateLimits/read", "thread/turns/list", "turn/start"]
        shell.run_command(b"cjshopt agent-mode stop")
        start = len(shell.output)
        shell.enter_text(b"@@ fresh")
        shell.wait_for_normalized(b"received turn 1", start=start)
        assert [r["method"] for r in requests(root)][-3:] == [
            "thread/start", "account/rateLimits/read", "turn/start"]


def check_mismatch(binary, root):
    with fixture(binary, root, options="--resume other-directory",
                 config="cjshopt status-line off\n") as (shell, gate):
        shell.enter_text(b"@@ keep local")
        shell.wait_for_normalized(b"different directory")
        shell.wait_for_normalized(b"to recover your draft")
        assert [r["method"] for r in requests(root)] == [
            "initialize", "initialized", "thread/read"]
        assert "keep local" not in (root / "requests").read_text()
        start = len(shell.output)
        shell.write(REVIEW)
        shell.wait_for_normalized(b"@@ keep local", start=start)
        shell.write(b"\x15")
        shell.run_command(b"history -w saved")
        assert "keep local" not in (root / "saved").read_text()

        shell.run_command(b"cjshopt agent-mode stop")
        local = (b"cjshopt agent-mode session local --protocol codex --command ./missing "
                 b"--trigger-prefix @@ --key alt-g --review-key alt-v")
        shell.run_command(local)
        shell.wait_for_normalized(b"Session 'codex' uses this prefix.")
        shell.run_command(b"cjshopt agent-mode session codex off")
        shell.run_command(local)
        shell.enter_text(b"printf intact > draft", SEND)
        shell.wait_for_normalized(b"could not start the agent")
        start = len(shell.output)
        shell.write(b"\r")
        shell.wait_for_next_prompt(start)
        assert (root / "draft").read_text() == "intact"


def check_disabled(binary, root):
    options = "--key F3 --trigger-prefix 'talk:' --review-key F4"
    with fixture(binary, root, flags=("--no-agent",), controls=options) as (shell, gate):
        shell.run_command(b"talk: printf disabled")
        assert not (root / "server.pid").exists()
        shell.run_command(b"cjshopt agent-mode on")
        shell.enter_text(b"talk: literal ! $((3+2))")
        shell.wait_for_normalized(b"received turn 1")
        assert requests(root)[-1]["params"]["input"][0]["text"] == "literal ! $((3+2))"
        shell.enter_text(b"using F3", b"\x1bOR")
        shell.wait_for_normalized(b"steered")
        gate.write(b"a")
        shell.wait_for_normalized(b"printf safe")
        shell.write(b"\x1bOS" + DOWN + b"\r")
        shell.wait_for_normalized(b"reply to r1")
        assert responses(root)["r1"] == {"decision": "decline"}
        shell.run_command(b"history -w after")
        assert "talk: using F3" in (root / "after").read_text().splitlines()
        shell.run_command(b"cjshopt agent-mode off")
        assert (root / "eof").exists()


def begin_paste(shell, text):
    # Observe the queued bytes before the editor reads them. An empty queue alone
    # cannot distinguish delivery to the editor from a pending PTY write.
    slave = os.open(shell.slave_name, os.O_RDONLY | os.O_NOCTTY)
    pid = shell.process.pid
    try:
        deadline = time.monotonic() + 4
        os.kill(pid, signal.SIGSTOP)
        try:
            while not os.waitpid(pid, os.WUNTRACED | os.WNOHANG)[0]:
                assert time.monotonic() < deadline, "The editor did not stop."
                shell.pump()
            shell.write(b"\x1b[200~" + text)
            assert select.select([slave], [], [], 4)[0], "The PTY did not queue the paste."
        finally:
            os.kill(pid, signal.SIGCONT)
        while select.select([slave], [], [], 0)[0]:
            assert time.monotonic() < deadline, "The editor did not read the paste."
            shell.pump()
    finally:
        os.close(slave)


def check_editing(binary, root):
    with fixture(binary, root) as (shell, gate):
        shell.enter_text(b"@@ unicode")
        shell.wait_for_normalized(b"received turn 1")
        start = len(shell.output)
        text = "猫α" * 15
        begin_paste(shell, b"printf '%s\\n' '" + text.encode())
        gate.write(b"o")
        shell.wait_for_file(str(root / "resolved"))
        assert b"visible update" not in shell.output[start:]
        shell.write(b"'\x1b[201~")
        shell.wait_for_normalized(b"visible update", start=start)
        fcntl.ioctl(shell.master_fd, termios.TIOCSWINSZ, struct.pack("HHHH", 30, 38, 0, 0))
        os.kill(shell.process.pid, signal.SIGWINCH)
        shell.write(b"\x1b[D!")
        shell.wait_for_normalized(b"!", start=start)
        gate.write(b"u")
        shell.wait_for_normalized(b"second line", start=start)
        shell.write(b"\x1a\r")
        shell.wait_for_normalized(b"\n" + text.encode() + b"\n", start=start)
        output = normalize_terminal_output(bytes(shell.output[start:]))
        for message in (b"  visible update", b"  first line", b"  second line"):
            assert output.count(message) == 1


def check_search_recall(binary, root):
    with fixture(binary, root) as (shell, gate):
        shell.enter_text(b"@@ recall $(touch should-not-exist)")
        shell.wait_for_normalized(b"received turn 1")
        complete_turn(shell, gate)
        start = len(shell.output)
        shell.write(b"\x12")
        shell.wait_for_normalized(b"history search:", start=start)
        shell.write(b"recall" + DOWN + b"\r")
        shell.wait_for_normalized(b"received turn 2", start=start)
        assert not (root / "should-not-exist").exists()
        assert requests(root)[-1]["params"]["input"][0]["text"] == "recall $(touch should-not-exist)"


def check_literal_editing(binary, root):
    with fixture(binary, root, config="abbr shortword=expanded\n") as (shell, gate):
        shell.write(b"@@ shortword literal\r")
        shell.wait_for_normalized(b"received turn 1")
        assert requests(root)[-1]["params"]["input"][0]["text"] == "shortword literal"
        shell.write(b"printf '%s\\n' shortword \r")
        shell.wait_for_normalized(b"\nexpanded\n")
        shell.enter_text(b"@@ shortword", b"\x0f")
        shell.wait_for_normalized(b"steered")
        assert requests(root)[-1]["params"]["input"][0]["text"] == "shortword"


def check_stream(binary, root):
    with fixture(binary, root) as (shell, gate):
        shell.enter_text(b"@@ stream")
        shell.wait_for_normalized(b"received turn 1")
        gate.write(b"s")
        shell.wait_for_normalized("π🙂 partial-visible".encode())
        gate.write(b"e")
        shell.wait_for_normalized(b"done streaming")
        output = normalize_terminal_output(bytes(shell.output))
        assert output.count("π🙂 partial-visible and final".encode()) == 1, output[-500:]
        for summary in ("Ran printf check (exit 4)", "Searched for fixture docs", "Read notes.txt",
                        "Ran list_files", "Edited report.txt"):
            assert output.count(f"• {summary}\n".encode()) == 1, (summary, output[-660:])
        for noise in (b"[codex]", b"output once", b"trailing line", b"Command exit",
                      b"raw file contents", b"-old record", b"+new record", b"inProgress"):
            assert noise not in output, noise
        assert re.search(rb"\d\d:\d\d:\d\d  safe text\n", output), output[-500:]
        assert b"          done streaming\n" in output
        assert b"hidden-data" not in shell.output and b"\xc2\x9b" not in shell.output
        assert b"safe text" in output
        start = len(shell.output)
        gate.write(b"C")
        shell.wait_for_normalized(b"Finished tools", start=start)
        text = normalize_terminal_output(bytes(shell.output[start:])).decode()
        summaries = re.findall(r"• (.*)\n", text)
        assert summaries == [
            "Failed python3 - <<'PY' ... (exit 5)", "Declined touch x", "Listed src",
            "Searched for needle", "Interrupted review", "Failed test", "Added a.txt (+1 more)"
        ], summaries
        assert "secret" not in text and "private" not in text
        start = len(shell.output)
        gate.write(b"w")
        shell.wait_for(b"-end", start=start)
        output = normalize_terminal_output(bytes(shell.output[start:]))
        assert re.search(rb"\d\d:\d\d:\d\d  revised answer\n", output)
        assert re.search(rb"\d\d:\d\d:\d\d  first version kept\n", output)
        assert b"          new tail\n" in output
        for text in (b"first version kept", b"new tail", b"earlier line", b"corrected line",
                     b"final text"):
            assert output.count(b"  " + text + b"\n") == 1, text
        assert b"  old tail\n" not in output
        assert b"begin-" in output and b"-end" in output
        assert output.decode().count("猫") == 7000
        assert not re.search(rb"\d\d:\d\d:\d\d  " + "猫".encode(), output)


def check_ownership(binary, root):
    with fixture(binary, root) as (shell, gate):
        shell.run_command(b"exec 8> reserved")
        shell.run_command(b"false")
        shell.enter_text(b"@@ stay here")
        shell.wait_for_normalized(b"received turn 1")
        shell.run_command(b"printf '%s\\n' $? > status")
        assert (root / "status").read_text() == "1\n"
        shell.run_command(b"printf private >&8")
        assert (root / "reserved").read_bytes() == b"private"
        shell.run_command(b"jobs > list")
        assert not (root / "list").read_bytes()
        shell.run_command(b"sleep 60 &")
        shell.run_command(b"printf '%s\\n' $! > job")
        job = int((root / "job").read_text())
        try:
            start = len(shell.output)
            cmd = shlex.join([sys.executable, str(Path(__file__).resolve()), "--screen"])
            shell.enter_text((cmd + " > output 2> errors").encode())
            shell.wait_for(b"\x1b[?1049h", start=start)
            gate.write(b"d")
            shell.wait_for_file(str(root / "drained"))
            assert b"before command returns" not in shell.output[start:]
            shell.write(b"return\n")
            shell.wait_for_normalized(b"  before command returns", start=start)
            output = bytes(shell.output[start:])
            assert output.index(b"\x1b[?1049l") < output.index(b"  before command returns")
            assert b"diagnostic-canary" not in output
            assert (root / "output").read_text() == "expected\n"
            assert not (root / "errors").read_bytes()
            shell.run_command(b"printf '%s\\n' $! > again")
            assert int((root / "again").read_text()) == job
            start = len(shell.output)
            os.kill(job, signal.SIGSTOP)
            shell.wait_for_normalized(b"Stopped", start=start)
            shell.run_command(b"exit")
            shell.wait_for_normalized(b"There are stopped jobs.", start=start)
            shell.wait_for_normalized(b"An agent is still running.", start=start)
            shell.write(b"jobs \t")
            shell.wait_for_normalized(b"Completions", start=start)
            gate.write(b"j")
            shell.wait_for_file(str(root / "menu-sent"))
            assert b"after menu" not in shell.output[start:]
            shell.write(b"\x1b")
            shell.wait_for_normalized(b"after menu", start=start)
            shell.write(b"\x15")
        finally:
            try:
                os.kill(job, signal.SIGKILL)
            except ProcessLookupError:
                pass
        shell.run_command(b"mkdir next && cd next")
        shell.wait_for_normalized(b"Session directory")
        shell.enter_text(b"@@ steer here")
        shell.wait_for_normalized(b"steered")
        assert requests(root)[-1]["params"]["threadId"] == "fixture-thread"
        shell.run_command(b"cjshopt agent-mode stop")
        assert (root / "eof").exists()


def check_pressure(binary, root):
    with fixture(binary, root) as (shell, gate):
        shell.enter_text(b"@@ load")
        shell.wait_for_normalized(b"received turn 1")
        start = len(shell.output)
        shell.enter_text(b"read reply")
        shell.wait_for(b"\x1b]133;C", start=start)
        gate.write(b"b")
        shell.wait_for_file(str(root / "flooded"))
        assert b"after-load" not in shell.output[start:]
        shell.write(b"resume\n")
        # Allow the PTY to drain a full backlog without parsing every prefix as ANSI.
        shell.wait_for(b"after-load", timeout=15, start=start)
        assert b"omitted" in shell.output[start:]
        assert b"private-diagnostic" not in shell.output
        assert len(shell.output) - start < 600000
        shell.write(REVIEW + DOWN + b"\r")
        shell.wait_for_normalized(b"reply to limit", start=start)
        assert responses(root)["limit"] == {"decision": "decline"}
        start = len(shell.output)
        shell.enter_text(b"read next")
        shell.wait_for(b"\x1b]133;C", start=start)
        gate.write(b"t")
        shell.wait_for_file(str(root / "long-done"))
        shell.write(b"ok\n")
        shell.wait_for(b"omitted", timeout=15, start=start)
        wait_for_usage(shell, start, timeout=15)
        assert b"unbroken" in shell.output[start:] and b"omitted" in shell.output[start:]
        assert len(shell.output) - start < 600000


def check_failure(binary, root, action):
    with fixture(binary, root) as (shell, gate):
        shell.enter_text(b"@@ broken")
        shell.wait_for_normalized(b"received turn 1")
        gate.write(action)
        if action == b"h":
            shell.wait_for_file(str(root / "stalled"))
            shell.enter_text(b"x" * 4096, SEND)
            shell.run_command(b"cjshopt agent-mode stop")
        else:
            shell.wait_for_normalized(b"Session lost")
            shell.run_command(b"cjshopt agent-mode stop")
        shell.run_command(b"printf ok > usable")
        assert (root / "usable").read_text() == "ok"


def check_failures(binary, root):
    for action in (b"m", b"x", b"z", b"h"):
        with tempfile.TemporaryDirectory(dir=root) as case:
            check_failure(binary, Path(case), action)


def check_helper_exit(binary, root):
    os.mkfifo(root / "holder")
    with fixture(binary, root) as (shell, gate):
        shell.enter_text(b"@@ start helper")
        shell.wait_for_normalized(b"received turn 1")
        descriptor = os.open(root / "holder", os.O_RDONLY | os.O_NONBLOCK)
        try:
            gate.write(b"k")
            assert select.select([descriptor], [], [], 3)[0]
            helper = int(os.read(descriptor, 32))
            try:
                shell.wait_for_normalized(b"Session lost")
                assert select.select([descriptor], [], [], 3)[0]
                assert not os.read(descriptor, 1)
            except BaseException:
                try:
                    os.kill(helper, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                raise
        finally:
            os.close(descriptor)


def screen():
    # The command redirects both output streams. It retains a terminal on stdin.
    assert os.path.samestat(os.fstat(8), os.stat("reserved"))
    os.write(0, b"\x1b[?1049h")
    assert sys.stdin.readline().strip() == "return"
    print("expected")
    os.write(0, b"\x1b[?1049l")

def main():
    if sys.argv[1:] == ["--screen"]:
        screen()
        return
    if sys.argv[1] in ("--acp", "--server"):
        if len(sys.argv) > 2:
            os.chdir(sys.argv[2])
        (acp_server if sys.argv[1] == "--acp" else serve)()
        return
    if sys.argv[1:] == ["--answer"]:
        sys.stdin.buffer.read()
        send(text="fixture answer")
        return
    executable = cjsh_binary_argument()
    if executable is None:
        sys.exit(2)
    for check in (check_conversation, check_live_status, check_status_toggle, check_acp_status,
                  check_exit_guard, check_history, check_decisions, check_cancel, check_scope,
                  check_pasted_keys, check_stream, check_ownership, check_pressure, check_failures,
                  check_helper_exit,
                  check_resume, check_mismatch, check_disabled, check_editing, check_search_recall,
                  check_literal_editing, check_acp, check_acp_without_updates, check_steering_order,
                  check_session_options, check_interrupt_key, check_early_interrupt,
                  check_markdown, check_saved_sessions, check_resume_options,
                  check_several_sessions, check_prefix_space, check_codex_commands,
                  check_held_message, check_codex_settings, check_completion,
                  check_warm_start, check_open_sessions, check_acp_settings, check_new_applies_settings):
        with tempfile.TemporaryDirectory(prefix="cjsh-session-") as directory:
            check(executable, Path(directory))
            print(f"{check.__name__} passed", flush=True)


if __name__ == "__main__":
    main()
