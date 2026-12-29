"""Tests for fred and fred-say. Standard library only.
Set FRED_BIN / FRED_SAY to test other builds, for example with sanitizers."""
import http.client, http.server, io, json, os, shutil, socket, struct, subprocess, tempfile, threading, time, unittest, urllib.parse, wave, zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FRED = os.environ.get("FRED_BIN", str(ROOT / "fred"))
SAY = os.environ.get("FRED_SAY", str(ROOT / "fred-say"))

def port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0)); return s.getsockname()[1]

class Engine(http.server.BaseHTTPRequestHandler):
    """Replays scripted replies in the engine's streaming format."""
    script, seen, slow = [], [], False
    def log_message(self, *a): pass
    def do_GET(self):
        b = b'{"data":[{"id":"test-model"}]}'
        self.send_response(200); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
