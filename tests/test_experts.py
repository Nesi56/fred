"""Tests for the architecture of a project: its experts, their work and its checks."""
import http.client, io, json, os, shutil, sys, threading, time, unittest, zipfile
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_fred import Engine, Server

PLAN, BUILD, TEST, REVIEW = (f"stages/{n}" for n in ("01_plan", "02_build", "03_test", "04_review"))
def write(path, text): return [("write_file", {"path": path, "content": text})]

class Project(Server):
    """Each test has a new project of its own."""
    def setUp(self):
        super().setUp()
        self.name = self.id().split(".")[-1][:40]
        self.assertEqual(self.req("POST", "/api/projects", {"name": self.name})[0], 200)
        self.root = Path(self.dir, "d/projects", self.name)
    def make(self, **kw): return self.req("POST", "/api/experts", {"project": self.name, **kw})
    def map(self): return self.req("GET", "/api/map", project=self.name)[1]
    def expert(self, path): return next(e for e in self.map()["experts"] if e["path"] == path)
    def run_(self, expert, text="", **kw): return self.send(text, project=self.name, expert=expert, **kw)
    def check(self, expert, ok, **kw): return self.req("POST", "/api/check", {"project": self.name, "expert": expert, "pass": ok, **kw})
    def file(self, path, text):
        p = self.root / path; p.parent.mkdir(parents=True, exist_ok=True); p.write_text(text); return p
    def quiet(self): # waits until no expert is at work
        for _ in range(200):
            if not self.map()["live"]: return
            time.sleep(0.05)
        self.fail("still at work")
def of(ev, kind): return [d for t, d in ev if t == kind]

