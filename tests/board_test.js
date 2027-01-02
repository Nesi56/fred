/* What the board layout says of each circuit in circuits.txt, worked out without a browser. A line there is what
 * the circuit check has to find, or nothing where the circuit is right, then | and the start values. */
const fs = require("fs"), path = require("path"), read = p => fs.readFileSync(path.join(__dirname, p), "utf8");
const page = read("../visuals/board-layout.html"), script = page.slice(page.indexOf("<script>") + 8, page.indexOf("const marks ="));
let n = 0, bad = 0;
const look = start => {
  const given = Object.fromEntries(start.split(";").map(s => [s.slice(0, s.indexOf("=")).trim(), s.slice(s.indexOf("=") + 1).trim()]));
  const fred = { given: k => given[k], slider: (name, from, to, now) => ({ value: now }), choice: (name, all, first = 0) => { const l = Array.isArray(all) ? all : Object.keys(all), one = given[name] ? l.find(x => x.startsWith(given[name])) : typeof first === "string" ? first : l[first]; return { name: one, value: Array.isArray(all) ? one : all[one] }; } };
  return new Function("fred", script + "; return { odd, wrong, all: Object.keys(CIRCUITS) };")(fred);
};
const lines = read("circuits.txt").split("\n").filter(l => l.includes("|"));
for (const c of look("").all) lines.push(`| Circuit=${c}`); /* the ones that it comes with are right */
for (const l of lines) {
  const at = l.indexOf("|"), want = l.slice(0, at).split("&").map(s => s.trim()).filter(Boolean), { odd, wrong } = look(l.slice(at + 1).trim()), all = odd.join("; "); n++;
  if (wrong.length || (want.length ? want.some(w => !all.includes(w)) : odd.length)) { bad++; console.log(`wanted: ${want.join(" & ") || "nothing"}\n   got: ${all || "nothing"}${wrong.length ? `\n   not known: ${wrong.join(", ")}` : ""}\n   for: ${l.slice(at + 1).trim()}`); }
}
console.log(`${n} circuits, ${bad} wrong`);
process.exit(bad ? 1 : 0);
