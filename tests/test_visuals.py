"""The visuals that come with Fred (visuals/): that each says what it is, reaches nothing outside,
and is found, opened and changed the way a user and the model ask for it."""
import html, json, re, shutil, subprocess, unittest
from pathlib import Path
try: from tests.test_fred import Engine, Server, said
except ImportError: from test_fred import Engine, Server, said

FOLDER = Path(__file__).resolve().parent.parent / "visuals"
GROUPS = ["Space", "Physics", "Electrical engineering", "Trigonometry", "Board design"]
PAGES = {f.stem: f.read_text() for f in sorted(FOLDER.glob("*.html"))}
def line(page, what): # of the comment at its top
    found = re.findall(rf"^{what}: (.+)$", page.split("-->")[0], re.M)
    return found[0] if len(found) == 1 else None

class TestFiles(unittest.TestCase):
    def test_every_one_says_what_it_is(self):
        places = {}
        for name, page in PAGES.items():
            with self.subTest(name=name):
                self.assertRegex(name, r"^[a-z0-9-]{3,40}$")
                self.assertTrue(page.startswith("<!--\n"))
                for what, most in (("title", 50), ("about", 420), ("asked", 180), ("also", 300)): self.assertTrue(0 < len(line(page, what) or "") <= most, what)
                group, place = line(page, "group").rsplit(" ", 1)
                self.assertIn(group, GROUPS); places.setdefault(group, []).append(int(place))
                self.assertNotIn("\x01", page)                                  # Fred tells them apart by it when he unpacks them
        for group, l in places.items(): self.assertEqual(sorted(l), list(range(1, len(l) + 1)), group)
        self.assertEqual(len({line(p, "title") for p in PAGES.values()}), len(PAGES))
        asked = [a for p in PAGES.values() for a in line(p, "asked").split(", ")]
        asked += [a.removeprefix("=") for p in PAGES.values() for a in (line(p, "everyday") or "").split(", ") if a]
        self.assertEqual(sorted(asked), sorted(set(asked)))                                 # or "show me that" would mean two of them
    def test_their_controls_are_the_ones_they_have(self): # he sets them by these names
        for name, page in PAGES.items():
            with self.subTest(name=name):
                told, script = line(page, "controls") or "", page.split("-->")[1]
                self.assertLess(len(told), 480)
                names = re.findall(r'fred\.(?:slider|choice)\("([^"]+)"', script) + re.findall(r'fred\.number\("([^"]+)", "[^"]*", .*, \w+\);$', script, re.M)
                for n in names: self.assertIn(n, told)
                self.assertEqual(bool(names), bool(told))
    def test_what_the_words_of_a_message_set_is_there_to_be_set(self): # "high pass => Filter=high pass, RC | ..."
        some = 0
        for name, page in PAGES.items():
            for rule in (line(page, "fits") or "").split(" | ") if line(page, "fits") else []:
                with self.subTest(name=name, rule=rule):
                    words, sets = rule.split(" => "); self.assertTrue(words.strip()); some += 1
                    for one in [] if sets == "-" else sets.split("; "):
                        control, value = one.split("=", 1)
                        if (name, control) in (("hohmann-transfer", "From"), ("hohmann-transfer", "To")): found = [None, "Mercury / Venus / Earth / Mars / Jupiter / Saturn"]
                        else: found = re.search(rf"(?:^|; ){re.escape(control)} \((.+?), now ", line(page, "controls")); self.assertTrue(found, control)
                        if " to " in found[1] and " / " not in found[1]: self.assertTrue(float(found[1].split()[0].rstrip("%°")) <= float(value) <= float(found[1].split(" to ")[1].split()[0].rstrip("%°")), one)
                        else: self.assertIn(value, found[1].split(" / "))
        self.assertGreater(some, 60)
    def test_the_pins_fit_the_shapes(self):
        table = PAGES["board-layout"].split("const PINS = {")[1].split("\n};")[0]
        lines = re.findall(r'^  "([^"]+)": "(\S+) ([^"]+)",$', table, re.M)
        self.assertEqual(len(lines), table.count("\n"))
        seen = []
        for parts, shape, pins in lines:
            with self.subTest(parts=parts):
                many = {"TO92": 3, "TO220": 3, "SOT23": 3, "SOT223": 4}.get(shape) or int(re.sub(r"\D", "", shape))
                self.assertEqual(len(pins.split()), many); seen += [(p, many) for p in parts.split()]
        self.assertEqual(len(seen), len(set(seen)))                                         # each part has one set of pins for a shape
    @unittest.skipUnless(shutil.which("node"), "needs node")
    def test_the_board_finds_what_is_wrong_in_a_circuit_and_nothing_in_a_right_one(self):
        r = subprocess.run(["node", FOLDER.parent / "tests/board_test.js"], capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
    def test_they_reach_nothing_and_use_the_parts(self):
        for name, page in PAGES.items():
            with self.subTest(name=name):
                self.assertIsNone(re.search(r"https?://|\bimport\b|\bfetch\(|XMLHttp|WebSocket|localStorage|\beval\(|src=", page))
                self.assertEqual(page.count("<script>"), 1); self.assertTrue(page.rstrip().endswith("</script>"))
                self.assertIn("fred.drawing(", page + ("fred.drawing(" if "fred.graph(" in page else ""))

class TestReady(Server):
    def show(self, *calls, says=(), wrong=(), text="show me", **kw):
        """What he was told, what the user is shown, and the chat's folder."""
        Engine.seen, Engine.script = [], [*([("show_visual", c)] for c in calls), "Drag it."]
        ev = self.send(text, says=says, wrong=wrong, **kw)
        return [m["content"] for m in Engine.seen[-1]["messages"] if m["role"] == "tool"][-len(calls):], [v for t, d in ev if t == "result" for v in d.get("visuals", [])], self.own(ev), ev
    def page(self, chat, path): return self.req("GET", "/api/visual", raw=True, chat=chat, path=path)[1].decode()

    def test_the_list(self):
        all = self.req("GET", "/api/ready")[1]
        self.assertEqual({v["name"] for v in all}, set(PAGES))
        self.assertEqual(list(dict.fromkeys(v["group"] for v in all)), GROUPS)
        for v in all:
            for what in ("title", "about", "also"): self.assertEqual(v[what], line(PAGES[v["name"]], what))
        # he is told of every one of them, in the same order
        self.send("hi")
        told = next(t["function"]["description"] for t in Engine.seen[-1]["tools"] if t["function"]["name"] == "show_visual")
        names = re.sub(r" \(.*?\)", "", re.search(r"with its name in ready, and no html. They are:\n(.*)\.\n", told).group(1)).split(", ")
        self.assertEqual(names, [v["name"] for v in all])

    def test_he_opens_one(self):
        told, shown, own, ev = self.show({"title": "Hohmann transfer", "ready": "hohmann-transfer"}, says=["Its controls: Around (Earth / Mars, now Earth)."])
        self.assertEqual(shown, ["visuals/hohmann-transfer.html"])
        self.assertEqual([d["titles"] for t, d in ev if t == "result"], [["Hohmann transfer"]])
        self.assertIn(line(PAGES["hohmann-transfer"], "about"), told[0]); self.assertIn("Its controls: Around (Earth / Mars, now Earth).", told[0]); self.assertIn("once more with ready and start", told[0])
        kept = (own / shown[0]).read_text()
        self.assertTrue(kept.startswith('<meta http-equiv="Content-Security-Policy"')); self.assertTrue(kept.endswith(PAGES["hohmann-transfer"]))
        served = self.page(own.name, shown[0])
        self.assertEqual(served.index('<meta name="fred" content="ready">') < served.index("window.fred"), True)

    def test_however_he_names_it(self):
        for name, want in (("Hohmann transfer", "hohmann-transfer"), ("hohmann", "hohmann-transfer"), ("visuals/lens.html", "lens"), ("unit_circle", "unit-circle"), ("555 timer pcb", "board-layout"),
                           ("Why sin² + cos² is always 1", "sine-cosine-squares"), ("PID controller", "pid-control"), ("op amp", "op-amp"), ("Carnot", "heat-engine")):
            with self.subTest(name=name):
                told, shown, _, _ = self.show({"title": "x", "ready": name})
                self.assertEqual(shown, [f"visuals/{want}.html"], told)
        told, shown, _, _ = self.show({"title": "x", "ready": "the black hole thing"})     # there are four: he is to say which
        self.assertEqual(shown, []); self.assertIn("The closest are", told[0]); self.assertIn("black-hole-", told[0])
        told, shown, _, _ = self.show({"title": "x", "ready": "qwertz"})
        self.assertEqual(shown, []); self.assertIn("none of the finished ones is called that. Write one yourself, in html.", told[0])
        told, shown, own, _ = self.show({"title": "Mine", "ready": "none", "html": "<script>fred.number('a', 'N', () => 1)</script>"}) # he filled in everything
        self.assertEqual(shown, ["visuals/mine.html"])

    def test_it_begins_with_the_values_that_were_asked_for(self):
        for start, want in (('Around=Mars; Height of the first orbit=300', "Around=Mars; Height of the first orbit=300"), ({"Around": "Mars", "Mass": 3.5}, "Around=Mars; Mass=3.5; "), ('a="><script>alert(1)</script>\n&b=2', 'a="><script>alert(1)</script> &b=2')):
            with self.subTest(start=start):
                _, shown, own, _ = self.show({"title": "x", "ready": "hohmann-transfer", "start": start})
                served = self.page(own.name, shown[0]); tag = re.search(r'<meta name="start" content="([^">]*)">', served)
                self.assertEqual(html.unescape(tag.group(1)), want); self.assertLess(tag.start(), served.index("window.fred")); self.assertNotIn("<script>alert", served)
        self.assertNotIn('name="start" content', re.sub(r"<script>.*?</script>", "", self.page(own.name, self.show({"title": "x", "ready": "lens", "start": " ; "}, chat=own.name)[1][0]), flags=re.S))

    def test_the_second_takes_the_place_of_the_first(self):
        one, two = {"title": "x", "ready": "spring"}, {"title": "x", "ready": "spring", "start": "Mass=3"}
        told, shown, own, ev = self.show(one, two)
        self.assertEqual([d.get("instead") for t, d in ev if t == "result"], [None, shown[0]])
        self.assertEqual([p.name for p in (own / "visuals").iterdir()], [Path(shown[1]).name]); self.assertNotIn("If the user named values", told[1])
        _, shown, own, ev = self.show(two, {**two, "start": "Mass=9"})                       # two to compare stay side by side
        self.assertEqual(([d.get("instead") for t, d in ev if t == "result"], len(list((own / "visuals").iterdir()))), ([None, None], 2))
        _, shown, own, ev = self.show({**two, "start": "Weight=3"}, two, says=["It has no control called Weight."]) # but not one that did not take its value
        self.assertEqual([d.get("instead") for t, d in ev if t == "result"], [None, shown[0]])
        _, shown, own, ev = self.show(one, {"title": "x", "ready": "pendulum"})
        self.assertEqual(len(list((own / "visuals").iterdir())), 2)

    def test_he_comes_to_his_answer(self):
        """Asked for a black hole, the small model opened all four that there are, then the same again, and never said a word."""
        Engine.own = True
        got, times, ev = self.asked("show me a black hole"); self.assertEqual((times, Engine.seen[0]["tool_choice"]), (1, "none")) # it is all that was asked for
        got, times, ev = self.asked("show me how a black hole of 3 Suns bends light"); self.assertNotIn("tool_choice", Engine.seen[0]) # there he has something to do
        divider = {"title": "x", "ready": "voltage-divider", "start": "Supply=5; Output=3.3"}; enough = "Not run: the user has it, and it stays as it is. Answer the user now, in words."
        for text, says, done in (("show me a voltage divider that makes 3.3 V out of 5 V", "Output: 3.3 V; Heat: 1 mW.", 1), ("show me a voltage divider that makes 3.3 V out of 5 V", "Output: 3.35 V; Heat: 13.3 mW.", 0), ("show me a voltage divider that makes 3.3 V out of 48 V", "Output: 3.3 V.", 0)):
            with self.subTest(text=text, says=says): # every value that was named is there: as it is set, or as what comes out. 48 V is only the most there could be
                for call in (("show_visual", {**divider, "start": "Supply=5"}), ("show_visual", {"title": "x", "old_text": "12", "new_text": "5"}), ("read_file", {"path": "visuals/voltage-divider.html"})):
                    Engine.seen, Engine.script = [], [[("show_visual", divider)], [call], "Drag it."]; self.send(text, says=[f"Its controls: Supply (1 V to 48 V, now 5 V).\nIt says now: {says}"])
                    told = [m["content"] for m in Engine.seen[-1]["messages"] if m["role"] == "tool"]; self.assertEqual((told[1] == enough, Engine.seen[-1].get("tool_choice") == "none"), (bool(done), bool(done)), told[1])
        told, shown, own, ev = self.show(divider, {"title": "x", "ready": "pendulum"}, text="show me a voltage divider that makes 3.3 V out of 5 V and a pendulum", says=["It says now: Output: 3.3 V; Supply: 5 V."]); self.assertEqual(len(shown), 2) # there was more in the message
        look, fall = {"title": "x", "ready": "black-hole-look"}, {"title": "x", "ready": "black-hole-fall"}
        told, shown, own, ev = self.show(look, fall, {**look, "title": "y"})
        self.assertEqual((len(shown), told[2], Engine.seen[-1]["tool_choice"]), (2, "Not run: the user has it, and it stays as it is. Answer the user now, in words.", "none"))
        told, shown, own, ev = self.show(look, {**look, "start": "Show=motion toward and away from you"}, {**look, "start": "Outer edge of the disk=6"}); self.assertEqual(len(shown), 3) # with other values it is another
        every = [{"title": "x", "ready": n} for n in sorted(PAGES)[:8]]
        told, shown, own, ev = self.show(*every[:7]); self.assertEqual(len(shown), 6); self.assertTrue(told[6].startswith("Not run"), told[6])
        self.assertEqual(len(self.show(look, chat=own.name)[1]), 1)                          # the next message begins anew
    def test_he_learns_how_to_lay_out_a_board_when_he_needs_it(self):
        told, shown, own, ev = self.show({"title": "Amp", "ready": "board-layout"}, {"title": "Amp", "ready": "board-layout", "start": "Parts=U1 DIP8 LM386; Nets=VCC U1.6"}, {"title": "Amp", "ready": "board-layout", "start": "Parts=U1 DIP8 LM386, J1 HDR2; Nets=VCC U1.6 J1.1"})
        self.assertIn(line(PAGES["board-layout"], "hint"), told[0]); self.assertEqual(len(list((own / "visuals").iterdir())), 1)
        self.send("hi"); self.assertNotIn("HDR2X3", json.dumps(Engine.seen[-1]["tools"]))    # every chat would have to read it

    def test_a_circuit_that_cannot_work_is_not_shown(self): # he learns what is wrong with it, and has two more tries
        board = lambda n: {"title": "x", "ready": "board-layout", "start": f"Parts=R1 0805 {n}k; Nets=A R1.1, B R1.2"}
        flaw = lambda s: f"It says now: 1.\nNot right yet: {s}."
        told, shown, own, ev = self.show(board(1), board(2), says=[flaw("nothing feeds D1"), "It says now: 2."])
        self.assertTrue(told[0].startswith("Error: this cannot work, so the user has not seen it. Not right yet: nothing feeds D1.\nCall show_visual once more with ready"), told[0])
        self.assertEqual(shown, ["visuals/board-layout.html"]); self.assertIn("R1 0805 2k", (own / shown[0]).read_text()); self.assertEqual(len(list((own / "visuals").iterdir())), 1)
        told, shown, own, ev = self.show(board(1), board(2), board(3), says=[flaw("a"), flaw("b"), flaw("c")])      # rather that than nothing
        self.assertEqual(shown, ["visuals/board-layout.html"]); self.assertIn("R1 0805 3k", (own / shown[0]).read_text()); self.assertIn("Not right yet: c.", told[2]); self.assertIn("Say plainly what is not right yet.", told[2])
        told, shown, own, ev = self.show(board(1), board(2), says=[flaw("a"), "It says now: 2."], chat=own.name); self.assertTrue(told[0].startswith("Error"), told[0]) # he has them anew with each message

    def test_he_changes_one(self):
        _, shown, own, _ = self.show({"title": "x", "ready": "lens"})
        title = 'fred.slider("Focal length"'; self.assertIn(title, PAGES["lens"])
        told, now, _, _ = self.show({"title": "x", "old_text": title, "new_text": 'fred.slider("Length to the focus"'}, chat=own.name, wrong=["No."])
        told = [m["content"] for m in Engine.seen[-1]["messages"] if m["role"] == "tool"][-2:]; self.assertIn("it was tried in the browser first", told[0]) # like any page of his own
        self.assertIn("It is in the chat now", told[1])                                      # he did not go on with it, so it is shown as it is
        _, shown, own, _ = self.show({"title": "x", "ready": "lens"})
        _, now, _, _ = self.show({"title": "My lens", "old_text": title, "new_text": 'fred.slider("Length to the focus"'}, chat=own.name)
        served = self.page(own.name, now[0])
        self.assertEqual((now, served.count('content="ready"'), 'content="changed"' in served, "Length to the focus" in served), (["visuals/my-lens.html"], 0, True, True))

    def test_he_need_not_think_first_to_open_one(self):
        Engine.own = True
        self.show({"title": "x", "ready": "spring"}); self.assertEqual([r["reasoning_effort"] for r in Engine.seen], ["off", "off"])

    def test_the_user_opens_one_without_him(self):
        chat = self.chat()
        got = self.req("POST", "/api/ready", {"chat": chat, "name": "lens"})[1]
        self.assertEqual(got, {"asked": "Show me: Lens and image", "path": "visuals/lens.html", "title": "Lens and image", "text": line(PAGES["lens"], "about")})
        self.assertEqual(Engine.seen, [])
        m = self.req("GET", "/api/chat", id=chat)[1]["messages"]
        self.assertEqual([x["role"] for x in m], ["user", "assistant", "tool", "assistant"]); self.assertEqual((m[2]["visuals"], m[2]["titles"]), (["visuals/lens.html"], ["Lens and image"]))
        self.assertEqual(self.req("POST", "/api/ready", {"chat": chat, "name": "lens"})[1]["path"], "visuals/lens-2.html")
        Engine.script = ["It is upside down."]
        self.send("why is the image upside down?", chat=chat)                                 # and he knows what is there
        seen = Engine.seen[0]["messages"]
        self.assertEqual([x["role"] for x in seen[1:]], ["user", "assistant", "tool", "assistant"] * 2 + ["user"])
        self.assertEqual(seen[2]["tool_calls"][0]["id"], seen[3]["tool_call_id"]); self.assertEqual(json.loads(seen[2]["tool_calls"][0]["function"]["arguments"])["ready"], "lens")
        self.assertIn("visuals/lens.html", seen[3]["content"])

    def asked(self, text, *script, **kw):
        """A message, what he got of it, the calls he was asked for, and the events."""
        Engine.seen, Engine.script = [], list(script) or ["Well."]
        ev = self.send(text, **kw)
        return [m["content"] for m in Engine.seen[0]["messages"] if m["role"] == "user"][-1], len(Engine.seen), ev
    def test_a_plain_request_opens_it_at_once(self):
        for text, want in (("show me the Hohmann transfer", "hohmann-transfer"), ("What does a black hole look like?", "black-hole-look"), ("can you show me the trig identities please", "trig-identities"), ("I want to see a voltage divider", "voltage-divider"), ("visualize a PCB layout", "board-layout"), ("show me how a buck converter works", "buck-converter")):
            with self.subTest(text=text):
                got, times, ev = self.asked(text, "Drag it.")
                self.assertEqual(([v for t, d in ev if t == "result" for v in d.get("visuals", [])], times), ([f"visuals/{want}.html"], 1)) # he was not asked what to do, only what to say about it
                self.assertNotIn("finished visual", got)
                m = Engine.seen[0]["messages"]
                self.assertEqual([x["role"] for x in m[-3:]], ["user", "assistant", "tool"]); self.assertEqual(json.loads(m[-2]["tool_calls"][0]["function"]["arguments"]), {"title": line(PAGES[want], "title"), "ready": want})
                self.assertEqual("".join(d["text"] for t, d in ev if t == "text"), "Drag it."); self.assertNotIn("call show_visual", m[-1]["content"]) # there is nothing more to do with it
        again, times, ev = self.asked("and now show me the Hohmann transfer", "Again.", chat=ev[0][1]["id"]) # in a chat that goes on as well
        self.assertEqual(([v for t, d in ev if t == "result" for v in d.get("visuals", [])], times), (["visuals/hohmann-transfer.html"], 1))
    def test_everyday_words_find_it(self): # not everybody knows what it is called
        for text, want in (("Show me how cars crash", "collision"), ("Show me why a straw looks bent in water", "refraction"), ("show me how an ambulance siren changes its pitch", "doppler"), ("show me gears", "gear-ratio"), ("show me how electricity flows", "ohms-law"), ("show me how coffee cools", "cooling-drink")):
            with self.subTest(text=text):
                got, times, ev = self.asked(text)
                self.assertEqual(([v for t, d in ev if t == "result" for v in d.get("visuals", [])], times), ([f"visuals/{want}.html"], 1))
        self.assertIn("(A finished visual may fit: collision. ", self.asked("show me a racing game where cars crash")[0])     # he is to think about it
        for text in ("show me a password generator", "show me a laser beam", "show me how the landing gear of a plane works", "show me how to make iced coffee", "show me something cool", "show me how a cooling tower works"):
            with self.subTest(text=text): got = self.asked(text)[0]; self.assertNotIn("may fit", got); self.assertIn("None of the finished ones is about this", got)
        for text in ("Two cars crash in my story. What happens next?", "My coffee cools too fast, what can I do?", "How do I tune the radio in my car?"):
            with self.subTest(text=text): self.assertEqual(said(self.asked(text)[0]), text)                                  # nobody wants to see anything
    def test_it_opens_with_what_was_asked_for(self):
        for text, name, start in (("show me a high pass filter", "filter", "Filter=high pass, RC"), ("show me an LC low pass filter", "filter", "Filter=low pass, LC"), ("show me a pendulum on the moon", "pendulum", "On=Moon"), ("show me a Hohmann transfer to Mars", "hohmann-transfer", "Around=Sun; From=Earth; To=Mars"), ("show me the double slit experiment", "double-slit", None),
                                  ("show me an s orbital", "orbitals", "Shape=s"), ("what\u2019s an inelastic collision look like?", "collision", "Bounce=0"), ("show me total internal reflection", "refraction", "Above=glass; Below=air; Angle of the light=50"), ("show me charging and discharging a capacitor", "capacitor-charging", "Switch=charge")):
            with self.subTest(text=text):
                got, times, ev = self.asked(text)
                self.assertEqual((times, json.loads(Engine.seen[0]["messages"][-2]["tool_calls"][0]["function"]["arguments"])), (1, {"title": line(PAGES[name], "title"), "ready": name, **({"start": start} if start else {})}))
        for text, told in (("what does a high pass filter do with 1k and 10 nF?", 'call show_visual with "ready": "filter" and "start": "Filter=high pass, RC" before you write anything.'), ("design a circuit board for an LM386 amplifier with a 9 V battery", 'call show_visual with "ready": "board-layout" and "start": "Circuit=audio amplifier with an LM386" before you write anything.')):
            with self.subTest(text=text): self.assertIn(told, self.asked(text)[0])
        self.assertNotIn('"start"', self.asked("show me the Hohmann transfer from Mars to Earth")[0]) # which way round is for him to read
    def test_he_forgets_to_say_which_one(self):
        for text, call, want in (("design a circuit board for an LM386 amplifier with a 9 V battery", {"title": "LM386 board", "start": "Circuit=audio amplifier with an LM386"}, "board-layout"), ("hi", {"title": "Voltage divider", "start": "Supply=5"}, "voltage-divider")):
            with self.subTest(text=text): self.assertEqual(self.show(call, text=text)[1], [f"visuals/{want}.html"])
        told, shown, _, _ = self.show({"title": "The LM386 board"}, text="design a circuit board for an LM386 amplifier with a 9 V battery")
        self.assertEqual((told, shown), (["Error: html is missing. Say which of the finished ones in ready, such as board-layout, or give a whole page of your own in html."], []))
    def test_he_is_told_which_one_may_fit_and_what_it_can_be_set_to(self):
        got, times, ev = self.asked("show me a voltage divider that makes 3.3 V out of 5 V")
        self.assertEqual([t for t, d in ev if t == "result"], [])                               # there is something to think about: he is to do it
        self.assertIn("(A finished visual may fit: voltage-divider. ", got); self.assertIn("such as Supply=...; Output=.... Do not work out a part yourself: a result that is wanted, such as Output, goes in as it is, and the page finds what gives it. The names of its controls are: " + line(PAGES["voltage-divider"], "controls") + ".)", got)
        shown = self.req("GET", "/api/chat", id=ev[0][1]["id"])[1]["messages"][0]
        self.assertEqual(shown["display"], "show me a voltage divider that makes 3.3 V out of 5 V")
        got = self.asked("design a circuit board with two LEDs and a button and show me")[0]
        self.assertIn("(A finished visual may fit: board-layout. ", got); self.assertIn(line(PAGES["board-layout"], "hint"), got)
        got = self.asked("I would like to see black holes, and explain the Hohmann transfer and a PID controller to me")[0]
        self.assertRegex(got, r"may fit: [a-z-]+, [a-z-]+"); self.assertNotIn("controls", got)   # more than one: only their names
        got = self.asked("I need a PCB with an LED and its resistor")[0]                         # what is named first comes first
        self.assertIn("(Finished visuals that may fit: board-layout, led-resistor. ", got); self.assertIn("Of board-layout: " + line(PAGES["board-layout"], "hint"), got)
        self.assertIn("(A finished visual may fit: hohmann-transfer. ", self.asked("what is the Hohmann transfer?")[0])
        got = self.asked("show me how a sewing machine works")[0]
        self.assertIn("(If a visual helps here, call show_visual before you write anything.", got); self.assertNotIn("may fit", got)
        for text in ("What does a sewing machine look like?", "draw me a sewing machine", "visualize the names of the files in a tree", "show me the function y = x^2 - 3"):
            with self.subTest(text=text): self.assertIn("(If a visual helps here", self.asked(text)[0])
    def test_otherwise_he_is_told_nothing(self):
        for text in ("In another chat you made me a CSV of the planets. Look at it and tell me which one is the largest.", "see if this is right: the spring is in May", "take a look at my pendulum code", "show me the code for a linked list", "Show me a Python function that sorts numbers", "Show me the files you have read",
                     "hi", "write a poem about a pendulum", "show me a picture of a black hole", "find me photos of a pendulum and show them", "how tall is the Eiffel Tower?", "show me the transformer. " + "It is a long story. " * 40):
            with self.subTest(text=text[:60]):
                got, times, ev = self.asked(text)
                self.assertEqual((said(got), times, [d["name"] for t, d in ev if t == "result"]), (text, 1, ["list_chats"] * text.startswith("In another chat")))
        chat = self.chat({"notes.txt": b"abc"}) # with a file, that is what it is about
        got = self.asked("show me the spring", chat=chat, files=["sent/notes.txt"])
        self.assertNotIn("visual", got[0]); self.assertEqual([t for t, d in got[2] if t == "result"], [])
    def test_he_is_told_how_to_show_the_last_one_with_other_values(self):
        chat = self.asked("show me a pendulum on the moon")[2][0][1]["id"]
        got = self.asked("and now with a length of 2 m", chat=chat)[0]
        self.assertIn("(The visual above is pendulum, begun with On=Moon. If the user wants to see it with other values, call show_visual with ready and with all of its values in start. Change no file for that.", got)
        self.assertIn(line(PAGES["pendulum"], "controls"), got)
        for text in ("thanks!", "why is that?"):
            with self.subTest(text=text): self.assertEqual(said(self.asked(text, chat=chat)[0]), text)
        self.assertEqual(said(self.asked("and now with a length of 2 m")[0]), "and now with a length of 2 m")
    def test_a_result_that_was_wanted_takes_the_place_of_the_first_try(self):
        one = {"title": "x", "ready": "voltage-divider", "start": "Supply=5; Lower=6.6k"}
        told, shown, own, ev = self.show(one, {**one, "start": "Supply=5; Output=3.3"})
        self.assertIn("If the user wanted a certain result (Output) and this is not it, call show_visual once more with Output=... in start", told[0]); self.assertNotIn("once more", told[1])
        self.assertEqual([d.get("instead") for t, d in ev if t == "result"], [None, shown[0]])
        _, shown, own, ev = self.show({**one, "start": "Supply=5; Output=9"}, {**one, "start": "Supply=12; Output=9"}, says=["It cannot reach Output 9 V with these values."])
        self.assertEqual([d.get("instead") for t, d in ev if t == "result"], [None, shown[0]])
        _, shown, own, ev = self.show(one, {**one, "start": "Supply=9; Lower=1k"})           # two to compare
        self.assertEqual([d.get("instead") for t, d in ev if t == "result"], [None, None])
    def test_one_of_them_is_no_file(self):
        for call in (("search_files", {"query": "board-layout"}), ("read_file", {"path": "board-layout.md"}), ("read_file", {"path": "visuals/board-layout.html"})):
            with self.subTest(call=call):
                self.asked("hi", [call], "Well.")
                self.assertIn("board-layout is no file: it is a visual that comes with Fred. To show it, call show_visual with that name in ready.", Engine.seen[-1]["messages"][-1]["content"])
        chat = self.asked("show me a pendulum")[2][0][1]["id"]                                   # nor is one that was shown something he looks for
        self.asked("hi", [("search_files", {"query": "pendulum swing length"})], "Well.", chat=chat); self.assertEqual(Engine.seen[-1]["messages"][-1]["content"], "Nothing matched.")
        self.asked("hi", [("read_file", {"path": "visuals/pendulum.html"})], "Well.", chat=chat); self.assertIn("fred.slider", Engine.seen[-1]["messages"][-1]["content"])
    def test_he_does_not_search_for_the_same_in_ever_other_words(self):
        chat = self.chat({"notes.txt": b"The red cart is heavy.\n"})
        look = lambda *queries: (self.asked("hi", *([("search_files", {"query": q})] for q in queries), "Well.", chat=chat), [m["content"] for m in Engine.seen[-1]["messages"] if m["role"] == "tool"][-len(queries):])[1]
        got = look("blue", "blue cat", "a cat that is blue", "cart")
        self.assertEqual(got[:2], ["Nothing matched."] * 2); self.assertIn("[This is what you found before. Other words will not find more, so stop searching. Answer the user now", got[2]); self.assertNotIn("before", got[3])
        got = look("cart", "red cart", "blue", "cart heavy")                                    # what is new between them makes it worth going on
        self.assertNotIn("stop searching", "".join(got))
    def test_in_code_mode_he_decides(self): # there "the filter" may be a function in the project
        got, times, ev = self.asked("show me the filter", mode="code")
        self.assertEqual([t for t, d in ev if t == "result"], []); self.assertIn("(A finished visual may fit: filter. ", got)
        self.assertEqual(said(self.asked("show me the login function", mode="code")[0]), "show me the login function")
    def test_he_is_given_the_pins_of_the_chips_that_are_named(self):
        got = self.asked("How do I wire an NE555P and a 2N3904 on a breadboard?")[0]
        self.assertIn("(From a table, and certain. Pins by number: NE555 (DIP8): 1 GND, 2 TRIG, 3 OUT, 4 RESET, 5 CTRL, 6 THR, 7 DIS, 8 VCC; 2N3904 (TO92): 1 E, 2 B, 3 C.)", got)
        got = self.asked("drive a motor with an SN754410 or an L293D or l293", mode="code")[0]   # once, and in code as well
        self.assertEqual(got.count("EN12"), 1)
        self.assertEqual(self.asked("I have an ATmega328P-AU here")[0].count("ATMEGA328 ("), 2)  # it comes in two shapes
        self.assertEqual(self.asked("a board with a 7805, 7812, 7905, lm317, lm386, 4017 and ne555")[0].count("): 1 "), 4) # not a whole data book
        for text in ("I owe him 555 dollars and 7805 cents", "it is a 2N39 or so", "LM3860 and XNE555 are others"):
            with self.subTest(text=text): self.assertEqual(said(self.asked(text)[0]), text)

    def test_what_cannot_be_opened(self):
        chat = self.chat()
        for body, code in (({"chat": chat, "name": "nope"}, 404), ({"chat": "0123456789abcdef", "name": "lens"}, 404), ({"chat": "../x", "name": "lens"}, 404), ({"name": "lens"}, 404), ({}, 404)):
            with self.subTest(body=body): self.assertEqual(self.req("POST", "/api/ready", body)[0], code)
        self.assertEqual(self.req("POST", "/api/ready", {"chat": chat, "name": "lens"}, headers={})[0], 403)  # from another page
        self.assertEqual(self.req("GET", "/api/chat", id=chat)[1]["messages"], [])

if __name__ == "__main__": unittest.main()
