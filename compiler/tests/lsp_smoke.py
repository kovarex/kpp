"""The language server's smoke test on any host (Linux's CI job; Windows has tests/lsp.ps1's sessions):
`kpp --lsp --stdio --check-each-change` on a program with an error, opened, then fixed: the server
answers initialize, publishes the error as a diagnostic at its place, then none once the file is
fixed, finds a function a namespace declares and defines outside itself by its name (workspace/symbol),
names a file that is not open by its URI, and ends on shutdown and exit.
    python3 compiler/tests/lsp_smoke.py [path/to/kpp]
"""
import json, os, re, subprocess, sys, tempfile, threading, queue

HERE = os.path.dirname(os.path.abspath(__file__))
KPP = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "build", "kpp.exe" if os.name == "nt" else "kpp")


def main():
    work = tempfile.mkdtemp(prefix="kpp-lsp-")
    source = os.path.join(work, "main.kpp")
    broken = "int main()\n{\n  return undeclaredName;\n}\n"
    fixed = "namespace shapes\n{\n  int area();\n}\nint shapes::area() { return 0; }\nint main()\n{\n  return shapes::area();\n}\n"
    with open(source, "w", newline="\n") as f:
        f.write(broken)
    # A file the client never opens: the server writes its URI itself, where an opened one goes by the client's.
    with open(os.path.join(work, "unopened.kpp"), "w", newline="\n") as f:
        f.write("int unopenedVolume() { return 0; }\n")
    uri = "file://" + ("/" if os.name == "nt" else "") + source.replace("\\", "/")
    server = subprocess.Popen([KPP, "--lsp", "--stdio", "--check-each-change"], cwd=work, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE)
    messages = queue.Queue()

    def reader():
        out = server.stdout
        while True:
            length = None
            while True:
                line = out.readline()
                if not line:
                    messages.put(None)
                    return
                line = line.strip()
                if not line:
                    break
                if line.lower().startswith(b"content-length:"):
                    length = int(line.split(b":")[1])
            messages.put(json.loads(out.read(length)))

    threading.Thread(target=reader, daemon=True).start()

    def send(message):
        body = json.dumps(message).encode()
        server.stdin.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
        server.stdin.flush()

    def wait_for(test, what, seconds=120):
        while True:
            try:
                m = messages.get(timeout=seconds)
            except queue.Empty:
                fail(f"no {what} in {seconds} s")
            if m is None:
                fail(f"the server ended before {what}: {server.stderr.read().decode(errors='replace')[-2000:]}")
            if test(m):
                return m

    def fail(why):
        print("FAIL lsp_smoke:", why)
        server.kill()
        sys.exit(1)

    send({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"processId": None, "rootUri": uri.rsplit("/", 1)[0], "capabilities": {}}})
    wait_for(lambda m: m.get("id") == 1 and "result" in m, "the answer to initialize")
    send({"jsonrpc": "2.0", "method": "initialized", "params": {}})
    send({"jsonrpc": "2.0", "method": "textDocument/didOpen", "params": {"textDocument": {"uri": uri, "languageId": "kpp", "version": 1, "text": broken}}})
    published = lambda want: lambda m: m.get("method") == "textDocument/publishDiagnostics" and m["params"]["uri"].lower() == uri.lower() and want(m["params"]["diagnostics"])
    errors = wait_for(published(lambda d: len(d) > 0), "the error's diagnostic")["params"]["diagnostics"]
    if not any("undeclaredName" in d["message"] and d["range"]["start"]["line"] == 2 for d in errors):
        fail(f"the diagnostics name no undeclaredName on line 3: {errors}")
    send({"jsonrpc": "2.0", "method": "textDocument/didChange", "params": {"textDocument": {"uri": uri, "version": 2}, "contentChanges": [{"text": fixed}]}})
    wait_for(published(lambda d: len(d) == 0), "no diagnostics once fixed")
    # The workspace's symbols: shapes::area by its declaration, its definition outside the namespace left out. Until
    # 2026-12-02, on Linux and macOS, leaving it out emptied the name of every symbol listed before it, the standard
    # library's and the declaration's (each moved onto itself, which libstdc++ and libc++ leave empty): none was found.
    send({"jsonrpc": "2.0", "id": 3, "method": "workspace/symbol", "params": {"query": "area"}})
    found = wait_for(lambda m: m.get("id") == 3, "the answer to workspace/symbol").get("result") or []
    if not any(s["name"] == "area" and s.get("containerName") == "shapes" and s["location"]["range"]["start"]["line"] == 2 for s in found):
        fail(f"workspace/symbol found no shapes::area on line 3: {found[:5]}")
    # The URI of a file that is not open: three slashes, the path's own first one among them. VS Code refuses
    # file:////home/... and drops the whole answer with it, so its Ctrl+T listed nothing.
    send({"jsonrpc": "2.0", "id": 4, "method": "workspace/symbol", "params": {"query": "unopenedVolume"}})
    found = wait_for(lambda m: m.get("id") == 4, "the answer to workspace/symbol").get("result") or []
    uris = [s["location"]["uri"] for s in found if s["name"] == "unopenedVolume"]
    if len(uris) != 1 or not re.fullmatch(r"file:///[^/].*/unopened\.kpp", uris[0]):
        fail(f"workspace/symbol gave unopenedVolume's file no file:///... URI: {uris}")
    send({"jsonrpc": "2.0", "id": 2, "method": "shutdown", "params": None})
    wait_for(lambda m: m.get("id") == 2, "the answer to shutdown")
    send({"jsonrpc": "2.0", "method": "exit", "params": None})
    try:
        code = server.wait(timeout=30)
    except subprocess.TimeoutExpired:
        fail("the server did not end after exit")
    print(f"ok   lsp_smoke: an error published at its place, none once fixed, shapes::area found by workspace/symbol, an unopened file by its URI, ended with exit code {code}")


main()
