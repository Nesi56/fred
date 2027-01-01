"""Tests for what Fred does on the internet: search, pages and GitHub projects.
A small server on this machine plays all of the sites."""
import base64, http.server, json, os, subprocess, tempfile, threading, unittest, urllib.parse
from pathlib import Path
from test_fred import Engine, PNG, Server, seen_pictures

TOKEN = "github_pat_" + "Ab1" * 12
GIT_HTTP = Path(subprocess.run(["git", "--exec-path"], capture_output=True, text=True).stdout.strip(), "git-http-backend")
PAGE = """<!doctype html><html><head><title>Marmalade &amp; you</title><style>b{}</style><script>var a="<p>nope";</script></head><body>
<nav><a href="/x">Menu words</a></nav><main><h1>Marmalade</h1><p>It has 4&nbsp;grams of  sugar&#33;<br>Really.</p><ul><li>one<li>two</ul>
<pre>def f():
    return 1 &lt; 2
</pre><table><tr><th>City</th><td>Pop</td></tr></table><!-- hidden --><p>See <a href="more.html?a=1&amp;b=2#top">the other page</a> or <a href='javascript:x()'>this script</a>.</p>""" + "<p>Filler text about nothing at all.</p>" * 20 + """</main><footer>Cookie words</footer></body></html>"""
DUCK = """<div class="result results_links web-result"><h2 class="result__title"><a rel="nofollow" class="result__a" href="//duckduckgo.com/y.js?ad_domain=x.com&amp;u=1">An advertisement</a></h2><a class="result__snippet" href="x">Buy</a></div>
<div class="result results_links web-result"><h2 class="result__title"><a rel="nofollow" class="result__a" href="//duckduckgo.com/l/?uddg=http%3A%2F%2F127.0.0.1%3APORT%2Fpage&amp;rut=abc">All about <b>marmalade</b></a></h2><a class="result__snippet" href="x">Marmalade &amp; toast <b>facts</b>.</a></div>"""

