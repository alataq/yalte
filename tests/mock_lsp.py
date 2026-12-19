#!/usr/bin/env python3
import json
import sys

def send(obj):
    data = json.dumps(obj).encode("utf-8")
    sys.stdout.buffer.write(b"Content-Length: " + str(len(data)).encode() + b"\r\n\r\n" + data)
    sys.stdout.buffer.flush()

def read_msg():
    headers = {}
    line = sys.stdin.buffer.readline()
    if not line:
        return None
    while line not in (b"\r\n", b"\n", b""):
        if b":" in line:
            k, v = line.decode().split(":", 1)
            headers[k.strip().lower()] = v.strip()
        line = sys.stdin.buffer.readline()
    length = int(headers.get("content-length", "0"))
    body = sys.stdin.buffer.read(length)
    if not body:
        return None
    return json.loads(body.decode("utf-8"))

def main():
    docs = {}
    while True:
        msg = read_msg()
        if msg is None:
            break
        method = msg.get("method")
        mid = msg.get("id")
        params = msg.get("params", {})
        if method == "initialize":
            send({"jsonrpc": "2.0", "id": mid, "result": {"capabilities": {
                "textDocumentSync": {"change": 2, "openClose": True, "save": {"includeText": True}},
                "completionProvider": {"triggerCharacters": ["."]},
                "hoverProvider": True,
                "definitionProvider": True,
                "declarationProvider": True,
                "typeDefinitionProvider": True,
                "implementationProvider": True,
                "referencesProvider": True,
                "renameProvider": True,
                "documentFormattingProvider": True,
                "codeActionProvider": True,
                "documentSymbolProvider": True,
                "workspaceSymbolProvider": True,
                "signatureHelpProvider": {"triggerCharacters": ["("]},
                "semanticTokensProvider": {"legend": {"tokenTypes": ["keyword", "variable", "function", "class", "string", "comment", "number"], "tokenModifiers": []}, "full": True},
            }}})
        elif method == "initialized":
            pass
        elif method == "textDocument/didOpen":
            td = params["textDocument"]
            docs[td["uri"]] = td.get("text", "")
            send({"jsonrpc": "2.0", "method": "textDocument/publishDiagnostics", "params": {
                "uri": td["uri"], "diagnostics": [
                    {"range": {"start": {"line": 0, "character": 0}, "end": {"line": 0, "character": 3}},
                     "severity": 1, "source": "mock", "message": "mock error"}
                ]}})
        elif method == "textDocument/didChange":
            uri = params["textDocument"]["uri"]
            changes = params.get("contentChanges", [])
            if changes:
                docs[uri] = changes[-1].get("text", docs.get(uri, ""))
        elif method == "textDocument/didClose":
            docs.pop(params["textDocument"]["uri"], None)
        elif method == "textDocument/completion":
            send({"jsonrpc": "2.0", "id": mid, "result": {"isIncomplete": False, "items": [
                {"label": "print", "insertText": "print", "detail": "builtin"},
                {"label": "printf", "insertText": "printf", "detail": "function"},
                {"label": "include", "insertText": "include", "detail": "directive"},
            ]}})
        elif method == "textDocument/hover":
            send({"jsonrpc": "2.0", "id": mid, "result": {"contents": {"kind": "plaintext", "value": "Mock hover info"}}})
        elif method in ("textDocument/definition", "textDocument/declaration", "textDocument/typeDefinition", "textDocument/implementation"):
            uri = params["textDocument"]["uri"]
            line = 1 if method == "textDocument/definition" else 0
            ch = 2 if method == "textDocument/definition" else 0
            send({"jsonrpc": "2.0", "id": mid, "result": {"uri": uri, "range": {"start": {"line": line, "character": ch}, "end": {"line": line, "character": ch + 1}}}})
        elif method == "textDocument/references":
            uri = params["textDocument"]["uri"]
            send({"jsonrpc": "2.0", "id": mid, "result": [
                {"uri": uri, "range": {"start": {"line": 0, "character": 4}, "end": {"line": 0, "character": 7}}},
                {"uri": uri, "range": {"start": {"line": 1, "character": 2}, "end": {"line": 1, "character": 3}}},
            ]})
        elif method == "textDocument/rename":
            uri = params["textDocument"]["uri"]
            name = params.get("newName", "renamed")
            send({"jsonrpc": "2.0", "id": mid, "result": {"changes": {uri: [
                {"range": {"start": {"line": 0, "character": 4}, "end": {"line": 0, "character": 7}}, "newText": name}
            ]}}})
        elif method == "textDocument/formatting":
            uri = params["textDocument"]["uri"]
            text = docs.get(uri, "")
            if text.endswith("\n"):
                end = {"line": text.count("\n"), "character": 0}
            else:
                end = {"line": text.count("\n"), "character": 9999}
            send({"jsonrpc": "2.0", "id": mid, "result": [
                {"range": {"start": {"line": 0, "character": 0}, "end": end}, "newText": "formatted\n"}
            ]})
        elif method == "textDocument/codeAction":
            uri = params["textDocument"]["uri"]
            send({"jsonrpc": "2.0", "id": mid, "result": [
                {"title": "Fix it", "kind": "quickfix", "edit": {"changes": {uri: [
                    {"range": {"start": {"line": 0, "character": 4}, "end": {"line": 0, "character": 7}}, "newText": "good"}
                ]}}}
            ]})
        elif method == "textDocument/documentSymbol":
            uri = params["textDocument"]["uri"]
            send({"jsonrpc": "2.0", "id": mid, "result": [
                {"name": "func", "kind": 12, "location": {"uri": uri, "range": {"start": {"line": 0, "character": 0}, "end": {"line": 0, "character": 3}}}},
                {"name": "second", "kind": 13, "location": {"uri": uri, "range": {"start": {"line": 1, "character": 2}, "end": {"line": 1, "character": 3}}}},
            ]})
        elif method == "workspace/symbol":
            uri = next(iter(docs.keys()), "file:///missing")
            send({"jsonrpc": "2.0", "id": mid, "result": [
                {"name": "func", "kind": 12, "containerName": "test", "location": {"uri": uri, "range": {"start": {"line": 0, "character": 0}, "end": {"line": 0, "character": 3}}}}
            ]})
        elif method == "textDocument/signatureHelp":
            send({"jsonrpc": "2.0", "id": mid, "result": {"signatures": [
                {"label": "print(value)", "parameters": [{"label": "value", "documentation": "the value"}]}
            ], "activeSignature": 0, "activeParameter": 0}})
        elif method == "textDocument/prepareCallHierarchy":
            uri = params["textDocument"]["uri"]
            send({"jsonrpc": "2.0", "id": mid, "result": [
                {"name": "bad", "kind": 12, "uri": uri,
                 "range": {"start": {"line": 0, "character": 4}, "end": {"line": 0, "character": 7}},
                 "selectionRange": {"start": {"line": 0, "character": 4}, "end": {"line": 0, "character": 7}}}
            ]})
        elif method == "callHierarchy/incomingCalls":
            uri = next(iter(docs.keys()), "file:///missing")
            send({"jsonrpc": "2.0", "id": mid, "result": [
                {"from": {"name": "caller", "kind": 12, "uri": uri,
                          "range": {"start": {"line": 1, "character": 2}, "end": {"line": 1, "character": 3}},
                          "selectionRange": {"start": {"line": 1, "character": 2}, "end": {"line": 1, "character": 3}}},
                 "fromRanges": []}
            ]})
        elif method == "callHierarchy/outgoingCalls":
            uri = next(iter(docs.keys()), "file:///missing")
            send({"jsonrpc": "2.0", "id": mid, "result": [
                {"to": {"name": "callee", "kind": 12, "uri": uri,
                        "range": {"start": {"line": 1, "character": 2}, "end": {"line": 1, "character": 3}},
                        "selectionRange": {"start": {"line": 1, "character": 2}, "end": {"line": 1, "character": 3}}},
                 "fromRanges": []}
            ]})
        elif method == "textDocument/semanticTokens/full":
            send({"jsonrpc": "2.0", "id": mid, "result": {"data": [0, 0, 3, 0, 0, 0, 4, 3, 2, 0]}})
        elif method == "workspace/executeCommand":
            send({"jsonrpc": "2.0", "id": mid, "result": None})
        elif method == "shutdown":
            send({"jsonrpc": "2.0", "id": mid, "result": None})
        elif method == "exit":
            break
        elif mid is not None:
            send({"jsonrpc": "2.0", "id": mid, "result": None})

if __name__ == "__main__":
    main()
