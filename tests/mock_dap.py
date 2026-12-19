#!/usr/bin/env python3
import json, sys

seq = 1

def send(obj):
    global seq
    obj = dict(obj)
    obj["seq"] = seq
    seq += 1
    data = json.dumps(obj).encode()
    sys.stdout.write("Content-Length: %d\r\n\r\n" % len(data))
    sys.stdout.flush()
    sys.stdout.buffer.write(data)
    sys.stdout.buffer.flush()

def respond(req, body=None, success=True):
    out = {"type": "response", "request_seq": req.get("seq", 0),
           "command": req.get("command", ""), "success": success}
    if body is not None:
        out["body"] = body
    send(out)

inp = sys.stdin.buffer
while True:
    headers = {}
    line = inp.readline()
    if not line:
        break
    while line and line.strip():
        if b":" in line:
            k, v = line.split(b":", 1)
            headers[k.strip().lower()] = v.strip()
        line = inp.readline()
    length = int(headers.get(b"content-length", b"0"))
    body = inp.read(length)
    if not body:
        break
    try:
        msg = json.loads(body)
    except Exception:
        continue
    cmd = msg.get("command", "")
    if cmd == "initialize":
        respond(msg, {"supportsConfigurationDoneRequest": True})
    elif cmd == "launch":
        respond(msg)
        send({"type": "event", "event": "initialized", "body": {}})
        send({"type": "event", "event": "output", "body": {"output": "debug-hello\n"}})
    elif cmd == "setBreakpoints":
        respond(msg, {"breakpoints": [{"verified": True, "line": 1}]})
    elif cmd == "configurationDone":
        respond(msg)
    elif cmd in ("continue", "next", "stepIn", "stepOut"):
        respond(msg, {"allThreadsContinued": True})
        send({"type": "event", "event": "stopped",
              "body": {"reason": "breakpoint", "threadId": 1}})
    elif cmd == "threads":
        respond(msg, {"threads": [{"id": 1, "name": "main"}]})
    elif cmd == "stackTrace":
        respond(msg, {"stackFrames": [{"id": 1, "name": "main", "line": 3}]})
    elif cmd == "scopes":
        respond(msg, {"scopes": [{"name": "Locals", "variablesReference": 10}]})
    elif cmd == "variables":
        respond(msg, {"variables": [{"name": "x", "value": "42"}]})
    elif cmd == "disconnect":
        respond(msg)
        break
    else:
        respond(msg, {})