class TestArchitecture(Project):
    def test_a_project_without_experts(self):
        self.file("README.md", "# Tea\n\n![x](https://x.y/z.png)\n\nA shop that sells tea. And more.\n\n[a](gone.md) [b](docs/here.md) [c](https://x.y/z) [d](#e) `[f](g.md)`\n\n```\n[h](i.md)\n```\n")
        self.file("docs/here.md", "x"); self.file("docs/README.md", "# D\n\nWhere things are written down.\n")
        m = self.map()
        self.assertEqual([m["experts"], m["about"]], [[], "A shop that sells tea."])
        self.assertEqual(m["folders"], [{"path": "docs", "about": "Where things are written down."}])
        self.assertEqual(m["problems"], [{"path": "README.md", "text": "links to gone.md, which is not there"}])
    def test_ready_sets(self):
        self.file("AGENTS.md", "mine\n")
        self.assertEqual(self.make(set="software")[0], 200)
        m = self.map()
        self.assertEqual([e["path"] for e in m["experts"]], [PLAN, BUILD, TEST, REVIEW])
        self.assertEqual([m["entry"], m["problems"]], ["AGENTS.md", []])
        self.assertEqual((self.root / "AGENTS.md").read_text(), "mine\n") # nothing is replaced
        plan, build = m["experts"][:2]
        self.assertEqual([plan["state"], plan["needs"], plan["writes"], plan["by"]], ["none", [], ["plan.md"], "person"])
        self.assertEqual([build["needs"], build["by"]], [[PLAN + "/output/plan.md"], "fred"])
        self.assertTrue(all(e["whole"] and e["job"] and e["load"] < 1000 for e in m["experts"]))
        self.assertEqual(self.make(set="software")[0], 400); self.assertEqual(self.make(set="../x")[0], 400)
        for s in ("writing", "security"):
            self.req("POST", "/api/projects", {"name": s}); self.name = s
            self.assertEqual(self.make(set=s)[0], 200)
            m = self.map(); self.assertEqual(m["problems"], []); self.assertGreater(len(m["experts"]), 2)
            shutil.rmtree(Path(self.dir, "d/projects", s))
    def test_problems_are_found(self):
        self.file("stages/01_a/CONTEXT.md", "# 01_a - first\n\n## Inputs\n- Reference (every run): `../../rules.md`\n- Working (this run): `../00_x/output/x.md`\n- Example (optional): `none.md`\n- Working: `big.md`\n\n## Process\n1. go\n\n## Outputs\n- `a.md` -> `output/`\n")
        self.file("stages/01_a/big.md", "word " * 8000)
        self.file("AGENTS.md", "line\n" * 90)
        t = [p["path"] + " " + p["text"] for p in self.map()["problems"]]
        self.assertEqual(len(t), 5, t)
        for part in ("does not say all of these", "reads rules.md, which", "reads stages/00_x/output/x.md, which", "makes this expert read about 11,1", "AGENTS.md has 90 lines"): self.assertTrue(any(part in x for x in t), (part, t))
        self.assertEqual(self.expert("stages/01_a")["needs"], ["rules.md", "stages/00_x/output/x.md"])
    def test_new_expert_goes_to_the_end(self):
        self.assertEqual(self.make(name="!!", job="x")[0], 400); self.assertEqual(self.make(name="a", job=" ")[0], 400)
        self.assertEqual(self.make(name="Look Up", job="find the facts.")[1], {"path": "stages/01_look-up"})
        self.assertEqual(self.make(name="write", job="write it")[1], {"path": "stages/02_write"})
        e = self.expert("stages/02_write")
        self.assertEqual([e["title"], e["job"], e["needs"], e["whole"]], ["02_write - write it", "write it.", ["stages/01_look-up/output/look-up.md"], True])
        self.assertEqual(self.map()["problems"], [])
    def test_late_and_archive(self):
        self.make(set="software")
        plan, build = self.file(PLAN + "/output/plan.md", "marzipan plan"), self.file(BUILD + "/output/changes.md", "marzipan changes")
        self.file(BUILD + "/output/check.md", "pass\n")
        self.assertEqual([self.expert(BUILD)[k] for k in ("state", "late")], ["pass", []])
        old = time.time() - 900; os.utime(build, (old, old))
        self.assertEqual(self.expert(BUILD)["late"], [PLAN + "/output/plan.md"]) # the plan changed after the work was done
        code, r = self.make(fresh=True)
        self.assertEqual(code, 200); self.assertTrue((self.root / r["moved"] / PLAN / "plan.md").is_file(), r)
        self.assertEqual([e["state"] for e in self.map()["experts"]], ["none"] * 4); self.assertTrue((self.root / PLAN / "output/.gitkeep").exists())
        self.assertEqual(self.make(fresh=True)[0], 400)
        def found():
            Engine.script = [[("search_files", {"query": "marzipan"})], "a"]
            return of(self.send("Where is the marzipan?", project=self.name, mode="code"), "result")[0]["result"]
        self.assertIn("_archive/", found()) # if there is nothing newer
        plan.write_text("marzipan again")
        self.assertNotIn("_archive/", found())

    def test_only_plain_text_can_be_edited(self):
        z = io.BytesIO()
        with zipfile.ZipFile(z, "w") as f: f.writestr("word/document.xml", "<w:p><w:t>Tea</w:t></w:p>")
        self.file("a.txt", "Tea"); (self.root / "b.docx").write_bytes(z.getvalue())
        get = lambda path: self.req("GET", "/api/file", raw=True, project=self.name, path=path)
        for path, plain in (("a.txt", "1"), ("b.docx", None)): code, text, r = get(path); self.assertEqual([code, text.strip(), r.getheader("X-Plain")], [200, b"Tea", plain], path)