class Site(http.server.BaseHTTPRequestHandler):
    seen, search, issues, root = [], "duck", [], None
    def log_message(self, *a): pass
    def say(self, body, code=200, kind="text/html; charset=utf-8", **head):
        b = body if isinstance(body, bytes) else (body if isinstance(body, str) else json.dumps(body)).encode()
        self.send_response(code); self.send_header("Content-Type", kind); self.send_header("Content-Length", str(len(b)))
        for k, v in head.items(): self.send_header(k, v)
        self.end_headers(); self.wfile.write(b)
    def do_GET(self):
        u = urllib.parse.urlsplit(self.path); here = f"http://127.0.0.1:{self.server.server_port}"
        Site.seen.append((self.command, self.path, dict(self.headers)))
        if ".git/" in u.path: return self.git(u)
        if u.path == "/search":
            if Site.search == "robot": return self.say('<div class="anomaly-modal">Select all ducks</div>', 202)
            if Site.search == "json": return self.say({"results": [{"title": "J", "url": here + "/page", "content": "from <b>json</b>"}]}, kind="application/json")
            return self.say(DUCK.replace("PORT", str(self.server.server_port)))
        if u.path == "/wiki": return self.say({"query": {"search": [{"title": "Orange marmalade", "snippet": "A <span>preserve</span>"}]}}, kind="application/json")
        if u.path == "/page": return self.say(PAGE)
        if u.path == "/long": return self.say("<html><title>Long</title><body>" + "<p>padding here</p>" * 900 + "<p>The secret ingredient is cardamom.</p>" + "<p>padding here</p>" * 900)
        if u.path == "/moved": return self.say("", 302, Location="/page")
        if u.path == "/round": return self.say("", 302, Location="/round")
        if u.path == "/plain.txt": return self.say("just words", kind="text/plain")
        if u.path == "/flag.png": return self.say(PNG, kind="image/png")
        if u.path == "/notreally.png": return self.say("<html>a page, not a picture</html>", kind="image/png")
        if u.path.startswith("/api"):
            if u.path != "/api/repos/fred/open/issues" and self.headers.get("Authorization") != "Bearer " + TOKEN: return self.say({"message": "Bad credentials"}, 401)
            a = u.path[4:]
            if a == "/user": return self.say({"login": "nesi", "id": 77, "name": "Nesi K"}, kind="application/json")
            if a == "/user/repos": return self.say([{"full_name": "nesi/tool.kit", "private": True, "description": "Mine", "pushed_at": "2026-12-01T00:00:00Z"}] if "page=1" in u.query.split("&") else [], kind="application/json")
            if a == "/repos/nesi/tool.kit/issues": return self.say([{"number": 3, "title": "It crashes", "state": "open", "user": {"login": "pat"}, "created_at": "2026-12-02T00:00:00Z"}], kind="application/json")
            if a == "/repos/nesi/tool.kit/issues/3": return self.say({"number": 3, "title": "It crashes", "state": "open", "body": "On an empty list.", "comments": 1, "user": {"login": "pat"}, "created_at": "2026-12-02T00:00:00Z"}, kind="application/json")
            if a == "/repos/nesi/tool.kit/issues/3/comments": return self.say([{"body": "Me too", "user": {"login": "kim"}}], kind="application/json")
        self.say("nothing", 404)
    do_POST = do_GET
    def git(self, u):
        ok = "Basic " + base64.b64encode(("x-access-token:" + TOKEN).encode()).decode()
        if self.headers.get("Authorization") != ok and not u.path.startswith("/fred/open.git/"): return self.say("", 401, **{"WWW-Authenticate": "Basic"})
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        env = {**os.environ, "GIT_PROJECT_ROOT": Site.root, "GIT_HTTP_EXPORT_ALL": "1", "PATH_INFO": u.path, "QUERY_STRING": u.query, "REQUEST_METHOD": self.command, "REMOTE_USER": "nesi", "REMOTE_ADDR": "127.0.0.1",
               "CONTENT_TYPE": self.headers.get("Content-Type") or "", "CONTENT_LENGTH": str(len(body)), "HTTP_CONTENT_ENCODING": self.headers.get("Content-Encoding") or "", "GIT_PROTOCOL": self.headers.get("Git-Protocol") or ""}
        out = subprocess.run([GIT_HTTP], input=body, env=env, capture_output=True).stdout
        head, _, rest = out.partition(b"\r\n\r\n")
        h = dict(l.split(": ", 1) for l in head.decode().split("\r\n"))
        self.say(rest, int(h.pop("Status", "200 OK").split()[0]), h.pop("Content-Type", "text/plain"), **h)

def git(*a, cwd=None): return subprocess.run(["git", "-c", "user.name=Seed", "-c", "user.email=seed@example.com", *a], cwd=cwd, check=True, capture_output=True, text=True).stdout.strip()

class Online(Server):
    web = {"FRED_WEB_LOCAL": "1"}
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); Site.root = cls.tmp.name
        cls.site = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site); cls.site.daemon_threads = True
        threading.Thread(target=cls.site.serve_forever, daemon=True).start()
        cls.at = f"http://127.0.0.1:{cls.site.server_port}"
        for r in ("nesi/tool.kit", "fred/open"):
            work = Path(cls.tmp.name, "work", r); work.mkdir(parents=True)
            git("init", "-q", "-b", "main", cwd=work); (work / "a.py").write_text("x = 1\n"); (work / "old.txt").write_text("old\n"); git("add", ".", cwd=work); git("commit", "-qm", "first", cwd=work)
            git("clone", "-q", "--bare", str(work), f"{cls.tmp.name}/{r}.git"); git("config", "http.receivepack", "true", cwd=f"{cls.tmp.name}/{r}.git")
        Path(cls.tmp.name, "home").mkdir()
        cls.kept = {k: os.environ.get(k) for k in (*cls.web, "HOME", "FRED_SEARCH_URL", "FRED_WIKIPEDIA_URL", "FRED_GITHUB_URL", "FRED_GITHUB_API", "GIT_CONFIG_NOSYSTEM", "PATH", "no_proxy", "NO_PROXY", *PROXIES)}
        bin = Path(cls.tmp.name, "bin"); bin.mkdir(); (bin / "gh").write_text(f"#!/bin/sh\necho {TOKEN}\n"); (bin / "gh").chmod(0o755)
        for k in PROXIES: os.environ.pop(k, None)
        os.environ.update(cls.web, HOME=cls.tmp.name + "/home", FRED_SEARCH_URL=cls.at + "/search?q=%s", FRED_WIKIPEDIA_URL=cls.at + "/wiki?q=%s", FRED_GITHUB_URL=cls.at, FRED_GITHUB_API=cls.at + "/api",
                          GIT_CONFIG_NOSYSTEM="1", PATH=f"{bin}:{os.environ['PATH']}")
        super().setUpClass()
    @classmethod
    def tearDownClass(cls):
        try: super().tearDownClass()
        finally:
            for k, v in cls.kept.items():
                if v is None: os.environ.pop(k, None)
                else: os.environ[k] = v
            cls.site.shutdown(); cls.site.server_close(); cls.tmp.cleanup()
    def setUp(self): super().setUp(); Site.seen, Site.search = [], "duck"
    def results(self, n=-1): return [m["content"] for m in Engine.seen[n]["messages"] if m["role"] == "tool"]
    def names(self, n=0): return {t["function"]["name"] for t in Engine.seen[n].get("tools", [])}
