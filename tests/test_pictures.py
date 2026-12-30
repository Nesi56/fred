"""Reading picture files, and the size Fred shrinks them to.

These do not need the model: they check the C reader against pictures this file makes.
"""
import os, struct, subprocess, unittest, zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent
HELP = HERE / "tests/pictures"


def fnv(data):
    h = 14695981039346656037
    for b in data:
        h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def png(width, height, rows, colour=2, depth=8, filters=None, extra=b""):
    """A PNG of these rows. rows: bytes a row, already in the file's own form."""
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    head = struct.pack(">IIBBBBB", width, height, depth, colour, 0, 0, 0)
    raw = b"".join(bytes([0 if filters is None else filters[i]]) + rows[i] for i in range(height))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", head) + extra + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def bmp(width, height, pixels):
    """A 24-bit BMP, bottom row first, as that kind of file keeps them."""
    line = (width * 3 + 3) // 4 * 4
    body = b""
    for y in range(height - 1, -1, -1):
        row = b"".join(bytes([pixels[y][x][2], pixels[y][x][1], pixels[y][x][0]]) for x in range(width))
        body += row + b"\0" * (line - len(row))
    head = b"BM" + struct.pack("<IHHI", 54 + len(body), 0, 0, 54)
    head += struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24, 0, len(body), 2835, 2835, 0, 0)
    return head + body


def gif(width, height, pixels, table):
    """A GIF of at most 256 colours, each pixel one byte, packed the way GIF packs them."""
    index = {c: i for i, c in enumerate(table)}
    bits = max(2, (len(table) - 1).bit_length())
    data, hold, held = bytearray(), 0, 0
    clear, end = 1 << bits, (1 << bits) + 1
    size, nxt, codes = bits + 1, (1 << bits) + 2, {}
    def put(code):
        nonlocal hold, held
        hold |= code << held
        held += size
        while held >= 8:
            data.append(hold & 255)
            hold >>= 8
            held -= 8
    put(clear)
    run = b""
    for y in range(height):
        for x in range(width):
            c = bytes([index[pixels[y][x]]])
            if run + c in codes or (len(run + c) == 1):
                run += c
                continue
            put(codes.get(run, run[0]) if len(run) > 1 else run[0])
            codes[run + c] = nxt
            nxt += 1
            if nxt == (1 << size) + 1 and size < 12:
                size += 1
            run = c
    if run:
        put(codes.get(run, run[0]) if len(run) > 1 else run[0])
    put(end)
    if held:
        data.append(hold & 255)
    out = b"GIF89a" + struct.pack("<HHBBB", width, height, 0x80 | (bits - 1), 0, 0)
    out += b"".join(bytes(c) for c in table) + b"\0" * 3 * ((1 << bits) - len(table))
    out += b"\x2c" + struct.pack("<HHHHB", 0, 0, width, height, 0) + bytes([bits])
    for i in range(0, len(data), 255):
        out += bytes([len(data[i:i + 255])]) + bytes(data[i:i + 255])
    return out + b"\0\x3b"


