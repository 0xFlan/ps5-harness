#!/usr/bin/env python3
"""Two-node LAN smoke test.

Starts a stub OpenAI-compatible provider and two harness sessions on loopback.
Node A lists node B and asks it a question through peer_ask. The script fails
unless B answers, A sees B as reachable, and B reports the expected platform.

This is the Windows CI gate. It also runs on macOS and Linux.
"""

import argparse
import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

TOKEN = "windows-smoke-token-0123456789"
ANSWER = "answer from node B"


class StubProvider(BaseHTTPRequestHandler):
    def do_POST(self):  # noqa: N802 - http.server API
        length = int(self.headers.get("Content-Length", "0"))
        if length:
            self.rfile.read(length)
        body = {
            "id": "chatcmpl-smoke",
            "object": "chat.completion",
            "choices": [
                {
                    "index": 0,
                    "message": {"role": "assistant", "content": ANSWER},
                    "finish_reason": "stop",
                }
            ],
            "usage": {"prompt_tokens": 12, "completion_tokens": 4, "total_tokens": 16},
        }
        data = json.dumps(body).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def log_message(self, *_args):
        pass


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def request_json(url, token=None, timeout=2.0):
    headers = {}
    if token:
        headers["Authorization"] = "Bearer " + token
    request = urllib.request.Request(url, headers=headers)
    with urllib.request.urlopen(request, timeout=timeout) as response:
        return json.loads(response.read().decode("utf-8"))


def wait_for_node(url, token, process, timeout=30.0):
    deadline = time.time() + timeout
    last_error = None
    while time.time() < deadline:
        if process.poll() is not None:
            raise RuntimeError("node B exited before it answered")
        try:
            return request_json(url, token)
        except (urllib.error.URLError, OSError, ValueError) as error:
            last_error = error
            time.sleep(0.2)
    raise RuntimeError("node B did not answer /api/node: %s" % last_error)


def run_harness(harness, args, cwd):
    command = [str(harness)] + args
    result = subprocess.run(
        command,
        cwd=str(cwd),
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        timeout=120,
    )
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--harness", required=True, help="path to harness_e2e")
    parser.add_argument("--expect-platform", default=None)
    args = parser.parse_args()

    harness = Path(args.harness).resolve()
    if not harness.exists():
        raise SystemExit("harness not found: %s" % harness)

    work = Path(tempfile.mkdtemp(prefix="ps5h-peer-smoke-"))
    stub = ThreadingHTTPServer(("127.0.0.1", 0), StubProvider)
    stub_thread = threading.Thread(target=stub.serve_forever, daemon=True)
    stub_thread.start()
    stub_port = stub.server_address[1]

    a_port = free_port()
    b_port = free_port()
    while b_port == a_port:
        b_port = free_port()

    model = {
        "base_url": "http://127.0.0.1:%d/v1" % stub_port,
        "model": "stub-b",
        "api_key_env": "",
        "temperature": 0.0,
        "max_tokens": 64,
    }
    common = {
        "model": model,
        "allowed_roots": [str(work)],
        "read_roots": [str(work)],
        "peer_turns": True,
        "url_policy": {"https_only": False, "allowed_hosts": []},
    }
    a_config = dict(common)
    a_config["node_name"] = "node-a"
    a_config["peers"] = [
        {"name": "node-b", "url": "http://127.0.0.1:%d" % b_port, "token": TOKEN}
    ]
    b_config = dict(common)
    b_config["node_name"] = "node-b"
    b_config["peers"] = [
        {"name": "node-a", "url": "http://127.0.0.1:%d" % a_port, "token": TOKEN}
    ]
    a_path = work / "node-a.json"
    b_path = work / "node-b.json"
    a_path.write_text(json.dumps(a_config), encoding="utf-8")
    b_path.write_text(json.dumps(b_config), encoding="utf-8")

    b_log = open(work / "node-b.log", "w", encoding="utf-8")
    b_process = subprocess.Popen(
        [
            str(harness),
            "--config",
            str(b_path),
            "--serve",
            str(b_port),
            "--serve-token",
            TOKEN,
            "--session",
            str(work / "node-b-session.json"),
            "--test-allow-loopback-cleartext",
            "--network",
        ],
        cwd=str(work),
        stdout=b_log,
        stderr=subprocess.STDOUT,
    )

    try:
        node = wait_for_node(
            "http://127.0.0.1:%d/api/node" % b_port, TOKEN, b_process
        )
        if args.expect_platform and node.get("platform") != args.expect_platform:
            raise RuntimeError(
                "node B platform is %r, expected %r"
                % (node.get("platform"), args.expect_platform)
            )

        listed = run_harness(
            harness,
            [
                "--config",
                str(a_path),
                "--test-allow-loopback-cleartext",
                "--call",
                "peer_list",
            ],
            work,
        )
        if listed.returncode != 0:
            raise RuntimeError("peer_list failed:\n" + listed.stdout)
        if "node-b" not in listed.stdout or '"reachable": true' not in listed.stdout:
            raise RuntimeError("peer_list did not show node B reachable:\n" + listed.stdout)

        asked = run_harness(
            harness,
            [
                "--config",
                str(a_path),
                "--test-allow-loopback-cleartext",
                "--network",
                "--call",
                "peer_ask",
                "--args",
                json.dumps({"peer": "node-b", "task": "say hello to node A"}),
            ],
            work,
        )
        if asked.returncode != 0:
            raise RuntimeError("peer_ask failed:\n" + asked.stdout)
        if ANSWER not in asked.stdout:
            raise RuntimeError("peer_ask did not return node B's answer:\n" + asked.stdout)

        print("node B platform:", node.get("platform"))
        print("peer_list: node-b reachable")
        print("peer_ask: %s" % ANSWER)
        print("peer smoke test passed")
        return 0
    finally:
        try:
            urllib.request.urlopen(
                urllib.request.Request(
                    "http://127.0.0.1:%d/api/shutdown" % b_port,
                    data=b"{}",
                    headers={"Authorization": "Bearer " + TOKEN},
                    method="POST",
                ),
                timeout=2,
            ).read()
        except Exception:
            pass
        try:
            b_process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            b_process.terminate()
            try:
                b_process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                b_process.kill()
        b_log.close()
        stub.shutdown()
        stub.server_close()
        if b_process.returncode not in (0, None):
            print("node B log:", file=sys.stderr)
            print((work / "node-b.log").read_text(encoding="utf-8", errors="replace"),
                  file=sys.stderr)


if __name__ == "__main__":
    sys.exit(main())
