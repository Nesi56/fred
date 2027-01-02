"""What Fred leaves out of a file because the model has it already (src/seen.c).

A reader that knows only what it was told goes along with thousands of random changes. Whatever is called unchanged, it must
really have, in one piece and as it is in the file."""
import ctypes, json, os, random, re, shutil, subprocess, tempfile, unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CC = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc")
SAME = re.compile(r"\[lines (\d+)-(\d+) have not changed, you have them above\]$|f\.\w+ has not changed: you have lines (\d+)-(\d+) above, just as they are now\.$")
GONE = re.compile(r"\[\d+ lines? that stood here (?:is|are) gone\]$")

class Buf(ctypes.Structure): _fields_ = [("s", ctypes.c_char_p), ("n", ctypes.c_size_t), ("cap", ctypes.c_size_t)]

@unittest.skipUnless(CC, "needs a C compiler")
class TestSeen(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(); so = cls.dir + "/seen.so"
        subprocess.run([CC, "-std=gnu11", "-D_GNU_SOURCE", "-O1", "-g", "-shared", "-fPIC", "-pthread", str(ROOT / "src/seen.c"), str(ROOT / "src/util.c"), "-o", so], check=True)
        c = cls.c = ctypes.CDLL(so); P, S, I, Z = ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int, ctypes.c_size_t
        for name, back, takes in (("json_arr", P, []), ("json_obj", P, []), ("json_push", None, [P, P]), ("json_free", None, [P]), ("json_write", None, [P, P]), ("buf_free", None, [P]),
                                  ("seen_show", I, [P, P, S, S, I, I, I, Z, P]), ("seen_wrote", None, [P, P, S, S]), ("seen_edited", None, [P, P, S, S, S, S, Z, Z, P]), ("seen_forget", None, [P, S]),
                                  ("seen_find", ctypes.c_long, [S, S, S, S, P, P, P]), ("seen_numbered", I, [S])):
            f = getattr(c, name); f.restype, f.argtypes = back, takes
    @classmethod
    def tearDownClass(cls): shutil.rmtree(cls.dir)
    def setUp(self): self.messages, self.name = self.c.json_arr(), b"f.js"
    def tearDown(self): self.c.json_free(self.messages)

    def call(self, fn, *a, out=True):
        r, b = self.c.json_obj(), Buf()
        back = getattr(self.c, fn)(self.messages, r, self.name, *a, *([ctypes.byref(b)] if out else []))
        self.c.json_push(self.messages, r)
        text = (b.s or b"").decode(); self.c.buf_free(ctypes.byref(b))
        return back, text
    def show(self, text, start=1, lines=0, again=0, most=7000): return self.call("seen_show", text.encode(), start, lines, again, most)
    def edit(self, was, now, at, n): return self.call("seen_edited", self.name, was.encode(), now.encode(), len(was[:at].encode()), n, )[1]
    def marks(self):
        """Which lines it notes as known: (lines of the file, the numbers of the known ones)."""
        b = Buf(); self.c.json_write(ctypes.byref(b), self.messages); s = [e for m in json.loads(b.s) for e in m.get("saw", [])]; self.c.buf_free(ctypes.byref(b))
        self.assertLessEqual(len(s), 1) # one for each file: the newest
        m = s[0]["lines"] if s else ""
        return len(m) // 6, {i for i in range(len(m) // 6) if m[i * 6:i * 6 + 6] != "AAAAAA"}

    def read(self, said, file, mind, start):
        """Goes through what was said. Returns the lines it has now seen, by number."""
        at, have, left = start - 1, {}, False
        self.assertTrue(said.endswith("\n") or SAME.match(said) or "(empty" in said or "has only" in said, said[-80:])
        if "(empty file)" in said or "The file has only" in said: return have, at
        plain = self.name == b"f.csv"
        for s in said.splitlines():
            if plain and at == start - 1 and start > 1 and s == f"[from line {start}]": continue
            m = SAME.match(s)
            if m:
                a, b = [int(x) for x in m.groups() if x]
                self.assertEqual(a - 1, at); self.assertFalse(left, "two pieces left out in a row")
                part = file[a - 1:b]
                self.assertTrue(any(mind[k:k + len(part)] == part for k in range(len(mind) - len(part) + 1)), f"lines {a}-{b} are not above as they are now")
                have.update({i: file[i] for i in range(a - 1, b)}); at, left = b, True
                continue
            if GONE.match(s): left = False; continue
            m = re.match(r"\.\.\. more follows; read again with start=(\d+)$", s)
            if m: self.assertEqual(int(m[1]) - 1, at); break
            m = re.match(r"(\d+)\t(.*)$", s)
            if m and int(m[1]) == at + 1 and not plain: s = m[2]
            else: self.assertFalse(not plain and (left or (at + 1) % 5 == 0 or at == start - 1), f"line {at + 1} should have its number: {s!r}")
            cut = s.endswith(" [line cut]")
            self.assertEqual(s[:-11] if cut else s, file[at][:len(s) - 11] if cut else file[at])
            if not cut: have[at] = file[at]
            at, left = at + 1, False
        return have, at

    def test_a_reader_is_never_told_wrong(self):
        texts, shorter = ["}", "", "  return x;", "const a = 1;", "  if (x) {", "    }", "é ☃ line", "\tfoo();"], 0
        for seed in range(250):
            self.name = (b"f.js", b"f.csv")[seed % 2] # a table has no numbers
            r = random.Random(seed); line = lambda: r.choice(texts) if r.random() < .3 else "  " * r.randrange(4) + f"let v{r.randrange(500)} = {r.randrange(9)};"
            file, mind, end, crlf = [line() for _ in range(r.choice((0, 5, 40, 120, 300)))], [], "\n" * r.randrange(2), "\r\n" if r.random() < .2 else "\n"
            join = lambda l: crlf.join(l) + (end and l and crlf or "")
            self.c.seen_forget(self.messages, None)
            for step in range(25):
                what = r.random()
                if what < .3: # someone else changes the file
                    for _ in range(r.randrange(1, 4)):
                        a, k = r.randrange(len(file) + 1), r.choice((1, 2, 3, 12))
                        file[a:a + r.choice((0, 0, k))] = [line() for _ in range(r.choice((0, k)))]
                elif what < .5 and file: # the model edits lines it has
                    a = r.randrange(len(file)); k, new = r.randrange(1, 4), [line() for _ in range(r.choice((1, 2, 30)))]
                    now = file[:a] + new + file[a + k:]; was, after = join(file), join(now)
                    said = self.edit(was, after, sum(len(x) + len(crlf) for x in file[:a]), len(crlf.join(new).encode()))
                    first = min(a, len(after.splitlines()) - 1) - 1 # two lines before the change, counted from 1
                    self.assertRegex(said, r"^ Now it says:\n" if self.name == b"f.js" or first < 2 else rf"^ From line {first} on it now says:\n")
                    n, known = self.marks(); self.assertEqual(n, len(after.splitlines())); self.assertTrue(set(range(a, min(n, a + len(new)))) <= known)
                    old = mind; mind = [x if i in known else None for i, x in enumerate(now)]; file = now
                    for i in known - set(range(a - 2, a + len(new) + 2)): self.assertIn(mind[i], old)
                elif what < .55: # or writes all of it
                    file = [line() for _ in range(r.randrange(1, 50))]; self.call("seen_wrote", join(file).encode(), out=False); mind = list(file)
                    self.assertEqual(len(self.marks()[1]), len(join(file).splitlines()))
                else:
                    text = join(file); real = [x[:-1] if x.endswith("\r") else x for x in text.split("\n")]; real = real[:-1] if real[-1] == "" else real
                    start, lines, again, most = r.choice((1, 1, 1, 1 + r.randrange(len(file) + 3))), r.choice((0, 0, r.randrange(1, 40))), r.random() < .1, r.choice((7000, 7000, 500, 1500))
                    less, said = self.show(text, start, lines, again, most)
                    self.assertLessEqual(len(said), most + 100); self.assertFalse(less and again)
                    have, stop = self.read(said, real, mind, start)
                    if "more follows" not in said and real and start <= len(real): self.assertEqual(stop, min(len(real), start - 1 + lines) if lines else len(real))
                    if real and start <= len(real):
                        n, known = self.marks(); self.assertEqual(n, len(real)); self.assertTrue(set(have) <= known)
                        for i in known - set(have): self.assertIn(real[i], mind)
                        mind = [x if i in known else None for i, x in enumerate(real)]
                    shorter += less
        self.assertGreater(shorter, 500)

    def test_what_it_looks_like(self):
        text = "".join(f"let v{i} = {i};\n" for i in range(1, 41)); file = text.splitlines()
        self.assertEqual(self.show(text, lines=6)[1], "1\tlet v1 = 1;\nlet v2 = 2;\nlet v3 = 3;\nlet v4 = 4;\n5\tlet v5 = 5;\nlet v6 = 6;\n")
        self.show(text); self.assertEqual(self.show(text), (1, "f.js has not changed: you have lines 1-40 above, just as they are now."))
        self.assertEqual(self.show(text, again=1)[1].count("\n"), 40)
        now = text.replace("let v20 = 20;", "let speed = 9;")
        self.assertEqual(self.show(now)[1], "[lines 1-17 have not changed, you have them above]\n18\tlet v18 = 18;\nlet v19 = 19;\n20\tlet speed = 9;\nlet v21 = 21;\nlet v22 = 22;\n[lines 23-40 have not changed, you have them above]\n")
        self.assertEqual(self.show(now.replace("let v30 = 30;\n", ""))[1], "[lines 1-27 have not changed, you have them above]\n28\tlet v28 = 28;\nlet v29 = 29;\n[1 line that stood here is gone]\n30\tlet v31 = 31;\nlet v32 = 32;\n[lines 32-39 have not changed, you have them above]\n")
        self.assertEqual(self.show("", 1)[1], "(empty file)"); self.assertEqual(self.show("a\n", 5)[1], "The file has only 1 lines.")
        self.assertIn("[line cut]", self.show("x" * 9000)[1]); self.assertEqual(self.marks()[1], set()) # what was cut it has not seen
    def test_an_edit_says_what_is_there_now(self):
        text = "".join(f"let v{i} = {i};\n" for i in range(1, 41)); self.show(text); now = text.replace("let v20 = 20;", "let speed = 9;")
        self.assertEqual(self.edit(text, now, text.index("let v20"), len("let speed = 9;")), " Now it says:\n18\tlet v18 = 18;\nlet v19 = 19;\n20\tlet speed = 9;\nlet v21 = 21;\nlet v22 = 22;\n")
        self.assertEqual(self.show(now)[0], 1) # nothing of it has to be read again
        big = "".join(f"let w{i} = {i};\n" for i in range(50)); said = self.edit(now, now.replace("let speed = 9;\n", big), now.index("let speed"), len(big))
        self.assertIn("[...]\n", said); self.assertLess(said.count("\n"), 16); self.assertEqual(self.show(now.replace("let speed = 9;\n", big))[1], "f.js has not changed: you have lines 1-89 above, just as they are now.")
    def test_a_table_has_no_line_numbers(self):
        """The small model took the number in front of a line of a CSV for a mistake in the file."""
        text = "planet,km\n" + "".join(f"p{i},{i}\n" for i in range(2, 41)); self.name = b"f.csv"
        self.assertEqual(self.show(text, lines=6)[1], "planet,km\np2,2\np3,3\np4,4\np5,5\np6,6\n"); self.assertEqual(self.show(text, 20, 2)[1], "[from line 20]\np20,20\np21,21\n")
        self.show(text); now = text.replace("p20,20", "q20,21")
        self.assertEqual(self.edit(text, now, text.index("p20"), 6), " From line 18 on it now says:\np18,18\np19,19\nq20,21\np21,21\np22,22\n"); self.assertEqual(self.show(now)[0], 1)
        self.assertEqual(self.find(text, "p20,20\np21,77\n", "x")[1], "p18,18\np19,19\np20,20\np21,21\np22,22\np23,23\n"); self.assertEqual(self.find(text, "20\tp20,20", "q")[0], text.replace("p20,20", "q"))
        for name, want in (("a.py", 1), ("src/a.C", 1), ("b/main.HTML", 1), ("list.txt", 0), ("a.csv", 0), ("notes.md", 0), ("data.json", 0), ("Makefile", 0), ("x.y/README", 0), ("a.", 0), (".c", 1), ("a.abcdefghij", 0)):
            with self.subTest(name=name): self.assertEqual(bool(self.c.seen_numbered(name.encode())), bool(want))

    def find(self, text, old, new):
        n, w, b = ctypes.c_size_t(), ctypes.c_char_p(), Buf()
        at = self.c.seen_find(self.name, text.encode(), old.encode(), new.encode(), ctypes.byref(n), ctypes.byref(w), ctypes.byref(b))
        return (text.encode()[:at] + w.value + text.encode()[at + n.value:]).decode() if at >= 0 else None, (b.s or b"").decode()
    def test_text_that_was_not_copied_exactly(self):
        text = "class Car {\n    go(dt) {\n        this.x += dt;\n        if (this.x > 9) {\n            this.x = 0;\n        }\n    }\n}\n"
        want = text.replace("this.x += dt;", "this.x += dt * 2;\n        this.y = 1;")
        for old, new in (("  go(dt) {\n      this.x += dt;", "  go(dt) {\n      this.x += dt * 2;\n      this.y = 1;"), # set in by less
                         ("2\t    go(dt) {\n3\t        this.x += dt;", "    go(dt) {\n        this.x += dt * 2;\n        this.y = 1;"), # with the numbers
                         ("5\t        this.x += dt;\n", "        this.x += dt * 2;\n        this.y = 1;\n"), ("        this.x += dt;   \n", "        this.x += dt * 2;\n        this.y = 1;\n"),
                         ("\n        this.x += dt; ", "\n        this.x += dt * 2;\n        this.y = 1;")): self.assertEqual(self.find(text, old, new), (want, ""), old)
        self.assertEqual(self.find(text, "go(dt) {\nthis.x += dt;", "go(dt) {\nthis.x = 1;")[0], None) # set in unevenly: it would be a guess
        got, near = self.find(text, "    go(dt) {\n        this.x -= dt;\n        if (this.x > 9) {", "x"); self.assertIsNone(got); self.assertIn("this.x += dt;\n", near); self.assertTrue(near.startswith("1\tclass Car {\n"))
        self.assertEqual(self.find(text, "nothing like it", "x"), (None, "")); self.assertEqual(self.find("a\nb\na\nb\n", " a", "c")[0], None) # in two places

if __name__ == "__main__": unittest.main()