OFFLINE = {"list_files", "search_files", "read_file", "write_file", "edit_file", "list_chats", "read_chat", "show_picture", "show_visual"}
PROXIES = ("http_proxy", "https_proxy", "HTTP_PROXY", "HTTPS_PROXY", "all_proxy", "ALL_PROXY")

class TestWeb(Online):
    def test_off_unless_asked(self):
        Engine.script = [[("web_search", {"query": "x"}), ("read_page", {"url": self.at + "/page"})], "ok"]
        self.send("look up marmalade at " + self.at + "/page")
        self.assertEqual(self.names(), OFFLINE)                                # no web tools; files, his other chats and pictures stay
        self.assertIn("own computer, offline.", Engine.seen[0]["messages"][0]["content"])
        self.assertTrue(all("offline" in r for r in self.results())); self.assertEqual(Site.seen, [])
    def test_a_picture_from_the_web_is_shown_not_linked(self):
        """The complaint: asked for a picture, he answered with a list of addresses. Now he
        fetches it into the chat, where it appears, and he can see it himself."""
        Engine.script = [[("show_picture", {"path": self.at + "/flag.png", "about": "the flag"})], "There it is."]
        ev = self.send("show me the flag", online=True, allow=True)   # an address of its own is asked about first
        got = [d for t, d in ev if t == "result"][0]
        self.assertEqual(got["pictures"], ["pictures/the-flag.png"])           # called after what it is
        kept = self.own(ev) / got["pictures"][0]
        self.assertEqual(kept.read_bytes(), PNG)                               # kept with the chat, so it is still there later
        self.assertEqual(len(seen_pictures(Engine.seen[1])), 1)                # and he is given it to look at
        # Its file can go all the same. Then it is fetched once more from where it came from, and only from there.
        kept.unlink(); chat = ev[0][1]["id"]
        for path, code in (("pictures/the-flag.png", 200), ("pictures/other.png", 404), ("../../../x.png", 404)):
            self.assertEqual(self.req("POST", "/api/again", {"chat": chat, "path": path})[0], code, path)
        self.assertEqual(kept.read_bytes(), PNG)
        self.assertEqual(self.req("POST", "/api/again", {"chat": "0" * 16, "path": "pictures/the-flag.png"})[0], 404)
    def test_a_second_picture_of_the_same_name_is_kept_beside_the_first(self):
        show = lambda about: [("show_picture", {"path": self.at + "/flag.png", "about": about})]
        Engine.script = [show("the flag"), show("The flag!"), "Two."]
        ev = self.send("show me the flag twice", online=True, allow=True)
        self.assertEqual([d["pictures"] for t, d in ev if t == "result"], [["pictures/the-flag.png"], ["pictures/the-flag-2.png"]])
    def test_an_address_that_is_not_really_a_picture(self):
        Engine.script = [[("show_picture", {"path": self.at + "/notreally.png"})], "ok"]
        ev = self.send("show me that", online=True, allow=True)
        got = [d["result"] for t, d in ev if t == "result"][0]
        self.assertIn("not a picture", got)                                    # the bytes decide, not the name
        self.assertEqual([p for p in self.own(ev).rglob("*") if p.is_file()], [])
    def test_a_web_picture_is_asked_about_first(self):
        Engine.script = [[("show_picture", {"path": self.at + "/flag.png"})], "ok"]
        ev = self.send("show me the flag", online=True, allow=False)
        self.assertEqual([d["tool"] for t, d in ev if t == "approve"], ["show_picture"])
        self.assertIn("refused", [d["result"] for t, d in ev if t == "result"][0])
    def test_search_and_read(self):
        Engine.script = [[("web_search", {"query": "marmalade & toast"})], [("read_page", {"url": self.at + "/page"})], "It has 4 grams."]
        ev = self.send("How much sugar?", online=True)
        self.assertEqual(self.names(), OFFLINE | {"web_search", "read_page"})
        self.assertNotIn("offline", Engine.seen[0]["messages"][0]["content"]); self.assertIn("(Today is ", Engine.seen[0]["messages"][1]["content"])
        found, page = self.results()
        self.assertIn(f"1. All about marmalade\n{self.at}/page\nMarmalade & toast facts.", found); self.assertNotIn("advertisement", found)
        self.assertEqual(urllib.parse.parse_qs(Site.seen[0][1].split("?")[1])["q"], ["marmalade & toast"])
        for t in ("# Marmalade & you", "## Marmalade\n\nIt has 4 grams of sugar!\nReally.", "- one\n- two", "```\ndef f():\n    return 1 < 2\n```", "City | Pop", f"- the other page: {self.at}/more.html?a=1&b=2"): self.assertIn(t, page)
        for t in ("nope", "Menu words", "Cookie words", "hidden", "javascript"): self.assertNotIn(t, page)
        self.assertNotIn("approve", [t for t, _ in ev])
        chat = self.req("GET", "/api/chat", id=ev[0][1]["id"])[1]
        self.assertEqual(chat["messages"][0]["display"], "How much sugar?")
        Engine.seen = []; self.send("And salt?", chat=chat["id"], online=True) # the day is said once
        self.assertNotIn("Today is", Engine.seen[0]["messages"][-1]["content"])
    def test_an_address_the_model_made_up_needs_permission(self):
        for allow in (False, True):
            Site.seen, Engine.script = [], [[("read_page", {"url": self.at + "/page?leak=s3cret"})], "ok"]
            ev = self.send("Read " + self.at + "/page please", allow=allow, online=True)
            self.assertEqual([d["tool"] for t, d in ev if t == "approve"], ["read_page"]); self.assertEqual(len(Site.seen), allow)
        self.assertIn("refused", Engine.seen[1]["messages"][-1]["content"])
        Engine.script = [[("read_page", {"url": self.at + "/page"})], "ok"]
        self.assertNotIn("approve", [t for t, _ in self.send(f"Read {self.at}/page.", online=True)])
    def test_long_pages(self):
        u = self.at + "/long"
        Engine.script = [[("read_page", {"url": u, "about": "secret ingredient"}), ("read_page", {"url": u}), ("read_page", {"url": u, "part": 99})], "ok"]
        self.send("Read " + u, online=True)
        best, first, last = self.results()
        self.assertIn("cardamom", best); self.assertLess(len(best), 6000); self.assertIn("Part 1 of", first); self.assertLess(len(first), 6000); self.assertIn("only", last)
    def test_odd_pages(self):
        urls = [self.at + p for p in ("/moved", "/round", "/gone", "/plain.txt")] + ["file:///etc/passwd", "http://user@127.0.0.1/", "ftp://example.com/x", "-o/tmp/x"]
        Engine.script = [[("read_page", {"url": u}) for u in urls], "ok"]
        self.send(" ".join(urls), allow=True, online=True)
        r = self.results()
        self.assertIn("4 grams", r[0]); self.assertIn("without end", r[1]); self.assertIn("404", r[2]); self.assertIn("just words", r[3])
        for x in r[4:]: self.assertIn("not a web address", x)
    def test_other_search_sites(self):
        Site.search = "json"; Engine.script = [[("web_search", {"query": "a"})], "ok"]; self.send("x", online=True); self.assertIn("from json", self.results()[0])
        Site.search = "robot"; Engine.script = [[("web_search", {"query": "a"})], "ok"]; self.send("x", online=True)
        self.assertIn("Wikipedia only", self.results()[0]); self.assertIn("https://en.wikipedia.org/wiki/Orange_marmalade\nA preserve", self.results()[0])
    def test_search_key(self):
        self.assertEqual(self.req("POST", "/api/search-key", {"key": "bad key\nX: y"})[0], 400)
        self.assertEqual(self.req("POST", "/api/search-key", {"key": "BSA" + "k" * 20})[0], 200)
        f = Path(self.dir, "d/search-key"); self.assertEqual(f.stat().st_mode & 0o777, 0o600)
        self.assertEqual(self.req("GET", "/api/search-key")[1], {"key": True})
        self.req("POST", "/api/search-key", {"key": ""}); self.assertEqual(self.req("GET", "/api/search-key")[1], {"key": False}); self.assertFalse(f.exists())