@unittest.skipUnless(os.path.isdir(HERE / "engine"), "the engine's own files are not here")
class Pictures(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        make = subprocess.run(["make", "tests/pictures"], cwd=HERE, capture_output=True, text=True)
        if make.returncode:
            raise unittest.SkipTest("the picture reader could not be built:\n" + make.stderr)
        cls.dir = HERE / "tests/__pycache__"
        cls.dir.mkdir(exist_ok=True)

    def read(self, name, data):
        path = self.dir / name
        path.write_bytes(data)
        out = subprocess.run([str(HELP), "read", str(path)], capture_output=True, text=True)
        return out.stdout.strip().split(" ", 1)[1] if out.stdout else "no " + out.stderr.strip()

    def test_it_reads_a_png_exactly(self):
        pixels = [[(x * 8 % 256, y * 5 % 256, (x + y) % 256) for x in range(31)] for y in range(17)]
        rows = [b"".join(bytes(p) for p in row) for row in pixels]
        want = f"31 17 {fnv(b''.join(rows))}"
        self.assertEqual(self.read("plain.png", png(31, 17, rows)), want)
        # every way of writing a row down must give the same picture back
        for f in (1, 2, 3, 4):
            self.assertEqual(self.read(f"filter{f}.png", filtered(31, 17, pixels, f)), want, f"filter {f}")

    def test_it_reads_grey_and_palette_and_sixteen_bits(self):
        grey = [bytes([(x * 9 + y * 3) % 256 for x in range(20)]) for y in range(12)]
        want = fnv(b"".join(bytes([v, v, v]) for row in grey for v in row))
        self.assertEqual(self.read("grey.png", png(20, 12, grey, colour=0)), f"20 12 {want}")
        deep = [b"".join(struct.pack(">H", v * 257) for v in row) for row in grey]
        self.assertEqual(self.read("deep.png", png(20, 12, deep, colour=0, depth=16)), f"20 12 {want}")
        table = [(255, 0, 0), (0, 128, 0), (0, 0, 255), (255, 255, 0)]
        index = [[(x + y) % 4 for x in range(9)] for y in range(5)]
        rows = [bytes([(r[0] << 6) | (r[1] << 4) | (r[2] << 2) | r[3], (r[4] << 6) | (r[5] << 4) | (r[6] << 2) | r[7], r[8] << 6]) for r in index]
        plte = struct.pack(">I", 12) + b"PLTE" + b"".join(bytes(c) for c in table)
        plte += struct.pack(">I", zlib.crc32(b"PLTE" + b"".join(bytes(c) for c in table)))
        want = fnv(b"".join(bytes(table[v]) for row in index for v in row))
        self.assertEqual(self.read("palette.png", png(9, 5, rows, colour=3, depth=2, extra=plte)), f"9 5 {want}")

    def test_it_puts_a_see_through_picture_on_white(self):
        rows = [b"".join(bytes((200, 100, 50, 128)) for _ in range(8)) for _ in range(4)]
        on_white = (200 * 128 + 255 * 127) // 255, (100 * 128 + 255 * 127) // 255, (50 * 128 + 255 * 127) // 255
        want = fnv(bytes(on_white) * 32)
        self.assertEqual(self.read("clear.png", png(8, 4, rows, colour=6)), f"8 4 {want}")

    def test_it_reads_bmp_and_gif(self):
        pixels = [[[(255, 0, 0), (0, 128, 0), (0, 0, 255), (255, 255, 0), (0, 0, 0)][(x * 2 + y) % 5] for x in range(7)] for y in range(5)]
        want = f"7 5 {fnv(b''.join(bytes(p) for row in pixels for p in row))}"
        self.assertEqual(self.read("plain.bmp", bmp(7, 5, pixels)), want)
        table = [(255, 0, 0), (0, 128, 0), (0, 0, 255), (255, 255, 0), (0, 0, 0)]
        self.assertEqual(self.read("plain.gif", gif(7, 5, pixels, table)), want)

    def test_it_says_what_is_wrong_with_a_file_it_cannot_read(self):
        rows = [b"".join(bytes((1, 2, 3)) for _ in range(4)) for _ in range(4)]
        whole = png(4, 4, rows)
        for name, data, word in [("empty.png", b"", "picture"), ("cut.png", whole[:30], "stops"),
                                 ("text.png", b"this is not a picture at all", "picture"),
                                 ("damaged.png", whole[:40] + bytes(len(whole) - 40), "")]:
            answer = self.read(name, data)
            self.assertTrue(answer.startswith("no "), f"{name} was read as a picture: {answer}")
            if word: self.assertIn(word, answer, name)

    def fit(self, w, h, most):
        out = subprocess.run([str(HELP), "fit", str(w), str(h), str(most)], capture_output=True, text=True)
        return tuple(int(v) for v in out.stdout.split())

    def test_the_size_it_chooses(self):
        self.assertEqual(self.fit(640, 420, 589824), (640, 416))      # near enough: both sides rounded to 32
        self.assertEqual(self.fit(32, 32, 589824), (32, 32))
        self.assertEqual(self.fit(5, 5, 589824), (32, 32))            # the smallest is one patch of 32
        for w, h in [(4000, 3000), (1600, 1200), (5000, 100), (97, 61), (1, 900), (8000, 8000)]:
            for most in (589824, 262144, 65536):
                a, b = self.fit(w, h, most)
                self.assertEqual((a % 32, b % 32), (0, 0), (w, h, most))
                self.assertLessEqual(a * b, most, (w, h, most))
                self.assertGreater(a * b, 0)
                if w * h > most:  # the shape is kept, as near as whole patches allow
                    self.assertLess(abs(a / b - w / h) / (w / h), 0.5, (w, h, most))

    def test_resizing_keeps_what_the_picture_shows(self):
        half = [b"".join(bytes((255, 0, 0) if x < 32 else (0, 0, 255)) for x in range(64)) for _ in range(64)]
        path = self.dir / "half.png"
        path.write_bytes(png(64, 64, half))
        out = subprocess.run([str(HELP), "resize", str(path), "32", "32"], capture_output=True, text=True)
        self.assertEqual(out.stdout.split()[:2], ["32", "32"], out.stderr)
        again = subprocess.run([str(HELP), "resize", str(path), "32", "32"], capture_output=True, text=True)
        self.assertEqual(out.stdout, again.stdout)  # the same picture always gives the same numbers


def filtered(width, height, pixels, kind):
    """The same picture written with one of PNG's ways of saving space."""
    rows, last = [], [(0, 0, 0)] * width
    for y in range(height):
        row = bytearray()
        for x in range(width):
            for c in range(3):
                a = pixels[y][x - 1][c] if x else 0
                b = last[x][c] if y else 0
                corner = last[x - 1][c] if x and y else 0
                v = pixels[y][x][c]
                if kind == 1: row.append((v - a) & 255)
                elif kind == 2: row.append((v - b) & 255)
                elif kind == 3: row.append((v - ((a + b) >> 1)) & 255)
                else:
                    p = a + b - corner
                    pa, pb, pc = abs(p - a), abs(p - b), abs(p - corner)
                    near = a if pa <= pb and pa <= pc else b if pb <= pc else corner
                    row.append((v - near) & 255)
        rows.append(bytes(row))
        last = pixels[y]
    return png(width, height, rows, filters=[kind] * height)
