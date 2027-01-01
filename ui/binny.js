/* Binny, the workbench for taking programs apart. Fred starts and stops it here. It opens in a
 * tab of its own, because it does not let itself be shown inside another page. */
const Binny = (() => {
  const HERE = ["localhost", "127.0.0.1", "[::1]"].includes(location.hostname); /* it can only be reached on the computer it runs on */
  let on = false, is = { state: "off", said: "" }, tab = null, asked = false, wrong = "", timer = 0;
  const project = () => $("project").value;

  /* What the script had to say: sentences, and under some an address to read or a command to run. */
  function said() {
    const box = $("binny-said"); box.replaceChildren();
    const parts = is.said.split(/\n\s*\n/).map(s => s.trim()).filter(s => s && !/^(Binny is at|Binny has stopped|Binny now|Downloading)/.test(s));
    for (const [i, part] of parts.entries()) for (const line of part.split("\n")) {
      if (line.startsWith("https://")) { const a = el("a", "", line), p = el("p"); a.href = line; a.target = "_blank"; a.rel = "noopener noreferrer"; p.append(a); box.append(p); }
      else if (line.startsWith("docker ")) {
        const row = el("div", "row"), copy = el("button", "", "Copy"); copy.type = "button";
        copy.onclick = async () => { try { await navigator.clipboard.writeText(line); copy.textContent = "Copied"; } catch { getSelection().selectAllChildren(row.firstChild); } };
        row.append(el("code", "", line), copy); box.append(row);
      }
      else box.append(el("p", is.failed && i === parts.length - 1 ? "bad-note" : "", line));
    }
  }
  function draw() {
    const busy = ["starting", "stopping"].includes(is.state), up = is.state === "on";
    $("binny-is").textContent = up ? "Running" : "";
    if (!on) return;
    $("binny-do").hidden = !HERE;
    $("binny-go").disabled = $("binny-files").disabled = busy;
    $("binny-files").hidden = !files.length; $("binny-files").textContent = `Open the files of ${project()} in Binny`;
    $("binny-stop").hidden = !is.ours || is.state === "stopping";
    $("binny-note").textContent = !HERE ? "Binny opens only on the computer Fred runs on. Open Fred there to use it." : wrong
      || (is.state === "starting" ? `${/Downloading Binny [\w.-]+/.exec(is.said)?.[0] || "Starting Binny"}…` : is.state === "stopping" ? "Stopping Binny…"
      : up ? `Binny is running${is.project ? ` with the files of ${is.project}: look under Explorer there` : ""}.${is.ours ? "" : " It was started in a terminal, so stop it there."}` : "");
  }
  function show(fresh) {
    if (tab && !tab.closed) { if (fresh) tab.location.href = is.url; tab.focus(); return; }
    tab = window.open(is.url);
    if (!tab) $("binny-note").textContent = "Binny is ready. Your browser did not let Fred open the tab, so press Open Binny once more.";
  }
  async function ask(body) { /* how it stands, or something to do about it */
    clearTimeout(timer); wrong = "";
    const before = is.said;
    try { is = await (await (body ? post("/api/binny", body) : api("/api/binny"))).json(); } catch (e) { wrong = e.message; asked = false; }
    draw(); if (on && (is.said !== before || !$("binny-said").firstChild)) said();
    if (asked && is.state === "on") { asked = false; show(true); }
    if (is.state === "off") asked = false;
    clearTimeout(timer);
    if (on || asked || ["starting", "stopping"].includes(is.state)) timer = setTimeout(ask, is.state === "on" || is.state === "off" ? 4000 : 400);
  }
  function start(files) {
    if (is.state === "on" && (!files || is.project === project())) return show(false);
    asked = true; is = { ...is, state: "starting", said: "", failed: false }; draw(); said();
    ask({ do: "start", project: files ? project() : "" });
  }

  function open() {
    if (on) return;
    if (Arch.on) Arch.goBack();
    closeSettings(); on = true;
    $("log").hidden = $("composer").hidden = true; $("binny-page").hidden = false; $("binny-page").scrollTop = 0;
    $("binny-open").setAttribute("aria-current", "true"); document.body.classList.remove("side");
    draw(); said(); ask(); $("binny-page").focus({ preventScroll: true });
  }
  function close() { /* app.js calls this before it shows something else */
    if (!on) return;
    on = false; $("binny-page").hidden = true; $("log").hidden = $("composer").hidden = false; $("binny-open").removeAttribute("aria-current");
  }
  function init() {
    $("binny-open").onclick = () => { if (on) document.body.classList.remove("side"); else open(); };
    $("binny-back").onclick = close;
    $("binny-go").onclick = () => start(false);
    $("binny-files").onclick = () => start(true);
    $("binny-stop").onclick = () => { is = { ...is, state: "stopping" }; draw(); ask({ do: "stop" }); };
    ask();
  }
  return { init, open, close, draw, ask, get on() { return on; } };
})();
