import ctypes
import json
import shutil
import sys
import tempfile
import threading
import time
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from lupa import lua54

MOD = Path(__file__).resolve().parent.parent / "mod" / "ue4ss" / "Mods" / "diradar"


def spy(address, name="Player", bot=False, **fields):
    return {"address": address, "x": 100.4, "y": -200.6, "z": 50, "yaw": -90, "hp": 75.2, "alive": True,
            "bot": bot, "disguised": False, "name": name, "agent": "Ace", "faction": 1} | fields


class FrameTest(unittest.TestCase):
    def setUp(self):
        self.lua = lua54.LuaRuntime()
        self.frame = self.lua.execute((MOD / "Scripts" / "frame.lua").read_text(encoding="utf-8"))
        self.tracker = self.frame.tracker()

    def encode(self, spies, map="LVL_Hardsell", phase=3, carrier=None, terminals=None, humans=1):
        match = {"map": map, "phase": phase, "carrier": carrier, "spies": spies, "humans": humans}
        if terminals is not None:
            match["terminals"] = terminals
        line = self.frame.encode(self.tracker, self.lua.table_from(match, recursive=True))
        return line and json.loads(line)

    def test_frames_carry_stable_ids_flags_and_the_carrier(self):
        first = self.encode([spy(10, "Ana"), spy(20, "Bot", bot=True, disguised=True, alive=False)], carrier=20)
        self.assertEqual(list(first)[:2], ["map", "ph"])
        self.assertEqual({k: first[k] for k in ("map", "ph", "s", "c", "h")},
                         {"map": "LVL_Hardsell", "ph": 3, "s": 1, "c": 2, "h": 1})
        self.assertEqual(first["p"], [[1, 100, -201, 50, 270, 1, 75], [2, 100, -201, 50, 270, 6, 75]])
        self.assertEqual(first["r"], [[1, "Ana", "Ace", 1], [2, "Bot", "Ace", 1]])
        second = self.encode([spy(20, "Bot", bot=True), spy(10, "Ana"), spy(30, "Cid")], humans=2)
        self.assertEqual([row[0] for row in second["p"]], [2, 1, 3])
        self.assertEqual((second["s"], second["c"], second["h"]), (2, -1, 2))

    def test_roster_and_terminals_only_when_changed_or_on_a_keyframe(self):
        self.assertIn("r", self.encode([spy(1)], terminals=[[1, 2, 3]]))
        frame = self.encode([spy(1)], terminals=[[1, 2, 3]])
        self.assertNotIn("r", frame)
        self.assertNotIn("t", frame)
        self.assertEqual(self.encode([spy(1)], terminals=[[1, 2, 4]])["t"], [[1, 2, 4]])
        self.assertIn("r", self.encode([spy(1, "Renamed")]))
        for _ in range(16):
            self.encode([spy(1, "Renamed")])
        keyframe = self.encode([spy(1, "Renamed")])
        self.assertEqual((keyframe["s"], keyframe["t"]), (21, [[1, 2, 4]]))
        self.assertIn("r", keyframe)

    def test_frames_go_on_while_a_human_is_listed_and_ids_restart_on_a_new_map(self):
        self.assertIsNone(self.encode([spy(1)], humans=0))
        self.assertEqual(self.encode([spy(1, bot=True)])["h"], 1)  # the human died and has no spy left
        self.encode([spy(1), spy(2)])
        frame = self.encode([spy(2)], map="LVL_Silverreef")
        self.assertEqual((frame["p"][0][0], frame["s"]), (1, 3))
        self.assertIn("r", frame)

    def test_frames_stay_within_what_spire_scrims_accepts(self):
        roster = self.encode([spy(1, 'Quote"\\\n'), spy(2, "a" * 40), spy(3, "😀" * 20), spy(4, b"\xff\xfe")])["r"]
        self.assertEqual([row[1] for row in roster], ['Quote"\\\n', "a" * 32, "😀" * 16, "?"])
        frame = self.encode([spy(n) for n in range(20)], map="L" * 80, terminals=[[n, 0, 0] for n in range(20)])
        self.assertEqual((len(frame["p"]), len(frame["r"]), len(frame["t"]), frame["map"]), (16, 16, 16, "L" * 64))


