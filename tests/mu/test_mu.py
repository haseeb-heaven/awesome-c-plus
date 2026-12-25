#!/usr/bin/env python3
"""End-to-end tests for mu (apps/mu).

Runs fully offline: spins up a local OpenAI-compatible SSE server on
127.0.0.1 and drives the real mu binary against it, plus the embedded --mock
SSE source.

    python3 tests/mu/test_mu.py -v
"""
import http.server
import json
import os
import pathlib
import socketserver
import subprocess
import tempfile
import threading
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
CANDIDATES = [
    ROOT / "apps" / "mu" / "bin" / "mu",
    ROOT / "apps" / "mu" / "dist" / "mu-macos-arm64",
]
MU = next((p for p in CANDIDATES if p.exists()), CANDIDATES[0])

TOKENS = ["Hel", "lo", ", ", "C+ ", "world", "!", " Line", " two", ".\n", "Ünïcode ✓"]


class SSEState:
    def __init__(self):
        self.requests = []
        self.mode = "chunked"       # chunked | plain | error
        self.tokens = list(TOKENS)
        self.flaky = 0              # fail this many requests with HTTP 503 first


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length)
        try:
            body = json.loads(raw.decode("utf-8"))
        except Exception:
            body = None
        st = self.server.state
        st.requests.append({
            "path": self.path,
            "auth": self.headers.get("Authorization"),
            "accept": self.headers.get("Accept"),
            "content_type": self.headers.get("Content-Type"),
            "body": body,
        })
        if st.flaky > 0:
            st.flaky -= 1
            payload = b'{"error":{"message":"temporarily overloaded"}}'
            self.send_response(503)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(payload)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(payload)
            return
        if st.mode == "error":
            payload = json.dumps({"error": {"message": "bad key for test", "type": "auth"}}).encode()
            self.send_response(401)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(payload)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(payload)
            return

        def event(text):
            return ("data: " + json.dumps({
                "id": "chatcmpl-test",
                "object": "chat.completion.chunk",
                "choices": [{"index": 0, "delta": {"content": text}, "finish_reason": None}],
            }, ensure_ascii=False) + "\n\n").encode("utf-8")

        head = ("data: " + json.dumps({"choices": [{"index": 0, "delta": {"role": "assistant"}}]}) + "\n\n").encode()
        tail = b"data: [DONE]\n\n"
        if st.mode == "plain":
            payload = head + b"".join(event(t) for t in st.tokens) + tail
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Content-Length", str(len(payload)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(payload)
            self.wfile.flush()
            return
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Transfer-Encoding", "chunked")
        self.send_header("Connection", "close")
        self.end_headers()
        for chunk in [head] + [event(t) for t in st.tokens] + [tail]:
            self.wfile.write(("%x\r\n" % len(chunk)).encode() + chunk + b"\r\n")
            self.wfile.flush()
        self.wfile.write(b"0\r\n\r\n")
        self.wfile.flush()


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


class MuTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmpdir = tempfile.TemporaryDirectory()
        cls.server = Server(("127.0.0.1", 0), Handler)
        cls.server.state = SSEState()
        cls.port = cls.server.server_address[1]
        cls.thread = threading.Thread(target=cls.server.serve_forever, daemon=True)
        cls.thread.start()
        cls.base = f"http://127.0.0.1:{cls.port}/v1"

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()
        cls.tmpdir.cleanup()

    def setUp(self):
        st = self.server.state
        st.requests.clear()
        st.mode = "chunked"
        st.tokens = list(TOKENS)
        st.flaky = 0
        self.hist = pathlib.Path(self.tmpdir.name) / f"hist-{self._testMethodName}.jsonl"
        if self.hist.exists():
            self.hist.unlink()
        self.env = {
            "PATH": os.environ.get("PATH", ""),
            "HOME": self.tmpdir.name,
            "MU_API_KEY": "test-key-123",
            "MU_BASE_URL": self.base,
            "MU_MODEL": "test-model",
            "MU_HISTORY": str(self.hist),
        }

    def run_mu(self, args, stdin=None, env=None, timeout=20):
        e = dict(self.env)
        if env:
            e.update(env)
        return subprocess.run(
            [str(MU)] + args, input=stdin, text=True, capture_output=True,
            env=e, timeout=timeout,
        )

    # -- basics ---------------------------------------------------------
    def test_version_and_help(self):
        r = self.run_mu(["--version"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("mu ", r.stdout)
        r = self.run_mu(["--help"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("--mock", r.stdout)
        self.assertIn("/clear", r.stdout)

    def test_unknown_option_fails(self):
        r = self.run_mu(["--nope"])
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown option", r.stderr)

    # -- mock SSE source -------------------------------------------------
    def test_mock_streams_default_reply(self):
        r = self.run_mu(["--mock", "-p", "ping", "--quiet", "--no-history"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.strip(), "Hello from mu mock! You said: ping")

    def test_mock_custom_reply_and_quiet_stats(self):
        r = self.run_mu(["--mock", "-p", "x", "--mock-reply", 'quote " and \\ backslash ✓ ✓', "--quiet", "--no-history"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.strip(), 'quote " and \\ backslash ✓ ✓')
        self.assertEqual(r.stderr, "")
        r2 = self.run_mu(["--mock", "-p", "x", "--no-history"])
        self.assertIn("[mu]", r2.stderr)
        self.assertIn("chunks", r2.stderr)

    def test_mock_raw_echoes_sse_lines_to_stderr(self):
        r = self.run_mu(["--mock", "-p", "abc", "--raw", "--quiet", "--no-history"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("sse| data:", r.stderr)
        self.assertIn("[DONE]", r.stderr)
        self.assertNotIn("data:", r.stdout)

    # -- real HTTP streaming ---------------------------------------------
    def test_streams_tokens_from_local_sse_server(self):
        r = self.run_mu(["-p", "Say hi", "--history", str(self.hist), "--quiet"])
        self.assertEqual(r.returncode, 0, r.stderr)
        expected = "".join(TOKENS)
        self.assertEqual(r.stdout.rstrip("\n"), expected.rstrip("\n"))
        self.assertEqual(len(self.server.state.requests), 1)
        req = self.server.state.requests[0]
        self.assertEqual(req["path"], "/v1/chat/completions")
        self.assertEqual(req["auth"], "Bearer test-key-123")
        self.assertIn("text/event-stream", req["accept"])
        body = req["body"]
        self.assertEqual(body["model"], "test-model")
        self.assertTrue(body["stream"])
        self.assertEqual(body["max_tokens"], 512)
        msgs = body["messages"]
        self.assertEqual(msgs[0]["role"], "system")
        self.assertEqual(msgs[-1], {"role": "user", "content": "Say hi"})
        self.assertEqual(len(msgs), 2)

    def test_content_length_transport_without_chunking(self):
        self.server.state.mode = "plain"
        r = self.run_mu(["-p", "plain please", "--history", str(self.hist), "--quiet"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.rstrip("\n"), "".join(TOKENS).rstrip("\n"))

    def test_missing_api_key_sends_no_auth_header(self):
        env = {"MU_API_KEY": "", "OPENAI_API_KEY": ""}
        r = self.run_mu(["-p", "no key", "--quiet"], env=env)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIsNone(self.server.state.requests[0]["auth"])

    def test_openai_api_key_env_fallback(self):
        env = {"MU_API_KEY": "", "OPENAI_API_KEY": "sk-fallback"}
        r = self.run_mu(["-p", "fallback", "--quiet"], env=env)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.server.state.requests[0]["auth"], "Bearer sk-fallback")

    def test_http_error_is_reported(self):
        self.server.state.mode = "error"
        r = self.run_mu(["-p", "will fail", "--history", str(self.hist)])
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("401", r.stderr)
        self.assertIn("bad key for test", r.stderr)

    def test_connection_refused_is_reported(self):
        # Port 9 (discard) is almost certainly closed on localhost.
        env = {"MU_BASE_URL": "http://127.0.0.1:9/v1"}
        r = self.run_mu(["-p", "nope", "--timeout", "3", "--history", str(self.hist)], env=env)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("mu:", r.stderr)
        self.assertIn("cannot connect", r.stderr)

    # -- history + ring buffer -------------------------------------------
    def test_history_file_and_context_replay(self):
        r = self.run_mu(["-p", "first question", "--quiet"])
        self.assertEqual(r.returncode, 0, r.stderr)
        lines = self.hist.read_text(encoding="utf-8").splitlines()
        self.assertEqual(len(lines), 2)
        self.assertEqual(json.loads(lines[0]), {"role": "user", "content": "first question"})
        self.assertEqual(json.loads(lines[1])["role"], "assistant")
        self.assertEqual(json.loads(lines[1])["content"].rstrip("\n"), "".join(TOKENS).rstrip("\n"))
        # Second one-shot: the previous turn is replayed as context in the ring.
        r2 = self.run_mu(["-p", "second question", "--quiet"])
        self.assertEqual(r2.returncode, 0, r2.stderr)
        self.assertEqual(r2.stdout.rstrip("\n"), "".join(TOKENS).rstrip("\n"))
        msgs = self.server.state.requests[1]["body"]["messages"]
        self.assertEqual(msgs[0]["role"], "system")
        self.assertEqual(msgs[1], {"role": "user", "content": "first question"})
        self.assertEqual(msgs[2]["role"], "assistant")
        self.assertEqual(msgs[3], {"role": "user", "content": "second question"})
        self.assertEqual(len(self.hist.read_text(encoding="utf-8").splitlines()), 4)

    def test_ring_buffer_bounds_context(self):
        # ring = 2 messages => only the last exchange is kept as context.
        script = "one\ntwo\nthree\n/exit\n"
        r = self.run_mu(["--ring", "2", "--quiet"], stdin=script)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(len(self.server.state.requests), 3)
        self.assertEqual(len(self.server.state.requests[0]["body"]["messages"]), 2)
        self.assertEqual(len(self.server.state.requests[1]["body"]["messages"]), 4)
        self.assertEqual(len(self.server.state.requests[2]["body"]["messages"]), 4)
        msgs = self.server.state.requests[2]["body"]["messages"]
        self.assertEqual(msgs[1], {"role": "user", "content": "two"})
        self.assertEqual(msgs[3], {"role": "user", "content": "three"})

    def test_ring_zero_disables_context(self):
        script = "one\ntwo\n/exit\n"
        r = self.run_mu(["--ring", "0", "--quiet", "--no-history"], stdin=script)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(len(self.server.state.requests), 2)
        for req in self.server.state.requests:
            self.assertEqual(len(req["body"]["messages"]), 2)

    def test_interactive_clear_wipes_ring_and_history(self):
        script = "remember me\n/ring\n/clear\n/history\nfresh start\n/exit\n"
        r = self.run_mu(["--quiet", "--ring", "8"], stdin=script)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("ring buffer 2/8", r.stdout)
        self.assertIn("cleared", r.stdout)
        self.assertIn(str(self.hist), r.stdout)
        self.assertEqual(len(self.server.state.requests), 2)
        self.assertEqual(len(self.server.state.requests[1]["body"]["messages"]), 2)
        # After the fresh turn, history holds only that turn.
        lines = self.hist.read_text(encoding="utf-8").splitlines()
        self.assertEqual(len(lines), 2)
        self.assertEqual(json.loads(lines[0])["content"], "fresh start")

    def test_history_disabled_writes_nothing(self):
        r = self.run_mu(["-p", "hello", "--quiet", "--no-history"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertFalse(self.hist.exists())

    def test_interactive_commands_model_and_unknown(self):
        script = "/help\n/model other-model\n/bogus\n/exit\n"
        r = self.run_mu(["--quiet", "--no-history", "--mock"], stdin=script)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("/clear", r.stdout)
        self.assertIn("model: other-model", r.stdout)
        self.assertIn("unknown command", r.stdout)

    def test_interactive_mock_streams_reply(self):
        r = self.run_mu(["--mock", "--quiet", "--no-history"], stdin="interactive ping\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("Hello from mu mock! You said: interactive ping", r.stdout)

    def test_json_escaping_of_prompt_in_request(self):
        tricky = 'quote " backslash \\ newline\n tab\t done'
        r = self.run_mu(["-p", tricky, "--quiet", "--no-history"])
        self.assertEqual(r.returncode, 0, r.stderr)
        msgs = self.server.state.requests[0]["body"]["messages"]
        self.assertEqual(msgs[-1]["content"], tricky)

    def test_base_url_trailing_slash_is_normalized(self):
        env = {"MU_BASE_URL": self.base + "/"}
        r = self.run_mu(["-p", "slash", "--quiet", "--no-history"], env=env)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.server.state.requests[0]["path"], "/v1/chat/completions")


class MuHarnessParityTests(unittest.TestCase):
    """The mu-harness (Rust) behaviours ported to the C+ mu: --pipe, --jsonl,
    sessions, reasoning/temperature/json-schema flags and retries."""

    @classmethod
    def setUpClass(cls):
        cls.tmpdir = tempfile.TemporaryDirectory()
        cls.server = Server(("127.0.0.1", 0), Handler)
        cls.server.state = SSEState()
        cls.port = cls.server.server_address[1]
        cls.thread = threading.Thread(target=cls.server.serve_forever, daemon=True)
        cls.thread.start()
        cls.base = f"http://127.0.0.1:{cls.port}/v1"

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()
        cls.tmpdir.cleanup()

    def setUp(self):
        st = self.server.state
        st.requests.clear()
        st.mode = "chunked"
        st.tokens = list(TOKENS)
        st.flaky = 0
        self.env = {
            "PATH": os.environ.get("PATH", ""),
            "HOME": self.tmpdir.name,
            "MU_API_KEY": "test-key-123",
            "MU_BASE_URL": self.base,
            "MU_MODEL": "test-model",
            "MU_SESSION_DIR": str(pathlib.Path(self.tmpdir.name) / "sessions"),
        }

    def run_mu(self, args, stdin=None, env=None, timeout=20):
        e = dict(self.env)
        if env:
            e.update(env)
        return subprocess.run([str(MU)] + args, input=stdin, text=True, capture_output=True, env=e, timeout=timeout)

    def test_pipe_reads_prompt_from_stdin_and_writes_only_reply(self):
        r = self.run_mu(["--pipe"], stdin="Summarize this\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.strip(), "".join(TOKENS).strip())
        self.assertEqual(r.stderr, "")  # hermetic: no stats, no retry chatter
        body = self.server.state.requests[0]["body"]
        self.assertEqual(body["messages"][-1], {"role": "user", "content": "Summarize this"})

    def test_pipe_with_prompt_flag(self):
        r = self.run_mu(["--pipe", "-p", "hello"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.strip(), "".join(TOKENS).strip())
        self.assertEqual(r.stderr, "")

    def test_jsonl_events(self):
        r = self.run_mu(["--jsonl", "-p", "hi", "--no-history"])
        self.assertEqual(r.returncode, 0, r.stderr)
        events = [json.loads(line) for line in r.stdout.splitlines() if line.strip()]
        self.assertEqual(events[0]["type"], "meta")
        self.assertEqual(events[0]["model"], "test-model")
        deltas = [e for e in events if e["type"] == "delta"]
        self.assertGreaterEqual(len(deltas), 1)
        self.assertEqual(events[-1]["type"], "done")
        self.assertEqual(events[-1]["reply"].rstrip("\n"), "".join(TOKENS).rstrip("\n"))
        self.assertEqual("".join(d["text"] for d in deltas).rstrip("\n"), "".join(TOKENS).rstrip("\n"))

    def test_session_file_is_append_only_jsonl(self):
        r = self.run_mu(["-p", "first", "--session", "s1", "--no-history", "--quiet"])
        self.assertEqual(r.returncode, 0, r.stderr)
        r = self.run_mu(["-p", "second", "--session", "s1", "--no-history", "--quiet"])
        self.assertEqual(r.returncode, 0, r.stderr)
        path = pathlib.Path(self.env["MU_SESSION_DIR"]) / "s1.jsonl"
        self.assertTrue(path.exists(), "session file was not written")
        recs = [json.loads(l) for l in path.read_text(encoding="utf-8").splitlines() if l.strip()]
        self.assertEqual(recs[0]["type"], "meta")
        self.assertEqual(recs[0]["id"], "s1")
        msgs = [r for r in recs if r["type"] == "message"]
        self.assertEqual([m["message"]["role"] for m in msgs], ["user", "assistant", "user", "assistant"])
        self.assertEqual(msgs[0]["message"]["content"], "first")
        # the resumed session replays the earlier turn as context
        body = self.server.state.requests[1]["body"]
        self.assertEqual(body["messages"][1], {"role": "user", "content": "first"})

    def test_continue_resumes_latest_session(self):
        self.run_mu(["-p", "alpha", "--session", "c1", "--no-history", "--quiet"])
        r = self.run_mu(["-c", "-p", "beta", "--no-history", "--quiet"])
        self.assertEqual(r.returncode, 0, r.stderr)
        body = self.server.state.requests[1]["body"]
        self.assertEqual(body["messages"][1], {"role": "user", "content": "alpha"})

    def test_model_suffix_reasoning_and_body_flags(self):
        r = self.run_mu(["-p", "x", "-m", "gpt-test:high", "--temperature", "0.3",
                         "--json-schema", '{"type":"object"}', "--append-system-prompt", "Be brief.",
                         "--no-history", "--quiet"])
        self.assertEqual(r.returncode, 0, r.stderr)
        body = self.server.state.requests[0]["body"]
        self.assertEqual(body["model"], "gpt-test")
        self.assertEqual(body["reasoning_effort"], "high")
        self.assertAlmostEqual(body["temperature"], 0.3, places=2)
        self.assertEqual(body["response_format"]["type"], "json_schema")
        self.assertEqual(body["response_format"]["json_schema"]["schema"], {"type": "object"})
        self.assertIn("Be brief.", body["messages"][0]["content"])

    def test_retries_recover_from_transient_503(self):
        self.server.state.flaky = 2
        r = self.run_mu(["-p", "retry me", "--retries", "2", "--quiet", "--no-history"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.strip(), "".join(TOKENS).strip())
        self.assertEqual(len(self.server.state.requests), 3)

    def test_get_unknown_session_layout_and_turn_validation(self):
        for bad in (["--max-turns", "0"], ["--temperature", "9.9"], ["--mode", "x"]):
            r = self.run_mu(bad + ["--mock", "-p", "x"])
            self.assertEqual(r.returncode, 2, f"{bad} should be rejected: {r.stderr}")


if __name__ == "__main__":
    unittest.main(verbosity=2)
