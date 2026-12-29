import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

FQ = Path(sys.argv[1]).resolve()
BENCH = FQ.with_name("bench")


class NativeTests(unittest.TestCase):
    def setUp(self):
        sandbox = tempfile.TemporaryDirectory()
        self.addCleanup(sandbox.cleanup)
        self.root = Path(sandbox.name)

    def put(self, name, data=b"x"):
        p = self.root / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
        return p

    def run_tool(self, *args, exe=FQ, status=0):
        p = subprocess.run([exe, *args], cwd=self.root, capture_output=True, timeout=15)
        self.assertEqual(p.returncode, status, (args, p.stderr))
        return p

    def lines(self, *args):
        return sorted(self.run_tool(*args).stdout.decode().splitlines())

    def test_nested_paths(self):
        self.put("src/main.c")
        self.put("src/deep/space name.h")
        self.put("build/output.o")
        self.put("node_modules/lib/index.js")
        self.put(".cache/hidden")
        self.assertEqual(self.lines(), ["src/deep/space name.h", "src/main.c"])
        self.assertEqual(self.lines("src/"), ["src/deep/space name.h", "src/main.c"])
        self.assertEqual(self.lines("main", self.root), [str(self.root / "src/main.c")])
        self.assertEqual(self.lines("-d", "1"), ["src/main.c"])
        self.assertEqual(self.lines("--no-skip", "-e", "o,js"), ["build/output.o", "node_modules/lib/index.js"])
        self.assertEqual(self.lines("hidden", "-H"), [".cache/hidden"])
        self.assertEqual(self.lines("--folders-only", "-d", "0"), ["build", "node_modules", "src"])
        self.assertEqual(self.lines("main", "--color", "always"), ["\x1b[34msrc/\x1b[0mmain.c"])

    def test_symlink_cycles(self):
        self.put("src/only.c")
        (self.root / "alias").symlink_to("src")
        (self.root / "src/up").symlink_to("..")
        (self.root / "broken").symlink_to("missing")
        os.mkfifo(self.root / "fifo")
        self.assertEqual(self.lines(), ["src/only.c"])
        self.assertEqual(self.lines("-L", "--threads", "8"), ["alias/only.c", "src/only.c"])

    def test_json_and_metadata(self):
        name = 'src/a"b\\c 🚀.txt'
        p = self.put(name, b"abc")
        os.utime(p, (946684800, 946684800))
        doc = json.loads(self.run_tool("--json", "--after", "2000-01-01").stdout)
        self.assertEqual(doc["count"], 1)
        item = doc["results"][0]
        self.assertEqual(item["path"], name)
        self.assertEqual(item["size"], 3)
        self.assertFalse(item["directory"])
        self.assertEqual(item["modified"], "2000-01-01T00:00:00")
        self.assertEqual(self.lines("--before", "1999-12-31"), [])
        self.assertEqual(self.lines("--created-after", "2020-01-01"), [name])
        self.assertEqual(self.run_tool("🚀", "--json", "--out", "out.json").stdout, b"")
        self.assertEqual(json.loads((self.root / "out.json").read_bytes()), doc)

    def test_previews(self):
        self.put("café.txt", "🌊 東京\r\nline\n".encode("utf-16"))
        self.put("short.txt", b"\xef\xbb\xbfABC\r\nDEF")
        self.put("photo.png", b"\x89PNG\0XYZ")
        self.assertEqual(self.run_tool("CAFÉ", "--preview", "1").stdout.decode(),
                         "café.txt\n  🌊 東京\n  [...]\n\n")
        self.assertEqual(self.run_tool("short", "--preview").stdout, b"short.txt\n  ABC\n  DEF\n\n")
        self.assertEqual(self.run_tool("photo", "--preview").stdout,
                         b"photo.png\n  Type: Image, Size: 8 bytes\n\n")

    def test_long_paths_and_raw_bytes(self):
        name = "long-segment/" * 28 + "far.txt"
        self.put(name)
        self.assertEqual(self.lines(), [name])
        raw = b"invalid-\xff"
        self.put(os.fsdecode(raw))
        self.assertEqual(self.run_tool("invalid").stdout, raw + b"\n")

    def test_parallel_limits(self):
        names = [f"d{i % 80}/entry-{i}.txt" for i in range(1600)]
        for name in names:
            self.put(name)
        for count in ("1", "8", "32"):
            self.assertEqual(self.lines("-r", r"entry-\d+\.txt$", "-j", count), sorted(names))
            results = self.lines("--max-results", "57", "-j", count)
            self.assertEqual(len(set(results)), 57)
            self.assertTrue(set(results).issubset(names))
        stats = self.run_tool("--stats", "-j", "4").stderr
        self.assertIn(b"1600 matches", stats)
        self.assertIn(b"(4 threads,", stats)

    def test_foreign_option_and_write_error(self):
        self.run_tool("--nonsense", status=1)
        self.run_tool("--out", "missing/name", status=1)
        self.put("x")
        self.run_tool("--out", "/dev/full", status=1)

    def test_bench(self):
        child = "import sys; open('seen','a').write(repr(sys.argv[1:])+'\\n'); print('hidden')"
        args = ["a b", '"quoted"', "", "café"]
        result = self.run_tool("3", "1", sys.executable, "-c", child, *args, exe=BENCH)
        self.assertEqual((self.root / "seen").read_text().splitlines(), [repr(args)] * 4)
        measurements = list(map(float, result.stdout.split()))
        self.assertEqual(len(measurements), 3)
        self.assertEqual(measurements, sorted(measurements))
        self.run_tool("1", "0", "missing-program-10848", exe=BENCH, status=1)
        self.run_tool("0", "0", "echo", exe=BENCH, status=2)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]], verbosity=2)