class Convex(BaseHTTPRequestHandler):
    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        self.server.posts.append((time.monotonic(), self.path, body))
        reply = json.dumps({"status": "success", "value": self.server.reply}).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(reply)))
        self.end_headers()
        self.wfile.write(reply)

    def log_message(self, *args):
        pass


def frame_line(seq, phase=3):
    return json.dumps({"map": "LVL_Hardsell", "ph": phase, "s": seq, "c": -1, "h": 1, "p": [[1, 0, 0, 0, 0, 1, 100]]},
                      separators=(",", ":"))


@unittest.skipUnless(sys.platform == "win32" and (MOD / "dlls" / "main.dll").exists(), "needs main.dll built from native/radar.c")
class SenderTest(unittest.TestCase):
    """Loads a fresh copy of the radar DLL per test, pointed at a fake Convex. Each copy keeps running."""

    def start(self, reply, key="dir_test-KEY_1"):
        self.convex = ThreadingHTTPServer(("127.0.0.1", 0), Convex)
        self.convex.posts, self.convex.reply = [], reply
        threading.Thread(target=self.convex.serve_forever, daemon=True).start()
        self.addCleanup(self.convex.server_close)
        self.addCleanup(self.convex.shutdown)
        mod = Path(tempfile.mkdtemp()) / "diradar"
        (mod / "dlls").mkdir(parents=True)
        (mod / "Data").mkdir()
        self.frames = mod / "Data" / "radar.jsonl"
        self.frames.write_text("")
        self.log = mod / "Data" / "radar.log"
        url = f"http://127.0.0.1:{self.convex.server_address[1]}"
        (mod / "Data" / "config.json").write_text(json.dumps({"key": key, "url": url}))
        shutil.copy(MOD / "dlls" / "main.dll", mod / "dlls" / "main.dll")
        ctypes.WinDLL(str(mod / "dlls" / "main.dll"))

    def write(self, *lines):
        with self.frames.open("a", newline="\n") as file:
            file.write("".join(line + "\n" for line in lines))

    def posts_after(self, seconds, count=None):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline and (count is None or len(self.convex.posts) < count):
            time.sleep(0.05)
        return self.convex.posts

    def test_unwatched_sends_on_a_new_phase_only(self):
        self.start({"ok": True, "watching": False})
        self.write(frame_line(1))
        _, path, body = self.posts_after(3, count=1)[0]
        self.assertEqual((path, body["path"], body["format"]), ("/api/mutation", "radar:push", "json"))
        self.assertEqual(body["args"], {"key": "dir_test-KEY_1", "frames": [json.loads(frame_line(1))]})
        self.write(frame_line(2), frame_line(3))
        self.assertEqual(len(self.posts_after(1)), 1)
        self.write(frame_line(4, phase=4))
        posts = self.posts_after(2, count=2)
        self.assertEqual([frame["s"] for frame in posts[1][2]["args"]["frames"]], [4])

    def test_watched_sends_the_last_two_frames_every_second(self):
        self.start({"ok": True, "watching": True})
        self.write(frame_line(1))
        self.posts_after(3, count=1)
        self.write(frame_line(2), frame_line(3))
        posts = self.posts_after(3, count=2)
        self.assertEqual([frame["s"] for frame in posts[1][2]["args"]["frames"]], [2, 3])
        self.assertGreaterEqual(posts[1][0] - posts[0][0], 0.9)

    def test_a_rejected_key_waits_before_trying_again(self):
        self.start({"ok": False, "retryAfter": 600})
        self.write(frame_line(1))
        self.posts_after(3, count=1)
        self.write(frame_line(2, phase=4))
        self.assertEqual(len(self.posts_after(1.5)), 1)
        self.assertIn("key not accepted", self.log.read_text())

    def test_a_malformed_key_is_never_sent(self):
        self.start({"ok": True, "watching": False}, key='dir_"},"path":"x')
        self.write(frame_line(1))
        self.assertEqual(self.posts_after(1.5), [])
        self.assertIn("Data/config.json", self.log.read_text())


if __name__ == "__main__":
    unittest.main()
