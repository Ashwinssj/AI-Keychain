"""A stand-in for Claude's servers: the real programs (claude, and the desktop app's one) can be tried without a sign-in,
without cost and always with the same outcome. It listens on this computer only and obeys words in the last message:

    REMEMBER <word>   WHICH WORDS   answers with all the words that were to be remembered in this conversation
    RUN <command>     WRITE <file>  uses a tool, then tells the outcome
    BACKGROUND <command>            starts it in the background and goes on
    SLOW <seconds>    LONG          takes time; a long answer in Markdown
    FAIL <code>       the servers fail
Everything else is answered with "ok: ...". Whoever asks for a line "KEYCHAIN: ..." gets one, unless he says NOLINE."""
import json
import re
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

LOG = []                                                     # what the programs asked: the user's words, oldest first


def texts(content):
    return [content] if isinstance(content, str) else [b.get("text", "") for b in content if b.get("type") == "text"]


def said(messages):
    """The user's words, without what the program adds."""
    out = []
    for m in messages:
        for t in texts(m["content"]):
            if "Another Claude session sent a message while" in t:     # as a note of the system, after a tool
                out.append(t)
            elif m["role"] == "user":
                t = re.sub(r"<system-reminder>.*?</system-reminder>", "", t, flags=re.S).strip()
                if t:
                    out.append(t)
    return out


def steps(request):
    """What the answer consists of: ("text", words), ("slow", seconds), ("tool", name, input)"""
    messages = request["messages"]
    words = said(messages)
    last = words[-1] if words else ""
    if not request.get("tools"):
        return [("text", '{"title": "Test title"}')]
    content = messages[-1]["content"]
    results = [b for b in content if b.get("type") == "tool_result"] if isinstance(content, list) else []
    line = "" if "KEYCHAIN: " not in last or "NOLINE" in last else "\n\nKEYCHAIN: "
    if results and not said(messages[-1:]):
        r = results[-1]
        out = r.get("content")
        out = out if isinstance(out, str) else " ".join(b.get("text", "") for b in out or [])
        out = ("REFUSED: " if r.get("is_error") else "RESULT: ") + " ".join(out.split())[:200]
        return [("text", out + (line and line + "tool " + ("refused" if r.get("is_error") else "done")))]
    if m := re.search(r"\bSLOW (\d+)", last):
        return [("slow", int(m[1])), ("text", line and line + f"waited {m[1]} s")][:2 if line else 1]
    if m := re.search(r"\bRUN (.+)", last):
        return [("text", "I will run it."), ("tool", "Bash", {"command": m[1], "description": "Test command"})]
    if m := re.search(r"\bBACKGROUND (.+)", last):
        return [("tool", "Bash", {"command": m[1], "description": "Test command", "run_in_background": True})]
    if m := re.search(r"\bWRITE (\S+)", last):
        return [("tool", "Write", {"file_path": m[1], "content": "hello\n"})]
    if "WHICH WORDS" in last:
        found = "words: " + ", ".join(re.findall(r"REMEMBER (\w+)", "\n".join(words)))
        return [("text", found + (line and line + found))]
    if "LONG" in last:
        return [("text", "# Done\n\n" + "\n".join(f"- **Item {i}**: changed `file_{i}.py` and checked it" for i in range(40)))]
    first = last.split("\n\n[")[0].split("\n")
    return [("text", "ok: " + last + (line and line + "ok " + first[1 if first[0].startswith("Another Claude session") else 0][:60]))]


class Answers(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def do_HEAD(self):
        self.reply({})

    def do_GET(self):
        self.reply({"data": [], "has_more": False})

    def reply(self, data, code=200):
        body = json.dumps(data).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        try:
            request = json.loads(body)
        except ValueError:
            return self.reply({})
        if "count_tokens" in self.path:
            return self.reply({"input_tokens": 1000})
        if "/v1/messages" not in self.path:
            return self.reply({})
        words = said(request["messages"])
        if request.get("tools"):
            LOG.append(words)
        if m := re.search(r"\bFAIL (\d+)", words[-1] if words else ""):
            kind = {"529": "overloaded_error", "401": "authentication_error"}.get(m[1], "api_error")
            return self.reply({"type": "error", "error": {"type": kind, "message": "test failure"}}, int(m[1]))
        todo, number = steps(request), f"msg_{time.time_ns()}"
        whole = {"id": number, "type": "message", "role": "assistant", "model": request["model"], "content": [], "stop_reason": None,
                 "stop_sequence": None, "usage": {"input_tokens": 10, "output_tokens": 1}}
        if not request.get("stream"):
            content = [{"type": "text", "text": s[1]} for s in todo if s[0] == "text"]
            return self.reply({**whole, "content": content, "stop_reason": "end_turn"})
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Transfer-Encoding", "chunked")
        self.end_headers()

        def event(kind, **more):
            b = f"event: {kind}\ndata: {json.dumps({'type': kind, **more})}\n\n".encode()
            self.wfile.write(f"{len(b):x}\r\n".encode() + b + b"\r\n")
            self.wfile.flush()

        def write(i, text):
            event("content_block_delta", index=i, delta={"type": "text_delta", "text": text})
        try:
            event("message_start", message=whole)
            for i, s in enumerate(todo):
                if s[0] == "tool":
                    event("content_block_start", index=i, content_block={"type": "tool_use", "id": f"toolu_{time.time_ns()}", "name": s[1], "input": {}})
                    event("content_block_delta", index=i, delta={"type": "input_json_delta", "partial_json": json.dumps(s[2])})
                else:
                    event("content_block_start", index=i, content_block={"type": "text", "text": ""})
                    if s[0] == "slow":
                        for k in range(2 * s[1]):
                            write(i, f"{k} ")
                            time.sleep(0.5)
                        write(i, "finished")
                    for k in range(0, len(s[1]) if s[0] == "text" else 0, 60):
                        write(i, s[1][k:k + 60])
                event("content_block_stop", index=i)
            event("message_delta", delta={"stop_reason": "tool_use" if todo[-1][0] == "tool" else "end_turn", "stop_sequence": None}, usage={"output_tokens": 20})
            event("message_stop")
            self.wfile.write(b"0\r\n\r\n")
        except (BrokenPipeError, ConnectionResetError):
            self.close_connection = True


def start():
    """In this process, on a free port. Returns the address."""
    server = ThreadingHTTPServer(("127.0.0.1", 0), Answers)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return f"http://127.0.0.1:{server.server_address[1]}"