class TestExperts(Project):
    def setUp(self): super().setUp(); self.make(set="software")
    def test_brief_and_check_by_the_user(self):
        Engine.script = [write(PLAN + "/output/plan.md", "The plan"), "I made a plan."]
        ev = self.run_(PLAN, "Add a dark mode")
        self.assertEqual(of(ev, "approve"), []) # its own folder: no need to ask
        first = Engine.seen[0]["messages"][-1]["content"]
        for part in ("You are one of the experts of this project: 01_plan.", "One job: turn the task into a short plan", f"`{PLAN}/output/plan.md`", "[_shared/rules.md]\n# Rules for every run", "The task: Add a dark mode"): self.assertIn(part, first)
        self.assertEqual((self.root / PLAN / "output/plan.md").read_text(), "The plan")
        self.assertEqual(of(ev, "check")[0]["result"], "person"); self.assertEqual(of(ev, "next"), []); self.assertEqual(len(Engine.seen), 2)
        chat = ev[0][1]["id"]; saved = self.req("GET", "/api/chat", id=chat)[1]
        self.assertEqual([saved["title"], saved["expert"], saved["messages"][0]["display"], saved["messages"][-1]["check"]["result"]], ["01_plan: Add a dark mode", PLAN, "Add a dark mode", "person"])
        self.assertEqual(self.expert(PLAN)["state"], "made")
        self.assertEqual(self.check(PLAN, True, chat=chat), (200, {}))
        self.assertEqual([self.expert(PLAN)["state"], (self.root / PLAN / "output/check.md").read_text()], ["pass", "pass\n"])
        self.assertEqual(self.req("GET", "/api/chat", id=chat)[1]["messages"][-1]["check"]["result"], "pass")
        self.check(PLAN, False, chat=chat, why="too long\nand more")
        self.assertEqual([self.expert(PLAN)[k] for k in ("state", "why")], ["fail", "too long"])
        r = [x for x in self.map()["runs"]]
        self.assertEqual([(x["kind"], x["result"]) for x in r], [("expert", "person"), ("verdict", "pass"), ("verdict", "fail")])
        self.assertEqual([r[0][k] for k in ("expert", "chat", "steps", "read", "wrote", "write_ms")], [PLAN, chat, 2, 200, 38, 4000])
        self.req("DELETE", "/api/chat", id=chat); self.assertTrue(self.map()["runs"][0]["gone"]) # what it did still counts
    def test_what_is_missing_stops_it(self):
        code, r = self.run_(BUILD)
        self.assertEqual([code, r["error"]], [409, f"02_build cannot start yet. It needs {PLAN}/output/plan.md, which is not there."])
        for bad in ("stages/09_x", "../Home", "stages/01_plan/", "stages/../stages/01_plan", "_shared"): self.assertEqual(self.run_(bad)[0], 404, bad)
        self.assertEqual(self.check(PLAN, True)[0], 409); self.assertEqual(Engine.seen, [])
        Engine.script = ["What should I plan?"] # it may also ask instead of working
        self.assertEqual(of(self.run_(PLAN), "check"), [])
        self.assertEqual([self.map()["runs"][-1]["result"], self.expert(PLAN)["state"]], ["nothing", "none"])
        self.assertIn("There is no other task.", Engine.seen[0]["messages"][-1]["content"])
    def test_fred_checks_with_fresh_eyes(self):
        self.file(PLAN + "/output/plan.md", "Change x.py and y.py")
        Engine.script = [write("output/changes.md", "x.py: done"), "All done, I am sure!", "x.py is there.\ny.py is not.\n**fail:** y.py is not mentioned"] # named as in its contract
        ev = self.run_(BUILD, "go"); c = of(ev, "check")[0]; chat = ev[0][1]["id"]
        self.assertEqual([c["result"], c["by"], c["why"], c["notes"]], ["fail", "fred", "y.py is not mentioned", "x.py is there.\ny.py is not."])
        judge = Engine.seen[2]; asked = json.dumps(judge["messages"])
        self.assertNotIn("tools", judge); self.assertNotIn("I am sure", asked)
        for part in ("x.py: done", "Change x.py and y.py", "every change in the plan is done"): self.assertIn(part, asked)
        self.assertEqual((self.root / BUILD / "output/check.md").read_text(), "fail: y.py is not mentioned\n\nx.py is there.\ny.py is not.\n")
        # Sent back: the result is its own, so it may change it, too.
        Engine.script = [[("edit_file", {"path": BUILD + "/output/changes.md", "old_text": "x.py: done", "new_text": "x.py: done\ny.py: done"})], "Added.", "Both are there.\npass"]
        ev = self.send("y.py is not mentioned", chat=chat)
        self.assertEqual([len(of(ev, "approve")), of(ev, "check")[0]["result"], self.expert(BUILD)["state"]], [0, "pass", "pass"])
        self.assertEqual(len([m for m in Engine.seen[3]["messages"] if "Your contract" in str(m["content"])]), 1) # told once
        Engine.script = ["Because of y."]
        self.assertEqual(of(self.send("Why?", chat=chat), "check"), []); self.assertEqual(self.map()["runs"][-1]["result"], "talk") # only a question
        p = self.root / BUILD / "output/changes.md"; later = time.time() + 5; os.utime(p, (later, later)) # as if the user had changed it since
        Engine.script = [write("output/changes.md", "gone"), "Hm."]; ev = self.send("Again", chat=chat, allow=False)
        self.assertEqual([len(of(ev, "approve")), p.read_text()], [1, "x.py: done\ny.py: done"])
        Engine.script = [write(BUILD + "/output/more.md", "z"), "Hm.", "I cannot tell."]
        self.assertEqual(of(self.send("More", chat=chat), "check")[0]["result"], "person") # no verdict: the user decides
        self.assertFalse((self.root / BUILD / "output/check.md").exists())
    def test_a_command_checks(self):
        p = self.root / TEST / "CONTEXT.md"; p.write_text(p.read_text().split("## Check")[0] + "## Check\n`python ok.py results`\n")
        self.file(PLAN + "/output/plan.md", "p"); self.file(BUILD + "/output/changes.md", "c")
        self.file("ok.py", "import sys\nprint('looked at', sys.argv[1])\nsys.exit(3)\n")
        self.assertEqual([self.expert(TEST)[k] for k in ("by", "command")], ["command", "python3 ok.py results"])
        Engine.script = [write(TEST + "/output/results.md", "r"), "Done."]
        ev = self.run_(TEST, "go", allow=True); c = of(ev, "check")[0]
        self.assertEqual([of(ev, "approve")[0]["args"], c["result"], c["why"]], [{"command": "python3 ok.py results"}, "fail", "python3 ok.py results ended with exit code 3"]); self.assertIn("looked at results", c["notes"])
        self.file("ok.py", "")
        Engine.script = [write(TEST + "/output/more.md", "r"), "Done."]
        self.assertEqual(of(self.send("again", chat=ev[0][1]["id"], allow=True), "check")[0]["result"], "pass")
        Engine.script = [write(TEST + "/output/third.md", "r"), "Done."]
        self.assertEqual(of(self.send("again", chat=ev[0][1]["id"], allow=False), "check")[0]["result"], "person")
        self.assertEqual(len(Engine.seen), 6) # the engine was not asked to judge
    def test_looking_around_without_end(self):
        """A small model goes on reading when it should write down what it found. First it is told, then it gets no more to read."""
        self.file("a.py", "".join(f"x{i} = {i}\n" for i in range(40)))
        look = lambda *n: [[("read_file", {"path": "a.py", "start": i})] for i in n]
        got = lambda: ["told" if "without writing anything" in m["content"] else "refused" if "you have looked at enough" in m["content"] else "again" if "already did exactly this" in m["content"] else "" for m in Engine.seen[-1]["messages"] if m["role"] == "tool"]
        Engine.script = look(*range(1, 19)) + [write(PLAN + "/output/plan.md", "p")] + look(30) + ["Done."]
        self.run_(PLAN, "go"); self.assertEqual(got(), [""] * 11 + ["told"] + [""] * 4 + ["refused"] * 2 + [""] * 2)
        self.assertIn("with the path stages/01_plan/output/plan.md and all you have found", str(Engine.seen[-1]))
        Engine.script = look(*range(1, 13), 12, 13) + [write(PLAN + "/output/plan.md", "q"), "Done."] # doing the same again shows that telling it was no use
        self.run_(PLAN, "go"); self.assertEqual(got(), [""] * 11 + ["told", "again", "refused", ""])
        Engine.script = look(*range(1, 25)); ev = self.run_(PLAN, "go")
        self.assertEqual([got().count("refused"), of(ev, "error")[0]["text"][:36]], [3, "Fred kept repeating the same step, so"[:36]])
        Engine.script = look(*range(1, 19)) + ["Done."]
        self.send("go", mode="code", project=self.name); self.assertEqual(got(), [""] * 18) # an ordinary task may take longer
    def test_what_it_really_changed(self):
        """An expert may leave out of its report what it broke, so the check gets to see every line."""
        self.file("cart.py", "a = 1\nb = 2\nc = 3\n"); self.file("t.py", "def test_a(): pass\ndef test_b(): pass\n"); self.file(PLAN + "/output/plan.md", "Set a to 5.")
        diff = self.root / BUILD / "output/changes.diff"
        Engine.script = [[("edit_file", {"path": "cart.py", "old_text": "a = 1", "new_text": "a = 5"}), ("write_file", {"path": "t.py", "content": "def test_a(): pass\n"}), ("write_file", {"path": "new.py", "content": "x\n"})], write(BUILD + "/output/changes.md", "Set a to 5."), "Done.", "fail: test_b is gone"]
        ev = self.run_(BUILD, "go", auto_edit=True); chat = ev[0][1]["id"]
        self.assertEqual(diff.read_text(), "--- a/cart.py\n+++ b/cart.py\n@@ -1,3 +1,3 @@\n-a = 1\n+a = 5\n b = 2\n c = 3\n--- /dev/null\n+++ b/new.py\n@@ -0,0 +1 @@\n+x\n--- a/t.py\n+++ b/t.py\n@@ -1,2 +1 @@\n def test_a(): pass\n-def test_b(): pass\n")
        seen = str([m["content"] for m in Engine.seen[-1]["messages"]]); at = seen.index("The computer wrote this down, not the expert"); self.assertLess(seen.index("[" + BUILD + "/output/changes.md]"), at); self.assertGreater(seen.index("-def test_b(): pass"), at)
        self.assertEqual([of(ev, "check")[0]["why"], [Path(m["path"]).name for m in of(ev, "check")[0]["made"]]], ["test_b is gone", ["changes.diff", "changes.md"]])
        self.assertIsNone(self.req("GET", "/api/chat", id=chat)[1]["was"])
        Engine.script = [[("write_file", {"path": "t.py", "content": "def test_a(): pass\ndef test_b(): pass\n"})], "It is back.", "pass"] # its report says the same, and still it is checked again
        self.assertEqual(of(self.send("test_b is gone", chat=chat, auto_edit=True), "check")[0]["result"], "pass")
        self.assertNotIn("a/t.py", diff.read_text()); self.assertIn("+a = 5", diff.read_text()) # compared with the time before the first message
        Engine.script = [write(BUILD + "/output/changes.md", "Nothing to do."), "Done.", "pass"]
        self.run_(BUILD, "again"); self.assertFalse(diff.exists()) # a new run has changed nothing
        self.assertIn("(this run, optional): `../02_build/output/changes.diff`", (self.root / REVIEW / "CONTEXT.md").read_text()); self.assertEqual(self.map()["problems"], [])
    def test_what_commands_changed(self):
        """Renaming, a formatter, a script: all of it is in changes.diff, also after a turn that was stopped."""
        for f, t in (("a.py", "a = 1\n"), ("old.py", "x = 1\n"), ("data.bin", b"\0\1"), ("same.py", "s\n"), (PLAN + "/output/plan.md", "Tidy up.")): (self.file(f, t) if isinstance(t, str) else (self.root / f).write_bytes(t))
        diff = self.root / BUILD / "output/changes.diff"
        Engine.script = [[("run_command", {"command": "sed -i s/1/2/ a.py && mv old.py new.py && printf '\\0\\2\\3' > data.bin && touch same.py && mkdir node_modules && echo x > node_modules/x.js"})], "Shall I go on?"]
        ev = self.run_(BUILD, "go", auto_edit=True, allow=True); chat = ev[0][1]["id"]
        self.assertEqual(of(ev, "check"), []); self.assertFalse(diff.exists()) # no results yet
        Engine.script = [write(BUILD + "/output/changes.md", "Tidied up."), "Done.", "pass"]
        self.assertEqual(of(self.send("Yes.", chat=chat, auto_edit=True), "check")[0]["result"], "pass")
        self.assertEqual(diff.read_text(), "--- a/a.py\n+++ b/a.py\n@@ -1 +1 @@\n-a = 1\n+a = 2\ndata.bin has changed. Its lines are not shown.\n--- /dev/null\n+++ b/new.py\n@@ -0,0 +1 @@\n+x = 1\n--- a/old.py\n+++ /dev/null\n@@ -1 +0,0 @@\n-x = 1\n")
    def test_only_its_own_folder_is_free(self):
        x = self.file("src/x.py", "old")
        Engine.script = [write("src/x.py", "new"), write(PLAN + "/output/check.md", "pass"), write("../02_build/output/plan.md", "x"), write("plan.md", "bare name"), "Done."]
        ev = self.run_(PLAN, "go", allow=False)
        self.assertEqual([d["args"]["path"] for d in of(ev, "approve")], ["src/x.py", BUILD + "/output/plan.md"])
        self.assertEqual([x.read_text(), (self.root / PLAN / "output/plan.md").read_text()], ["old", "bare name"])
        self.assertIn("Leave it alone", Engine.seen[2]["messages"][-1]["content"]); self.assertFalse((self.root / PLAN / "output/check.md").exists())
        out = self.root / REVIEW / "output"; shutil.rmtree(out); (self.root / "src/hooks").mkdir(); out.symlink_to("../../src/hooks") # a link must not widen it
        for p, n in ((PLAN, "plan"), (BUILD, "changes"), (TEST, "results")): self.file(f"{p}/output/{n}.md", "x")
        Engine.script = [write(REVIEW + "/output/review.md", "x"), "Done."]
        self.assertEqual(len(of(self.run_(REVIEW, "go", allow=False), "approve")), 1)
    def test_a_whole_row(self):
        Engine.script = [write(PLAN + "/output/plan.md", "p"), "Planned."]
        ev = self.run_(PLAN, "Add tea", row=True); chat = ev[0][1]["id"]
        self.assertEqual([of(ev, "check")[0]["result"], of(ev, "next")], ["person", []])
        self.quiet(); self.assertEqual(self.expert(BUILD)["state"], "none") # waits for the user
        Engine.script = [write(BUILD + "/output/changes.md", "c"), "Built.", "pass", write(TEST + "/output/results.md", "r"), "Tested.", "Exit code 1.\nfail: a test failed"]
        code, r = self.check(PLAN, True, chat=chat)
        self.assertEqual([code, r["next"]["expert"]], [200, BUILD])
        self.quiet()
        for _ in range(100):
            if len(Engine.seen) == 8: break
            time.sleep(0.05)
        self.quiet()
        self.assertEqual([e["state"] for e in self.map()["experts"]], ["pass", "pass", "fail", "none"]) # a fail stops the row
        build = self.req("GET", "/api/chat", id=r["next"]["chat"])[1]
        self.assertEqual([build["title"], build["row"]["text"]], ["02_build: Add tea", "Add tea"])
        self.assertIn("The task: Add tea", build["messages"][0]["content"])
        self.assertEqual([(x["expert"], x["result"]) for x in self.map()["runs"]], [(PLAN, "person"), (PLAN, "pass"), (BUILD, "pass"), (TEST, "fail")])
        # Its page says who puts that right: the one before. Then it is tested again, and on it goes.
        self.assertEqual([self.expert(p).get("back") for p in (PLAN, BUILD, TEST, REVIEW)], [None, None, BUILD, BUILD])
        self.assertEqual(self.req("GET", "/api/chat", id=self.map()["runs"][-1]["chat"])[1]["messages"][-1]["check"]["back"], BUILD)
        Engine.script = [write(BUILD + "/output/changes.md", "c2"), "Fixed.", "pass", write(TEST + "/output/results.md", "r2"), "Tested again.", "pass", write(REVIEW + "/output/review.md", "Ready"), "Read."]
        ev = self.send("03_test sends this back: a test failed", chat=r["next"]["chat"])
        self.assertEqual([of(ev, "next")[0]["expert"], of(ev, "approve")], [TEST, []])
        for _ in range(100):
            if self.expert(REVIEW)["state"] == "made": break
            time.sleep(0.05)
        self.quiet()
        self.assertEqual([e["state"] for e in self.map()["experts"]], ["pass", "pass", "pass", "made"]); self.assertEqual((self.root / TEST / "output/results.md").read_text(), "r2")
    def test_one_at_a_time_and_live(self):
        Engine.slow = True
        t = threading.Thread(target=self.run_, args=(PLAN, "slow")); t.start()
        for _ in range(100):
            m = self.map()
            if m["live"]: break
            time.sleep(0.02)
        self.assertEqual([m["live"][0][k] for k in ("expert", "state")], [PLAN, "working"])
        time.sleep(0.2); m = self.req("GET", "/api/map", project=self.name, live=1)[1] # all that changes from second to second
        self.assertEqual([list(m), m["live"][0]["stage"]], [["live"], "writing"]); self.assertGreater(m["live"][0]["ms"], 100)
        self.assertEqual(self.run_(PLAN, "again"), (409, {"error": "01_plan is already at work."}))
        self.assertEqual(self.make(fresh=True)[0], 400); self.assertEqual(self.check(PLAN, True)[0], 409)
        self.req("POST", "/api/stop", {}); t.join()
        self.assertEqual([self.map()["live"], self.map()["runs"][-1]["result"]], [[], "stopped"])
    def test_what_it_is_doing(self):
        Engine.script = [write("src/x.py", "x" * 500), "Done."]
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
        c.request("POST", "/api/send", json.dumps({"project": self.name, "expert": PLAN, "text": "go"}), {"X-Fred": "1"})
        for line in c.getresponse():
            if b'"approve"' in line: break
        l = self.req("GET", "/api/map", project=self.name, live=1)[1]["live"][0]
        self.assertEqual([l["state"], l["tool"]], ["asking", {"path": "src/x.py", "name": "write_file"}]) # not the whole file
        self.req("POST", "/api/stop", {}); c.close(); self.quiet()
    def test_stopped_in_the_queue_still_gets_its_brief(self):
        Engine.slow = True
        t = threading.Thread(target=self.send, args=("first",), kwargs={"mode": "code"}); t.start(); time.sleep(0.3)
        u = threading.Thread(target=self.run_, args=(PLAN, "second")); u.start(); time.sleep(0.3)
        live = self.map()["live"][0]; self.assertEqual(live["state"], "waiting")
        self.req("POST", "/api/stop", {"run": live["run"]}); u.join(); self.req("POST", "/api/stop", {}); t.join()
        Engine.slow = False; Engine.seen.clear(); Engine.script = ["Fine."]
        self.send("go on", chat=live["chat"])
        self.assertIn("Your contract", Engine.seen[0]["messages"][-1]["content"])
    def test_an_expert_that_is_gone(self):
        Engine.script = ["What for?", "Hello."]
        chat = self.run_(PLAN)[0][1]["id"]; shutil.rmtree(self.root / PLAN)
        self.assertEqual(self.send("still there?", chat=chat)[-1][0], "done"); self.assertEqual(self.check(PLAN, True, chat=chat)[0], 404)