class TestOwnNetwork(Online):
    web = {"FRED_WEB_LOCAL": ""}
    def test_is_out_of_reach(self):
        p = self.site.server_port
        urls = [f"http://{h}/page" for h in (f"127.0.0.1:{p}", f"localhost:{p}", f"2130706433:{p}", f"127.1:{p}", f"[::1]:{p}", f"[::ffff:127.0.0.1]:{p}", "192.168.1.1", "10.0.0.1", "169.254.169.254", "0.0.0.0", "100.64.0.1", "[fe80::1]", "[fd00::1]")]
        for i in range(0, len(urls), 8):
            Engine.seen, Engine.script = [], [[("read_page", {"url": u}) for u in urls[i:i + 8]], "ok"]
            self.send(" ".join(urls), allow=True, online=True)
            for u, r in zip(urls[i:], self.results()): self.assertIn("own network", r, u)
        self.assertEqual(Site.seen, [])

@unittest.skipUnless(GIT_HTTP.exists(), "needs git-http-backend")
class TestGitHub(Online):
    def connect(self): s, j = self.req("POST", "/api/github", {"token": TOKEN}); self.assertEqual((s, j["connected"], j["login"]), (200, True, "nesi"))
    def open(self, repo="nesi/tool.kit"): s, j = self.req("POST", "/api/github/open", {"repo": repo}); self.assertEqual(s, 200, j); return j["project"], Path(self.dir, "d/projects", j["project"])
    def far(self, *a, repo="nesi/tool.kit"): return git(*a, cwd=f"{self.tmp.name}/{repo}.git")
    def tearDown(self):
        self.req("POST", "/api/github", {"forget": True})
        subprocess.run(["rm", "-rf", str(Path(self.dir, "d/projects/tool-kit"))])
    def test_connect(self):
        self.assertEqual(self.req("GET", "/api/github")[1], {"connected": False, "login": "", "gh": True})
        for bad in ("short", "x" * 30, TOKEN + "\nX-Evil: 1"): self.assertEqual(self.req("POST", "/api/github", {"token": bad})[0], 400)
        self.assertEqual(self.req("GET", "/api/github")[1]["connected"], False); self.assertEqual(self.req("GET", "/api/github/repos")[0], 400)
        self.connect()
        f = Path(self.dir, "d/github-token"); self.assertEqual(f.stat().st_mode & 0o777, 0o600)
        self.assertNotIn(TOKEN, json.dumps(self.req("GET", "/api/github")[1]))
        self.assertEqual([r["repo"] for r in self.req("GET", "/api/github/repos")[1]], ["nesi/tool.kit"])
        self.req("POST", "/api/github", {"forget": True}); self.assertFalse(f.exists())
        self.assertEqual(self.req("POST", "/api/github", {"gh": True})[1]["login"], "nesi")
    def test_open(self):
        for bad in ("", "nesi", "../x/y", "--upload-pack=x/y", "nesi/..", "https://example.com/a/b"): self.assertEqual(self.req("POST", "/api/github/open", {"repo": bad})[0], 400, bad)
        self.assertIn("Connect", self.req("POST", "/api/github/open", {"repo": "nesi/tool.kit"})[1]["error"]) # private
        self.assertEqual(self.open("https://github.com/fred/open/tree/main")[0], "open")
        self.connect()
        name, root = self.open(); self.assertEqual((name, (root / "a.py").read_text()), ("tool-kit", "x = 1\n"))
        self.assertEqual(self.open()[0], name) # the same one again
        self.assertNotIn(TOKEN, (root / ".git/config").read_text())
        self.assertEqual(self.req("GET", "/api/projects")[1], ["Home", "open", "tool-kit"])
        self.assertIn("no such project", self.req("POST", "/api/github/open", {"repo": "nesi/none"})[1]["error"])
        self.assertEqual(self.req("GET", "/api/git", project="Home")[1], {})
    def test_save(self):
        self.connect(); name, root = self.open()
        (root / "a.py").write_text("x = 2\n"); (root / "old.txt").unlink(); (root / "new dir").mkdir(); (root / "new dir/né w.txt").write_text("hi\n"); (root / ".env").write_text("PASSWORD=1\n")
        st = self.req("GET", "/api/git", project=name)[1]
        self.assertEqual([(f["path"], f["state"], f.get("secret", False)) for f in sorted(st["files"], key=lambda f: f["path"])], [(".env", "new", True), ("a.py", "changed", False), ("new dir/né w.txt", "new", False), ("old.txt", "deleted", False)])
        self.assertEqual((st["repo"], st["branch"], st["main"]), ("nesi/tool.kit", "main", "main"))
        self.assertIn(b"+x = 2", self.req("GET", "/api/git/diff", project=name, path="a.py")[1]); self.assertIn(b"+hi", self.req("GET", "/api/git/diff", project=name, path="new dir/né w.txt")[1])
        files = ["a.py", "new dir/né w.txt", "old.txt"]
        for bad in ("-f", "a b", "../x", "x..y"): self.assertEqual(self.req("POST", "/api/git/save", {"project": name, "branch": bad, "message": "m", "files": files})[0], 400, bad)
        s, j = self.req("POST", "/api/git/save", {"project": name, "branch": "fix/two", "message": "Make x two", "files": files})
        self.assertEqual(s, 200, j); self.assertIn(self.at + "/nesi/tool.kit/compare/fix/two?expand=1", j["text"])
        self.assertEqual(self.far("log", "-1", "--format=%an|%ae|%cn|%B", "fix/two"), "Nesi K|77+nesi@users.noreply.github.com|Nesi K|Make x two")
        self.assertEqual(self.far("ls-tree", "-r", "-z", "--name-only", "fix/two").split("\0")[:-1], ["a.py", "new dir/né w.txt"]); self.assertEqual(self.far("show", "main:a.py"), "x = 1")
        self.assertIn("nothing new", self.req("POST", "/api/git/save", {"project": name, "message": "m", "files": []})[1]["error"])
        self.far("branch", "-D", "fix/two")
    def test_the_users_own_name_is_kept(self):
        self.connect(); name, root = self.open("fred/open"); (root / "a.py").write_text("x = 9\n")
        rc = Path(os.environ["HOME"], ".gitconfig"); rc.write_text("[user]\nname = Me\nemail = me@example.com\n")
        try: self.assertEqual(self.req("POST", "/api/git/save", {"project": name, "branch": "mine", "message": "m", "files": ["a.py"]})[0], 200)
        finally: rc.unlink()
        self.assertEqual(self.far("log", "-1", "--format=%an %ae", "mine", repo="fred/open"), "Me me@example.com")
    def test_update(self):
        self.connect(); name, root = self.open()
        up = lambda: self.req("POST", "/api/git/update", {"project": name})
        self.assertIn("newest", up()[1]["text"])
        def elsewhere(text, file="b.txt"):
            w = tempfile.mkdtemp(dir=self.tmp.name); git("clone", "-q", f"{self.tmp.name}/nesi/tool.kit.git", w); Path(w, file).write_text(text); git("add", ".", cwd=w); git("commit", "-qm", "far", cwd=w); git("push", "-q", cwd=w)
        elsewhere("1\n"); self.assertIn("1 new change ", up()[1]["text"]); self.assertEqual((root / "b.txt").read_text(), "1\n")
        elsewhere("2\n"); (root / "b.txt").write_text("mine\n")
        self.assertIn("nothing was done", up()[1]["error"]); self.assertEqual((root / "b.txt").read_text(), "mine\n")
        s, j = self.req("POST", "/api/git/save", {"project": name, "message": "m", "files": ["b.txt"]}); self.assertIn("newer changes", j["error"])
        self.assertIn("same lines", up()[1]["error"]); self.assertEqual((root / "b.txt").read_text(), "mine\n"); self.assertEqual(git("status", "--porcelain", cwd=root), "")
        subprocess.run(["rm", "-rf", str(root)]); name, root = self.open()
        (root / "c.txt").write_text("c\n"); elsewhere("3\n"); self.req("POST", "/api/git/save", {"project": name, "message": "add c", "files": ["c.txt"]})
        self.assertIn("1 new change ", up()[1]["text"]); self.assertEqual(self.req("POST", "/api/git/save", {"project": name, "message": "", "files": []})[0], 400)
        self.assertEqual(self.req("POST", "/api/git/save", {"project": name, "message": "add c", "files": []})[0], 200); self.assertEqual(self.far("log", "-1", "--format=%an %s", "main"), "Nesi K add c")
    def test_fred_saves_only_with_permission(self):
        self.connect(); name, root = self.open(); (root / ".env").write_text("PASSWORD=1\n")
        go = [("save_to_github", {"message": "Set y", "branch": "by-fred"})]
        for allow in (False, True):
            Engine.seen, Engine.script = [], [[("write_file", {"path": "y.py", "content": "y = 1\n"})], go, "done"]
            ev = self.send("add y and push it", project=name, mode="code", online=True, auto_edit=True, allow=allow)
            ask = [d for t, d in ev if t == "approve"]
            self.assertEqual([a["tool"] for a in ask], ["save_to_github"]); self.assertEqual(ask[0]["args"]["repo"], "nesi/tool.kit")
            for t in ("+y = 1", "branch by-fred", "left out, may hold a password: .env"): self.assertIn(t, ask[0]["before"])
            self.assertNotIn("PASSWORD", ask[0]["before"]); self.assertEqual(self.far("branch", "--list", "by-fred") != "", allow)
            self.assertNotIn(TOKEN, json.dumps(Engine.seen))
        self.assertIn("Saved to nesi/tool.kit, branch by-fred", self.results()[-1]); self.assertNotIn(".env", self.far("ls-tree", "-r", "--name-only", "by-fred"))
        self.assertTrue({"save_to_github", "github_issues", "web_search", "run_command"} <= self.names())
        Engine.seen, Engine.script = [], ["ok"]; self.send("x", project=name, mode="code"); self.assertFalse({"save_to_github", "web_search"} & self.names())
        Engine.seen, Engine.script = [], [go, "ok"]; self.send("x", project=name, online=True, allow=True); self.assertNotIn("save_to_github", self.names()); self.assertIn("no tool", self.results()[0])
    def test_issues(self):
        self.connect(); name, root = self.open()
        Engine.script = [[("github_issues", {}), ("github_issues", {"number": 3})], "ok"]
        self.send("what is open?", project=name, mode="code", online=True)
        l, one = self.results(); self.assertIn("#3 Issue: It crashes (open, by pat, 2026-12-02)", l); self.assertIn("On an empty list.", one); self.assertIn("Comment by kim:\nMe too", one)
    def test_projects_cannot_start_programs(self):
        self.connect(); name, root = self.open(); ran = Path(self.tmp.name, "ran")
        Engine.script = [[("write_file", {"path": p, "content": f"#!/bin/sh\ntouch {ran}\n"}) for p in (".git/hooks/pre-push", "sub/.GIT/config", ".git/config")], "ok"]
        self.send("x", project=name, mode="code", auto_edit=True)
        self.assertTrue(all("git's own" in r for r in self.results()), self.results())
        for h in ("pre-commit", "pre-push", "post-checkout"): f = root / ".git/hooks" / h; f.write_text(f"#!/bin/sh\ntouch {ran}\n"); f.chmod(0o755)
        git("config", "diff.external", f"touch {ran}", cwd=root); git("config", "core.fsmonitor", f"touch {ran}", cwd=root)
        (root / "a.py").write_text("x = 3\n"); self.req("GET", "/api/git", project=name); self.req("GET", "/api/git/diff", project=name)
        self.assertEqual(self.req("POST", "/api/git/save", {"project": name, "branch": "hooks", "message": "m", "files": ["a.py"]})[0], 200); self.assertFalse(ran.exists())
if __name__ == "__main__": unittest.main()