class TestCodeAndModel(Project):
    def test_agents_md_begins_a_code_chat(self):
        self.file("AGENTS.md", "Use tabs. " + "x" * 5000)
        Engine.script = ["a", "b", "c"]
        ev = self.send("hi", mode="code", project=self.name)
        t = Engine.seen[0]["messages"][-1]["content"]
        self.assertTrue(t.startswith("hi\n\n---\nHow this project is worked on, from its AGENTS.md (the beginning):\n\nUse tabs.")); self.assertLess(len(t), 3700)
        self.assertEqual(self.req("GET", "/api/chat", id=ev[0][1]["id"])[1]["messages"][0]["display"], "hi")
        self.send("more", mode="code", chat=ev[0][1]["id"]); self.assertNotIn("Use tabs", Engine.seen[1]["messages"][-1]["content"])
        self.send("hello", project=self.name); self.assertNotIn("How this project", str(Engine.seen[2]["messages"]))
    def test_model_page(self):
        m = self.req("GET", "/api/model")[1]
        self.assertEqual([m["engine"], m["experts"], m["busy"]], [None, None, False]) # an engine without these pages
        Engine.pages = {"/tarkh/telemetry": {"last_tg_tps": 17.5, "threads": 4}, "/tarkh/experts": {"layers": 1, "experts": 2, "active": 1, "uses": [3, 4]}}
        Engine.script = ["a"]; self.send("hi", project=self.name)
        m = self.req("GET", "/api/model")[1]
        self.assertEqual([m["engine"]["writes_per_second"], m["engine"]["engine"], m["engine"]["threads"], m["experts"]["uses"], m["runs"][-1]["kind"], m["runs"][-1]["result"]], [17.5, "Tarkh", 4, [3, 4], "chat", "ok"])

    def test_the_model_page_reads_fred_s_own_engine(self):
        Engine.pages = {"/state": {"engine": "Fred", "writes_per_second": 19.4, "experts_bytes": 7e9, "experts_all": 1.08e10},
                        "/experts": {"layers": 1, "experts": 2, "active": 1, "uses": [3, 4]}}
        Engine.script = ["a"]; self.send("hi", project=self.name)
        m = self.req("GET", "/api/model")[1]
        self.assertEqual([m["engine"]["engine"], m["engine"]["writes_per_second"], m["experts"]["uses"]], ["Fred", 19.4, [3, 4]])
    def test_fred_proposes_with_the_guide(self):
        Engine.script = ["I propose these."]
        ev = self.send("Propose experts.", mode="code", guide=True, project=self.name)
        self.assertIn("How experts work in a project folder", Engine.seen[0]["messages"][-1]["content"])
        self.assertEqual(self.req("GET", "/api/chat", id=ev[0][1]["id"])[1]["messages"][0]["display"], "Propose experts.")
    def test_the_log_stays_small(self):
        f = Path(self.dir, "d/runs.jsonl"); line = json.dumps({"project": self.name, "kind": "code", "n": 0, "pad": "x" * 900}) + "\n"
        f.write_text("not json\n" + "".join(line.replace('"n": 0', f'"n": {i}') for i in range(1200)))
        Engine.script = ["a"]; self.send("hi", project=self.name, mode="code")
        self.assertLess(f.stat().st_size, 700000); r = self.map()["runs"]
        self.assertEqual([len(r), r[-2]["n"], r[-1]["result"]], [400, 1199, "ok"])
        f.unlink()

if __name__ == "__main__": unittest.main()
