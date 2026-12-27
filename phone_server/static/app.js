/* AI Keychain — mobile app (PWA). Vanilla JS, no build step, works offline-first on the LAN. */
"use strict";

const $ = (s, el = document) => el.querySelector(s);
const $$ = (s, el = document) => [...el.querySelectorAll(s)];
const esc = (s) => String(s ?? "").replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));

const S = {
  es: null, wsOk: false, cid: null,
  device: { connected: false }, deviceAt: 0,
  pipeline: { stage: "idle" }, mic: {}, lastNote: null, server: {},
  events: [], logFilter: "all",
  notes: [], chat: null, chatBusy: false,
  lastFrameAt: 0,
};

/* Right after an update an older page may still come out of the browser's cache: it can't start with this script. Load it again. */
addEventListener("error", () => {
  const n = +sessionStorage.getItem("again") || 0;
  if (S.started || n >= 5) return;
  sessionStorage.setItem("again", n + 1);
  setTimeout(() => location.reload(), 1000 * 2 ** n);
});

const MOODS = ["Neutral", "Happy", "Curious", "Annoyed", "Sad", "Sleepy"];
const SCREEN_HINTS = {
  BOOT: "Keychain is starting up…",
  CHOICE: "D7 = call · D6 = next match · D10 = cancel",
  MUSIC: "D6 = previous · D7 = play/pause · D10 = next · hold D10 = status card (switch mode there)",
  HOME: "D6 = record a meeting · D7 = AI chat · D10 = status · hold D10 = next mood",
  INFO: "D6 = AI assistant / music · D7 = switch Wi-Fi · D10 = clock",
  CLOCK: "Any button goes back to the eyes",
  REC: "Recording the meeting · D6 = pause/resume · hold D6 = finish · hold D10 3 s = discard",
  THINKING: "The AI is working… D10 = cancel",
  REPLY: "Notes saved · D10 = next page · hold D10 = close · D6 = new meeting",
  CHAT: "Hold D7 and speak · D10 = scroll · D6 = new topic · hold D10 = exit",
  CHAT_REC: "Speak now — release D7 to send",
  CLAUDE: "D7 = open · D6 = previous · D10 = next · hold D10 = eyes",
  CLAUDE_ONE: "Hold D7 and speak · D6 = last answer again · hold D6 = stop · D10 = back",
  CLAUDE_REC: "Speak now — release D7 to see your words",
  CLAUDE_ASK: "On the keychain itself: D7 = next page, at the end send · D10 = don't send",
  ERROR: "Any button continues",
  SLEEP: "Any button wakes the keychain",
};
const SCREEN_NAMES = {
  BOOT: "Booting", CHOICE: "Confirm call", MUSIC: "Music", HOME: "Home · eyes", INFO: "Status card", CLOCK: "Clock", REC: "Recording meeting", THINKING: "Thinking",
  REPLY: "Notes summary", CHAT: "AI Chat", CHAT_REC: "Chat · talking", CLAUDE: "Claude sessions", CLAUDE_ONE: "Claude session",
  CLAUDE_REC: "Claude · talking", CLAUDE_ASK: "Send to Claude?", ERROR: "Message", SLEEP: "Sleeping",
};

/* ------------------------------------------------------------------ helpers */
async function api(path, opts = {}) {
  const init = { headers: {}, ...opts };
  if (opts.json !== undefined) {
    init.method = init.method || "POST";
    init.headers["Content-Type"] = "application/json";
    init.body = JSON.stringify(opts.json);
  }
  const r = await fetch(path, init);
  const ct = r.headers.get("content-type") || "";
  const data = ct.includes("json") ? await r.json() : await r.text();
  if (!r.ok && !(data && typeof data === "object")) throw new Error(`${r.status}`);
  return data;
}

/* The server did not answer: what was asked for is loaded when it is there (see "hello"). */
const missed = () => { S.missed = true; return null; };

let toastTimer;
function toast(msg, bad = false) {
  const t = $("#toast");
  t.textContent = msg;
  t.classList.toggle("bad", bad);
  t.classList.add("show");
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => t.classList.remove("show"), 2600);
}

const NATIVE = typeof window.AndroidBridge !== "undefined";   // running inside the Android app
function copyText(text, okMsg = "Copied") {
  if (NATIVE) { AndroidBridge.copy(text); toast(okMsg); return; }
  const byHand = () => {                                     // browsers offer the clipboard only on https pages and on localhost
    const t = document.createElement("textarea");
    t.value = text; t.style.cssText = "position:fixed;top:0;left:0;opacity:0";
    document.body.append(t); t.select();
    const ok = document.execCommand("copy");
    t.remove();
    toast(ok ? okMsg : "Could not copy. Use Export instead.", !ok);
  };
  if (navigator.clipboard) navigator.clipboard.writeText(text).then(() => toast(okMsg), byHand); else byHand();
}

function fmtUptime(s) {
  s = Math.max(0, Math.floor(s || 0));
  const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60), sec = s % 60;
  return h ? `${h}h ${String(m).padStart(2, "0")}m` : m ? `${m}m ${String(sec).padStart(2, "0")}s` : `${sec}s`;
}
function fmtTime(ts) {
  const d = new Date(ts * 1000);
  return d.toLocaleTimeString([], { hour: "2-digit", minute: "2-digit", second: "2-digit", hour12: false });
}
function wsSend(obj) {
  if (S.ws && S.ws.readyState === 1) { S.ws.send(JSON.stringify(obj)); return true; }
  toast("Not connected to the phone server", true);
  return false;
}

/* ------------------------------------------------------------------ tabs */
function showView(name) {
  $$(".view").forEach((v) => v.classList.toggle("active", v.id === `view-${name}`));
  $$(".tabbar button").forEach((b) => b.classList.toggle("on", b.dataset.view === name));
  if (name === "notes") loadNotes();
  if (name === "chat") loadChat(true);
  if (name === "claude") loadClaude();
  if (name === "diag") { loadDiag(); renderLog(); }
  if (name === "settings" || name === "diag") loadSettings();
  history.replaceState(null, "", `#${name}`);
  window.scrollTo({ top: 0 });
}
$("#tabbar").addEventListener("click", (e) => {
  const b = e.target.closest("button[data-view]");
  if (b) showView(b.dataset.view);
});

/* ------------------------------------------------------------------ live channel */
/* Server-Sent Events on the same origin (works on any phone browser, tunnel or
   proxy); commands go out as ordered POSTs so a button "up" never overtakes its "down". */
function connect() {
  setPill("#pillServer", "wait");
  const es = new EventSource("/api/live");
  S.es = es;
  es.onopen = () => { S.wsOk = true; setPill("#pillServer", "on"); };
  es.onmessage = (ev) => { try { handle(JSON.parse(ev.data)); } catch (err) { console.error(err); } };
  es.onerror = () => {
    S.wsOk = false; S.cid = null;
    setPill("#pillServer", es.readyState === EventSource.CLOSED ? "off" : "wait");
    S.device = { connected: false };
    renderDevice();
    if (es.readyState === EventSource.CLOSED) setTimeout(connect, 3000);
  };
}

let cmdChain = Promise.resolve();
function wsSend(obj) {
  if (!S.wsOk) { toast("Not connected to the phone server", true); return false; }
  const body = JSON.stringify({ ...obj, cid: S.cid });
  cmdChain = cmdChain.then(() =>
    fetch("/api/cmd", { method: "POST", headers: { "Content-Type": "application/json" }, body })
      .then((r) => r.json()).then((reply) => { if (reply && reply.t) handle(reply); })
      .catch(() => toast("Command failed — server unreachable", true)));
  return true;
}

function setPill(sel, mode) {
  const p = $(sel);
  p.classList.toggle("on", mode === "on");
  p.classList.toggle("wait", mode === "wait");
}

function handle(m) {
  switch (m.t) {
    case "hello":
      S.cid = m.cid;
      wsSend({ t: "mirror", on: $("#mirrorToggle").checked });
      S.server = m.server; S.device = m.device || {}; S.deviceAt = Date.now();
      S.pipeline = m.pipeline || S.pipeline; S.mic = m.mic || {}; S.lastNote = m.last_note;
      S.events = m.events || [];
      S.music = m.music || null; S.musicAt = Date.now();
      S.phone = m.phone || null; renderPhone();
      S.stops = m.stops || null; renderStops();
      S.micTest = m.mic_test || {}; renderMicTest();
      setMeetings(m.meetings || []);
      setAiName(m.ai_name);
      renderDevice(); renderPipeline(); renderMic(); renderLog(); renderMusic();
      $("#about").textContent = `Server v${m.server.version} · model ${m.server.model}`;
      if (S.welcomed || S.missed) {                          // connected again, or opened before the server was there: catch up
        if (isView("notes")) loadNotes();
        if (isView("chat")) loadChat();
        if (S.missed && isView("diag")) loadDiag();
        if (S.missed && (isView("settings") || isView("diag"))) loadSettings();
      }
      S.welcomed = true; S.missed = false;
      loadClaude();
      break;
    case "device": S.device = m.device; S.deviceAt = Date.now(); renderDevice(); break;
    case "pipeline": S.pipeline = m.pipeline; renderPipeline(); break;
    case "level": setLevel(m.v); break;
    case "mic": S.mic = m.mic; renderMic(true); break;
    case "fb": drawFrame(m.d); break;
    case "last_note": S.lastNote = m.note; renderPipeline(); renderPendingNote(); break;
    case "notes_updated": if (isView("notes")) loadNotes(); break;
    case "meetings": setMeetings(m.meetings); break;
    case "chat_updated": if (isView("chat")) loadChat(); break;
    case "log":
      S.events.push(m); if (S.events.length > 400) S.events.shift();
      appendLog(m);
      break;
    case "pong": break;
    case "error": toast(m.msg, true); break;
    case "music": S.music = m.music; S.musicAt = Date.now(); renderMusic(); break;
    case "phone": S.phone = m.phone; renderPhone(); break;
    case "mic_test": onMicTest(m); break;
    case "ai_name": setAiName(m.name); break;
    case "claude": loadClaude(); break;
    case "kc_mode": if (S.music) S.music.mode = m.mode; renderMusic(); break;
    case "toast": toast(m.msg); break;
  }
}
const isView = (n) => $(`#view-${n}`).classList.contains("active");

/* ------------------------------------------------------------------ OLED mirror */
const oled = $("#oled");
const octx = oled.getContext("2d");
const oimg = octx.createImageData(128, 64);
function drawFrame(b64) {
  const bin = atob(b64);
  if (bin.length !== 1024) return;
  const d = oimg.data;
  for (let page = 0; page < 8; page++) {
    for (let x = 0; x < 128; x++) {
      const byte = bin.charCodeAt(page * 128 + x);
      for (let bit = 0; bit < 8; bit++) {
        const i = ((page * 8 + bit) * 128 + x) * 4;
        const on = (byte >> bit) & 1;
        d[i] = on ? 196 : 3; d[i + 1] = on ? 236 : 4; d[i + 2] = on ? 255 : 12; d[i + 3] = 255;
      }
    }
  }
  octx.putImageData(oimg, 0, 0);
  S.lastFrameAt = Date.now();
  updateOverlay();
}
function updateOverlay() {
  const ov = $("#oledOverlay");
  const fresh = Date.now() - S.lastFrameAt < 2500;
  let text = "";
  if (!S.wsOk) text = "Connecting to the phone server…";
  else if (!S.device.connected && S.device.off) text = "Keychain is switched off — hold its BOOT button for 1 s";
  else if (!S.device.connected) text = "Keychain offline — power it on near this phone";
  else if (!$("#mirrorToggle").checked) text = "Live mirror is off";
  else if (String(S.device.screen).startsWith("CLAUDE")) text = "What you do with Claude is not shown here";
  else if (!fresh) text = "Waiting for the screen…";
  ov.classList.toggle("hide", !text);
  if (text) $("#oledOverlayText").textContent = text;
}
$("#mirrorToggle").addEventListener("change", (e) => { wsSend({ t: "mirror", on: e.target.checked }); updateOverlay(); });

/* ------------------------------------------------------------------ device */
function wifiBars(rssi) {
  const n = rssi == null ? 0 : rssi > -55 ? 4 : rssi > -65 ? 3 : rssi > -75 ? 2 : 1;
  return `<span class="bars">${[1, 2, 3, 4].map((i) => `<i class="${i <= n ? "on" : ""}"></i>`).join("")}</span>`;
}
function renderDevice() {
  const d = S.device || {};
  setPill("#pillDevice", d.connected ? "on" : "off");
  const screen = d.screen || (d.connected ? "HOME" : "");
  $("#chipScreen").textContent = d.connected ? (SCREEN_NAMES[screen] || screen) : d.off ? "switched off" : "offline";
  $("#chipMood").textContent = `mood ${MOODS[d.mood] ?? "—"}`;
  $("#remoteHint").textContent = d.connected ? (SCREEN_HINTS[screen] || "") : "Keychain offline — buttons disabled";
  $$(".rbtn").forEach((b) => (b.disabled = !d.connected));
  $$("#moods button").forEach((b) => b.classList.toggle("on", Number(b.dataset.mood) === d.mood));
  const bat = d.bat == null || d.bat < 0
    ? "not wired"
    : `<span class="batt"><i style="width:${Math.max(4, d.bat * 0.18)}px"></i></span>${Number(d.bat)}%${d.vbat ? ` · ${d.vbat.toFixed(2)} V` : ""}`;
  const stats = [
    ["Link", d.connected ? "online" : "offline"],
    ["Wi-Fi", d.rssi != null ? `${wifiBars(d.rssi)} ${Number(d.rssi)} dBm` : "—"],
    ["Keychain IP", esc(d.ip || "—")],
    ["Server IP used", esc(d.server_ip || d.host || "—")],
    ["Firmware", esc(d.fw || "—")],
    ["Uptime", d.up != null ? fmtUptime(d.up) : "—"],
    ["Free memory", d.heap ? `${Math.round(d.heap / 1024)} KB` : "—"],
    ["Battery", bat],
    ["Audio drops", esc(d.drop ?? "—")],
  ];
  $("#devStats").innerHTML = stats.map(([k, v]) => `<div class="stat"><small>${k}</small><b>${v}</b></div>`).join("");
  renderWifi();
  updateOverlay();
}

function renderWifi() {
  const d = S.device || {};
  const nets = d.nets || [];
  $("#wifiNow").textContent = d.connected && d.ssid ? `on ${d.ssid}` : "";
  $("#wifiForm").querySelectorAll("input, button").forEach((el) => (el.disabled = !d.connected));
  const seen = d.wifi_seen || {};
  const pref = d.wifi_prefer || "";
  const signal = (n) => (n in seen ? `in range · ${seen[n]} dBm` : "not in range at last scan");
  const row = (n) => {
    const on = n === d.ssid;
    const chosen = n === pref;
    const chips = `${on ? '<span class="chip">connected</span>' : ""}${chosen ? '<span class="chip">chosen</span>' : ""}`;
    const use = chosen ? "" : `<button class="btn ${on ? "ghost" : "primary"}" data-usenet="${esc(n)}">Use now</button>`;
    const del = nets.length > 1 ? `<button class="btn ghost danger" data-delnet="${esc(n)}">Remove</button>` : "";
    return `<li><span>${esc(n)}<small>${esc(signal(n))}</small></span><span class="actions">${chips}${use}${del}</span></li>`;
  };
  const auto = `<li><span>Automatic<small>${pref ? "off — the keychain sticks to your choice" : "on — joins the strongest saved network"}</small></span>
      <span class="actions">${pref ? '<button class="btn primary" data-usenet="">Use Auto</button>' : '<span class="chip">on</span>'}</span></li>`;
  $("#wifiList").innerHTML = !d.connected
    ? '<li><span class="muted">Connect the keychain to manage its Wi-Fi.</span></li>'
    : nets.length
      ? auto + nets.map(row).join("")
        + (d.wifi_fail ? `<li class="wifi-fail">Last problem: ${esc(d.wifi_fail)} — re-enter the password above if it changed.</li>` : "")
      : '<li><span class="muted">Waiting for the keychain…</span></li>';
}
setInterval(() => {
  const d = S.device;
  if (d.connected && S.deviceAt) {
    const age = Math.round((Date.now() - S.deviceAt) / 1000);
    $("#seenAgo").textContent = age <= 3 ? "live" : `updated ${age}s ago`;
  } else $("#seenAgo").textContent = "";
  updateOverlay();
}, 1000);

/* remote buttons: send real down/up so the firmware measures tap vs hold itself */
$$(".rbtn").forEach((btn) => {
  let t0 = 0, raf = 0, held = false;
  const ring = $(".ring", btn);
  const tick = () => {
    const ms = performance.now() - t0;
    ring.style.width = `${Math.min(100, (ms / 3000) * 100)}%`;
    btn.classList.toggle("long", ms >= 800 && ms < 3000);
    btn.classList.toggle("vlong", ms >= 3000);
    raf = requestAnimationFrame(tick);
  };
  const down = (e) => {
    e.preventDefault();
    if (btn.disabled || held) return;
    held = true; t0 = performance.now();
    try { btn.setPointerCapture(e.pointerId); } catch { /* synthetic or already released */ }
    btn.classList.add("down");
    if (navigator.vibrate) navigator.vibrate(12);
    wsSend({ t: "btn", b: btn.dataset.btn, a: "down" });
    raf = requestAnimationFrame(tick);
  };
  const up = () => {
    if (!held) return;
    held = false;
    cancelAnimationFrame(raf);
    btn.classList.remove("down", "long", "vlong");
    ring.style.width = "0";
    wsSend({ t: "btn", b: btn.dataset.btn, a: "up" });
  };
  btn.addEventListener("pointerdown", down);
  btn.addEventListener("pointerup", up);
  btn.addEventListener("pointercancel", up);
  btn.addEventListener("lostpointercapture", up);
  btn.addEventListener("contextmenu", (e) => e.preventDefault());
});

$("#moods").addEventListener("click", (e) => {
  const b = e.target.closest("button[data-mood]");
  if (b && wsSend({ t: "mood", v: Number(b.dataset.mood) })) toast(`Mood: ${MOODS[b.dataset.mood]}`);
});

/* ------------------------------------------------------------------ music + keychain mode */
const NATIVE_MUSIC = typeof window.AndroidBridge !== "undefined" && typeof AndroidBridge.openMusicAccess === "function";
function mmss(ms) {
  const s = Math.max(0, Math.floor(ms / 1000));
  return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, "0")}`;
}
let artShown = -1;
function renderMusic() {
  const m = S.music;
  const supported = !!m;                       // only the phone brain can see the phone's music
  $("#modeCard").hidden = !supported;
  $("#musicCard").hidden = !supported;
  if (!supported) return;
  const mode = m.mode || "ai";
  $$("#modeSeg button").forEach((b) => b.classList.toggle("on", b.dataset.mode === mode));
  $("#modeHint").textContent = mode === "music" ? "keychain shows your music" : "eyes, notes and chat";
  const card = $("#musicCard");
  card.classList.toggle("idle", !m.active);
  $("#musicAccess").hidden = !!m.access;
  $("#musicApp").textContent = m.active ? (m.app || "Music") : "Music";
  $("#musicTitle").textContent = m.active ? (m.title || "Unknown title") : (m.access ? "Nothing playing" : "Music access is off");
  $("#musicArtist").textContent = m.active ? (m.artist || "") : (m.access ? "Play a song on this phone" : "Allow it below");
  $("#musicToggle").textContent = m.active && m.playing ? "⏸" : "▶";
  const art = $("#musicArt");
  if (m.active && m.art) {
    if (artShown !== m.art_version) {
      artShown = m.art_version;
      art.innerHTML = `<img alt="Album art" src="/api/music/art.jpg?v=${m.art_version}">`;
    }
  } else if (artShown !== -2) {
    artShown = -2;
    art.innerHTML = "<span>♪</span>";
  }
  art.classList.toggle("spin", !!(m.active && m.playing && !m.art));
  tickMusic();
}
function tickMusic() {
  const m = S.music;
  if (!m || !m.active) { $("#musicBar").style.width = "0"; $("#musicPos").textContent = "0:00"; $("#musicDur").textContent = "0:00"; return; }
  let pos = m.position_ms || 0;
  if (m.playing) pos += Date.now() - S.musicAt;
  const dur = m.duration_ms || 0;
  if (dur) pos = Math.min(pos, dur);
  $("#musicBar").style.width = dur ? `${(pos / dur) * 100}%` : "0";
  $("#musicPos").textContent = mmss(pos);
  $("#musicDur").textContent = dur ? mmss(dur) : "--:--";
}
setInterval(tickMusic, 500);
$("#modeSeg").addEventListener("click", (e) => {
  const b = e.target.closest("button[data-mode]");
  if (b) wsSend({ t: "kc_mode", mode: b.dataset.mode });
});
$("#musicCard").addEventListener("click", (e) => {
  const b = e.target.closest("[data-media]");
  if (b) wsSend({ t: "media", a: b.dataset.media });
});
// ------------------------------------------------------------------ the phone ended the app ("off": and kept it off)
function renderStops() {
  const s = S.stops, closed = !!s && s.kind === "closed";
  $("#stopsCard").hidden = !s;
  if (!s) return;
  const at = new Date(s.at * 1000), clock = (d) => d.toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" });
  const day = at.toDateString() === new Date().toDateString() ? "today" : `on ${at.toLocaleDateString([], { day: "numeric", month: "long" })}`;
  $("#stopsTitle").textContent = closed ? "Your phone keeps closing this app" : "Your phone switches this app off";
  $("#stopsText").textContent = closed
    ? `It did so ${s.times} times within a day to save memory, last ${day} at ${clock(at)}. The app is back after a second or two, `
      + "but a recording that is running at that moment loses about 3 seconds."
      + (s.again ? " You have locked the app before. Please check that the padlock is still there." : "")
    : `It did so ${s.times > 1 ? `${s.times} times, last ` : ""}${day} at ${clock(at)}`
      + (s.back ? `, and kept the app off until ${clock(new Date(s.back * 1000))}` : "")
      + ". As long as the app is off, the keychain finds no phone, and a meeting is not written down.";
  $("#stopsHowOff").hidden = closed; $("#stopsHowClosed").hidden = !closed;
  $("#stopsDone").textContent = closed ? "I have locked it" : "I have switched it on";
  $("#stopsOpen").hidden = closed || !(NATIVE && typeof AndroidBridge.openAutoStart === "function");
}
$("#stopsOpen").addEventListener("click", () => AndroidBridge.openAutoStart());
$("#stopsDone").addEventListener("click", async () => {
  try {
    await api("/api/settings", { json: S.stops && S.stops.kind === "closed" ? { stops_locked: true } : { stops_done: true } });
    S.stops = null; renderStops();
    toast("Good. This card comes back if the phone does it again");
  } catch (e) { toast(e.message, true); }
});

$("#musicAllow").addEventListener("click", () => {
  if (NATIVE_MUSIC) AndroidBridge.openMusicAccess();
  else toast("Open the AI Keychain app on the phone to allow music access", true);
});
document.addEventListener("visibilitychange", () => {
  if (!document.hidden && S.music && !S.music.access) api("/api/music").then((m) => { S.music = m; S.musicAt = Date.now(); renderMusic(); }).catch(() => {});
});

/* ------------------------------------------------------------------ phone actions */
const NATIVE_PHONE = typeof window.AndroidBridge !== "undefined" && typeof AndroidBridge.requestPhonePerms === "function";
function renderPhone() {
  const p = S.phone;
  $("#phoneCard").hidden = !p;                 // only the phone brain can act on the phone
  if (!p) return;
  const calls = p.can_call && p.can_contacts;
  $("#callState").textContent = calls ? "Calls: allowed" : "Calls: not allowed yet";
  $("#callState").className = calls ? "ok" : "";
  $("#allowCalls").hidden = calls;
  $("#notifRead").checked = !!p.notif_read;
  $("#notifPopups").checked = !!p.notif_popups;
  $("#notifRead").disabled = $("#notifPopups").disabled = !p.notif_access;
  $("#notifNote").innerHTML = p.notif_access
    ? "Uses the notification access you gave for music. Notifications stay in the phone's memory only. When you ask AI Chat about them, the recent ones are sent to the AI to write the answer."
    : "Needs <b>notification access</b> first: Device tab → Music card → <b>Allow music access</b>.";
  renderCallList(p.call_list || []);
  renderCallSuggest(p.suggest || [], p.suggest_for || "");
  const box = $("#notifApps");
  box.innerHTML = "";
  if (p.notif_popups && (p.apps || []).length) {
    const label = document.createElement("p");
    label.className = "hint";
    label.textContent = "Pop-ups from (tap to switch an app on or off):";
    box.appendChild(label);
    for (const a of p.apps) {
      const b = document.createElement("button");
      b.textContent = a.app;
      b.className = a.on ? "on" : "";
      b.addEventListener("click", () => wsSend({ t: "notif_app", pkg: a.pkg, on: !a.on }));
      box.appendChild(b);
    }
  }
}
function renderCallList(list) {
  const ul = $("#callList");
  if (document.activeElement && ul.contains(document.activeElement)) return;   // don't redraw while typing a nickname
  ul.innerHTML = "";
  if (!list.length) {
    const li = document.createElement("li");
    li.className = "empty";
    li.textContent = "Nobody yet - AI Chat can't call anyone until you add people here.";
    ul.appendChild(li);
    return;
  }
  for (const e of list) {
    const li = document.createElement("li");
    const who = document.createElement("div");
    who.className = "who";
    const b = document.createElement("b"); b.textContent = e.name;
    const sm = document.createElement("small"); sm.textContent = e.number;
    who.append(b, sm);
    const del = document.createElement("button");
    del.className = "del"; del.textContent = "✕"; del.title = "Remove from the call list";
    del.addEventListener("click", () => wsSend({ t: "call_list", op: "del", number: e.number }));
    const nick = document.createElement("input");
    nick.placeholder = "Nickname: how you say it (Aai, Mummy...)";
    nick.value = e.nick || "";
    nick.maxLength = 60;
    nick.addEventListener("change", () => wsSend({ t: "call_list", op: "nick", number: e.number, nick: nick.value }));
    li.append(who, del, nick);
    ul.appendChild(li);
  }
}
let suggestSeen = "";
function renderCallSuggest(list, said) {
  const box = $("#callSuggest");
  box.hidden = !list.length;
  box.innerHTML = "";
  if (!list.length) return;
  const key = said + list.map((s) => s.number).join();
  if (key !== suggestSeen) {                       // tell the user once, wherever they are in the app
    suggestSeen = key;
    toast(`${said} isn't on your call list - Settings > Phone actions to add`);
  }
  const p = document.createElement("p");
  p.innerHTML = `You asked to call <b></b>. Not on your call list. Add from your contacts?`;
  p.querySelector("b").textContent = said;
  box.appendChild(p);
  for (const s of list) {
    const row = document.createElement("div");
    row.className = "row";
    const label = document.createElement("span");
    label.textContent = `${s.name} · ${s.number}`;
    const add = document.createElement("button");
    add.className = "btn primary";
    add.textContent = "Add";
    add.addEventListener("click", () => wsSend({ t: "call_list", op: "add", name: s.name, number: s.number, nick: said }));
    row.append(label, add);
    box.appendChild(row);
  }
  const no = document.createElement("button");
  no.className = "btn";
  no.textContent = "Not now";
  no.addEventListener("click", () => wsSend({ t: "call_list", op: "dismiss" }));
  box.appendChild(no);
}
$("#pickContact").addEventListener("click", () => {
  if (typeof window.AndroidBridge !== "undefined" && typeof AndroidBridge.pickContact === "function") AndroidBridge.pickContact();
  else toast("Open the AI Keychain app on the phone to pick contacts", true);
});
$("#callForm").addEventListener("submit", (ev) => {
  ev.preventDefault();
  const number = $("#callNumber").value.trim();
  if (!number) { toast("Enter a phone number", true); return; }
  wsSend({ t: "call_list", op: "add", name: $("#callName").value.trim(), number, nick: $("#callNick").value.trim() });
  $("#callName").value = $("#callNumber").value = $("#callNick").value = "";
});
$("#allowCalls").addEventListener("click", () => {
  if (NATIVE_PHONE) AndroidBridge.requestPhonePerms();
  else toast("Open the AI Keychain app on the phone to allow calls", true);
});
$("#notifRead").addEventListener("change", (e) => wsSend({ t: "phone_set", key: "notif_read", on: e.target.checked }));
$("#notifPopups").addEventListener("change", (e) => wsSend({ t: "phone_set", key: "notif_popups", on: e.target.checked }));

/* ------------------------------------------------------------------ pipeline */
const STEPS = ["listening", "transcribing", "thinking", "reply"];
function renderPipeline() {
  const p = S.pipeline || {};
  const stage = p.stage === "paused" ? "listening" : p.stage;
  let idx = STEPS.indexOf(stage);
  $$("#stepper li").forEach((li, i) => {
    li.className = "";
    if (stage === "reply") li.classList.add("done");
    else if (stage === "error") { if (i < (S.failAt ?? 0)) li.classList.add("done"); if (i === (S.failAt ?? 0)) li.classList.add("error"); }
    else if (idx >= 0) { if (i < idx) li.classList.add("done"); if (i === idx) li.classList.add("active"); }
  });
  if (idx >= 0 && stage !== "reply") S.failAt = idx;
  const mode = $("#pipeMode");
  mode.textContent = stage === "idle" || !p.mode ? "idle" : `${p.mode === "chat" ? "AI chat" : "Meeting notes"}${p.stage === "paused" ? " · paused" : stage === "transcribing" && p.percent != null ? ` · ${p.percent}%` : ""}`;
  mode.className = `chip mode${p.mode ? ` mode-${p.mode}` : ""}`;

  const parts = [];
  const live = ["listening", "paused", "transcribing"].includes(p.stage);
  const heardLabel = p.mode === "chat" ? "You said" : (live ? "Transcript (live)" : "Transcript");
  const heardText = p.heard && p.heard.length > 600 ? "… " + p.heard.slice(-600) : p.heard;
  if (p.heard) parts.push(`<div class="bubble"><span class="who">${heardLabel}</span>${esc(heardText)}</div>`);
  const trouble = p.mode === "note" && stage === "listening" && recordingNow()?.waiting;
  if (trouble) parts.push(`<div class="bubble err"><span class="who">Waiting</span>${esc(trouble)} The meeting is still being recorded and is safe on this phone. It is written down as soon as this works again.</div>`);
  else if (p.mode === "note" && stage === "listening" && !p.heard) parts.push('<p class="muted">The words appear here a little while after they are said.</p>');
  if (["transcribing", "thinking"].includes(p.stage) && p.waiting) parts.push(`<div class="bubble err"><span class="who">Waiting</span>${esc(p.waiting)} The recording is safe on this phone.</div>`);
  if (p.stage === "error" && p.error) parts.push(`<div class="bubble err"><span class="who">Problem</span>${esc(p.error)}</div>`);
  if (p.reply && p.stage === "reply") {
    parts.push(`<div class="bubble ai"><span class="who">${p.mode === "chat" ? "AI chat" : "Meeting notes"}</span>${esc(p.reply)}</div>`);
    if (p.mode === "note") parts.push('<div class="row-actions"><span class="chip">✓ saved in Notes</span></div>');
  }
  $("#exchange").innerHTML = parts.join("") || '<p class="muted">D6 records a meeting and writes notes. D7 opens a chat with the AI.</p>';
  if (!["listening"].includes(stage)) setLevel(0);
}
function setLevel(v) {
  $("#levelBar").style.width = `${v}%`;
  $("#levelBar2").style.width = `${v}%`;
}
document.addEventListener("click", async (e) => {
  const b = e.target.closest("[data-act='save-last']");
  if (!b) return;
  b.disabled = true;
  const r = await api("/api/notes/save-last", { method: "POST" }).catch(() => ({ ok: false }));
  toast(r.ok ? "Saved to notes" : r.message || "Nothing to save", !r.ok);
});

/* ------------------------------------------------------------------ notes */
async function loadNotes() {
  const turn = (S.notesTurn = (S.notesTurn || 0) + 1), at = S.meetingsAt;
  const r = await api("/api/notes").catch(missed);
  if (r && !r.notes) missed();                               // the phone could not read them just now
  if (!r?.notes || turn !== S.notesTurn) return;             // asked again meanwhile: that answer is the newer one
  S.notes = r.notes; S.lastNote = r.last_note;
  if (r.meetings && at === S.meetingsAt) S.meetings = r.meetings;
  keepPlace(() => { renderNotes(); renderMeetings(); }); renderPendingNote();
}
/* New cards above must not push away the note that is being read. */
function keepPlace(draw) {
  const card = window.scrollY > 0 && $$("#notesList article").find((a) => a.getBoundingClientRect().bottom > 80);
  const id = card && card.dataset.id, top = card && card.getBoundingClientRect().top;
  draw();
  const now = id && $$("#notesList article").find((a) => a.dataset.id === id);
  if (now) window.scrollBy(0, now.getBoundingClientRect().top - top);
}
const recordingNow = () => (S.meetings || []).find((m) => (m.state === "recording" || m.state === "paused") && !m.test);
/* What is being recorded or written down right now, from the live channel. */
function setMeetings(list) {
  const ids = (a) => (a || []).map((m) => m.id).join();
  const changed = ids(list) !== ids(S.meetings), trouble = recordingNow()?.waiting;
  S.meetings = list; S.meetingsAt = (S.meetingsAt || 0) + 1;
  keepPlace(() => {
    renderMeetings();
    if (changed && isView("notes")) renderNotes();           // "Transcribe again" goes away and comes back
  });
  if (trouble !== recordingNow()?.waiting) renderPipeline();
}
function noteText(n) {
  if (n.type !== "meeting") return `Q: ${n.question}\nA: ${n.answer}`;
  const sec = (t, a) => (a && a.length ? `\n${t}:\n${a.map((x) => `- ${x}`).join("\n")}\n` : "");
  return `${n.title}\n${n.ts}\n\n${n.summary}\n${sec("Key points", n.key_points)}${sec("Decisions", n.decisions)}${sec("Action items", n.action_items)}\nTranscript:\n${n.transcript}`;
}
/* A meeting that is being recorded, transcribed or written right now. */
const clock = (s) => `${s >= 3600 ? `${Math.floor(s / 3600)}:` : ""}${String(Math.floor(s / 60) % 60).padStart(2, "0")}:${String(Math.floor(s) % 60).padStart(2, "0")}`;
function meetingCard(m) {
  const text = {
    recording: ["Recording", "The words appear on the Device tab. Notes follow when you finish (hold D6)."],
    paused: ["Paused", "Tap D6 on the keychain to go on, hold it to finish."],
    link_lost: ["Keychain out of reach", "The meeting goes on when it is back (what is said until then is missing). Everything up to here is saved."],
    transcribing: [`Transcribing · ${m.percent}%`, "Writing down what was said. You can use the keychain for other things."],
    writing: ["Writing the notes", "The transcript is ready."],
  }[m.state] || [m.state, ""];
  const going = m.state === "recording" || m.state === "paused";
  const at = new Date(m.started_at * 1000).toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" });
  return `<article class="note meeting now">
      <p class="q">${esc(text[0])}</p>
      <p class="meta">Meeting at ${esc(at)} · ${clock(m.seconds)} recorded</p>
      ${m.state === "transcribing" || m.state === "writing" ? `<div class="meter"><div style="width:${m.state === "writing" ? 100 : m.percent}%"></div></div>` : ""}
      <p class="a">${m.waiting ? `Waiting: ${esc(m.waiting)} ${going ? "The meeting is still being recorded. It" : "The recording"} is safe on this phone and is written down as soon as it works again.` : esc(text[1])}</p></article>`;
}
function renderMeetings() {
  $("#meetingsNow").innerHTML = (S.meetings || []).map(meetingCard).join("");
}
const shortDate = (ts) => {
  const d = new Date(String(ts).replace(" ", "T"));
  return isNaN(d) ? ts : d.toLocaleString([], { day: "numeric", month: "short", ...(d.getFullYear() === new Date().getFullYear() ? {} : { year: "numeric" }), hour: "2-digit", minute: "2-digit" });
};
function noteCard(n) {
  const busy = (S.meetings || []).some((m) => m.id === n.recording);
  const foot = `<footer><span title="${esc(n.ts)}">${n.source === "app" ? "📱" : "🔑"} ${esc(shortDate(n.ts))}</span>
        <span>${n.has_recording && !busy ? `<button data-again="${esc(n.recording)}" title="Write this meeting down again">Transcribe again</button>` : ""}<button data-copy="${esc(n.id)}" title="Copy">Copy</button><button data-del="${esc(n.id)}" title="Delete">Delete</button></span></footer>`;
  if (n.type !== "meeting") {
    return `<article class="note" data-id="${esc(n.id)}"><p class="q">${esc(n.question)}</p><p class="a">${esc(n.answer)}</p>${foot}</article>`;
  }
  const list = (t, a) => (a && a.length ? `<h4>${t}</h4><ul>${a.map((x) => `<li>${esc(x)}</li>`).join("")}</ul>` : "");
  const mins = !n.duration_s ? "from text" : n.duration_s < 90 ? `${n.duration_s} s recording` : `${Math.round(n.duration_s / 60)} min recording`;
  const heard = n.understood_pct == null ? "" : ` · ${n.understood_pct}% heard clearly`;
  const weak = n.understood_pct != null && n.understood_pct < 70;
  const warn = [n.problem ? esc(n.problem) : "",
    n.received_pct != null && n.received_pct < 90 ? `Only ${n.received_pct}% of the sound reached the phone: the Wi-Fi link was weak.` : "",
    weak ? `Much of this was hard to hear, so the notes may be wrong or miss things.${n.engine === "NVIDIA"
      ? ` The speech service in use is made for English: for Hindi and Marathi <button class="linkbtn" data-goto="googleKey">add a Google key</button>${n.has_recording ? ", then tap Transcribe again" : ""}.`
      : " Put the keychain closer to the people who talk."}` : ""].filter(Boolean);
  return `<article class="note meeting" data-id="${esc(n.id)}">
      <p class="q">${esc(n.title)}</p>
      <p class="meta">${mins}${heard}</p>
      ${warn.map((w) => `<p class="warnline">${w}</p>`).join("")}
      <p class="a">${esc(n.summary)}</p>
      ${list("Key points", n.key_points)}${list("Decisions", n.decisions)}${list("Action items", n.action_items)}
      <details data-id="${esc(n.id)}"><summary>Full transcript${String(n.transcript).includes("(?)") ? " · (?) = hard to hear, may be wrong" : ""}</summary><p class="transcript">${esc(n.transcript)}</p></details>
      ${foot}</article>`;
}
function renderNotes() {
  const q = $("#noteSearch").value.trim().toLowerCase();
  const list = S.notes.filter((n) => !q || noteText(n).toLowerCase().includes(q));
  const open = new Map($$("#notesList details[open]").map((d) => [d.dataset.id, $(".transcript", d).scrollTop]));
  $("#notesCount").textContent = S.notes.length;
  $("#notesList").innerHTML = list.length
    ? list.map(noteCard).join("")
    : `<div class="empty">${q ? "No notes match your search." : "No notes yet.<br>On the keychain: press D6, let the meeting run, then hold D6 to finish."}</div>`;
  $$("#notesList details").forEach((d) => {                  // a transcript that is being read stays open, at the same place
    if (open.has(d.dataset.id)) { d.open = true; $(".transcript", d).scrollTop = open.get(d.dataset.id); }
  });
}
function renderPendingNote() {
  $("#pendingNote").hidden = true;      // notes are saved automatically now
}
$("#noteSearch").addEventListener("input", renderNotes);
$("#notesList").addEventListener("click", async (e) => {
  const del = e.target.closest("[data-del]");
  const cp = e.target.closest("[data-copy]");
  const again = e.target.closest("[data-again]");
  const to = e.target.closest("[data-goto]");
  if (to) {
    showView("settings");
    $(`#${to.dataset.goto}`).scrollIntoView({ block: "center" });
    $("input", $(`#${to.dataset.goto}`)).focus({ preventScroll: true });
  }
  if (again) {
    again.disabled = true;
    const r = await api(`/api/meetings/${again.dataset.again}/again`, { json: {} }).catch(() => ({ ok: false, error: "Server unreachable" }));
    toast(r.ok ? "Transcribing again. The notes are replaced when it is done." : r.error, !r.ok);
    loadNotes();
  }
  if (del && confirm(S.notes.find((x) => x.id === del.dataset.del)?.has_recording ? "Delete this note and its recording?" : "Delete this note?")) {
    await api(`/api/notes/${del.dataset.del}`, { method: "DELETE" });
    loadNotes();
  }
  if (cp) {
    const n = S.notes.find((x) => x.id === cp.dataset.copy);
    if (n) copyText(noteText(n));
  }
});
$("#notesClear").addEventListener("click", async () => {
  if (!S.notes.length || !confirm(`Delete all ${S.notes.length} notes and their recordings? This can't be undone.`)) return;
  await api("/api/notes/clear", { method: "POST" });
  loadNotes(); toast("All notes deleted");
});
$("#noteAsk").addEventListener("submit", async (e) => {
  e.preventDefault();
  const input = $("#noteAskInput");
  const text = input.value.trim();
  if (!text) return;
  const btn = $("button", e.target);
  btn.disabled = true; btn.textContent = "…";
  const r = await api("/api/ask", { json: { mode: "note", text } }).catch(() => ({ ok: false, error: "Server unreachable" }));
  btn.disabled = false; btn.textContent = "Make notes";
  if (!r.ok) return toast(r.error || "AI error", true);
  input.value = "";
  toast("Notes saved");
  loadNotes();
});

/* ------------------------------------------------------------------ chat */
async function loadChat(scroll = false) {
  const r = await api("/api/chat").catch(missed);
  if (r && !r.messages) missed();
  if (!r?.messages) return;
  S.chat = r;
  renderChat(scroll);
}
function renderChat(scroll = true) {
  const msgs = S.chat?.messages || [];
  let topic = null;
  const html = [];
  for (const m of msgs) {
    if (m.topic !== topic) {
      if (topic !== null) html.push(`<div class="topic">New topic</div>`);
      topic = m.topic;
    }
    const src = m.role === "user" ? (m.source === "app" ? "📱 phone" : "🔑 keychain") : "AI";
    html.push(`<div class="msg ${m.role}">${esc(m.content)}<small>${src} · ${esc((m.ts || "").slice(11, 16))}</small></div>`);
  }
  if (S.chat && msgs.length && msgs[msgs.length - 1].topic !== S.chat.topic) html.push(`<div class="topic">New topic</div>`);
  if (S.chatBusy) html.push(`<div class="typing"><i></i><i></i><i></i></div>`);
  if (!msgs.length && !S.chatBusy) html.push(`<div class="empty">Say hi! Type below, or on the keychain press D7 and hold it while you talk.</div>`);
  $("#chatList").innerHTML = html.join("");
  if (scroll) requestAnimationFrame(() => window.scrollTo({ top: document.body.scrollHeight, behavior: "smooth" }));
}
$("#chatForm").addEventListener("submit", async (e) => {
  e.preventDefault();
  const input = $("#chatInput");
  const text = input.value.trim();
  if (!text || S.chatBusy) return;
  input.value = "";
  S.chatBusy = true;
  S.chat = S.chat || { topic: 1, messages: [] };
  S.chat.messages.push({ role: "user", content: text, source: "app", topic: S.chat.topic, ts: new Date().toTimeString().slice(0, 8).padStart(19, " ") });
  renderChat();
  const r = await api("/api/chat", { json: { message: text, push: $("#pushToggle").checked } })
    .catch(() => ({ ok: false, error: "Server unreachable" }));
  S.chatBusy = false;
  if (!r.ok) toast(r.error || "AI error", true);
  await loadChat(true);
});
$("#newTopic").addEventListener("click", async () => {
  await api("/api/chat/reset", { method: "POST" });
  toast("New topic started");
  loadChat(true);
});

/* ------------------------------------------------------------------ diagnostics */
async function loadDiag() {
  const r = await api("/api/diag").catch(missed);
  if (!r) return;
  S.mic = r.mic || S.mic;
  renderChecks(r.checks.map((c) => ({ ...c, state: c.ok ? "ok" : "bad" })));
  renderMic();
}
function renderChecks(items) {
  $("#checks").innerHTML = items.map((c) => `
    <li class="${c.state}"><span class="ic">${c.state === "ok" ? "✓" : c.state === "bad" ? "!" : ""}</span>
    <b>${esc(c.label)}</b><small>${esc(c.detail || "")}</small></li>`).join("");
}
async function pingRtt() {
  const t0 = performance.now();
  try {
    const r = await fetch("/api/cmd", { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify({ t: "ping", cid: S.cid }) });
    await r.json();
    return performance.now() - t0;
  } catch { return null; }
}
$("#runChecks").addEventListener("click", async (e) => {
  const btn = e.target;
  btn.disabled = true;
  const base = (await api("/api/diag").catch(() => ({ checks: [] }))).checks.map((c) => ({ ...c, state: c.ok ? "ok" : "bad" }));
  const extra = [
    { id: "rtt", label: "Live link to server", state: "run", detail: "measuring…" },
    { id: "llm", label: "AI model answers", state: "run", detail: "asking…" },
    { id: "sttl", label: "Speech engine loads", state: "run", detail: "loading…" },
  ];
  const draw = () => renderChecks([...base, ...extra]);
  draw();
  const rtts = [];
  for (let i = 0; i < 5; i++) { const r = await pingRtt(); if (r != null) rtts.push(r); }
  extra[0] = rtts.length
    ? { ...extra[0], state: "ok", detail: `${Math.round(rtts.reduce((a, b) => a + b) / rtts.length)} ms average round-trip` }
    : { ...extra[0], state: "bad", detail: "no answer from the server" };
  draw();
  const [llm, stt] = await Promise.all([
    api("/api/diag/llm", { method: "POST" }).catch(() => ({ ok: false, error: "request failed" })),
    api("/api/diag/stt", { method: "POST" }).catch(() => ({ ok: false, error: "request failed" })),
  ]);
  extra[1] = { ...extra[1], state: llm.ok ? "ok" : "bad", detail: llm.ok ? `${llm.model} · ${llm.latency_ms} ms` : llm.error };
  extra[2] = { ...extra[2], state: stt.ok ? "ok" : "bad", detail: stt.ok ? "Vosk model loaded" : stt.error };
  draw();
  btn.disabled = false;
  const bad = [...base, ...extra].filter((c) => c.state === "bad").length;
  toast(bad ? `${bad} check${bad > 1 ? "s" : ""} need attention` : "Everything looks good ✓", bad > 0);
});
function renderMic(newRecording = false) {
  const m = S.mic?.last || {};
  const has = (k) => m[k] !== undefined && m[k] !== null;
  const db = (v) => `${Math.round(v)} dBFS`;
  const items = [
    ["Length", m.seconds ? `${m.seconds.toFixed(1)} s` : "—"],
    ["Your voice", has("voice_dbfs") ? db(m.voice_dbfs) : "—"],
    ["Background", has("noise_dbfs") ? db(m.noise_dbfs) : "—"],
    ["Voice above noise", has("snr_db") ? `${Math.round(m.snr_db)} dB` : "—"],
    ["Speech heard", has("speech_s") ? `${m.speech_s.toFixed(1)} s` : "—"],
    ["Wind / rumble", has("wind_pct") ? `${m.wind_pct}%` : "—"],
    ["Clipping", has("clip_pct") ? `${m.clip_pct}%` : "—"],
    ["Audio received", has("received_pct") ? `${m.received_pct}%` : "—"],
    ...(has("pieces_kept") ? [["Pieces used", `${m.pieces_kept} kept · ${m.pieces_unclear} unclear · ${m.pieces_dropped} noise`]] : []),
    ["Words", has("words") ? `${m.words}` : "—"],
    ...(has("understood_pct") && m.understood_pct >= 0 ? [["Heard clearly", `${m.understood_pct}%`]] : []),
  ];
  $("#micStats").innerHTML = items.map(([k, v]) => `<div class="stat"><small>${k}</small><b>${v}</b></div>`).join("");
  const verdict = m.verdict || (m.seconds ? "" : "no recording yet");
  const v = $("#micVerdict");
  v.textContent = verdict ? `Recording quality: ${verdict}` : "";
  v.className = "mic-verdict " + (verdict === "good" ? "good" : verdict === "fair" ? "fair" : verdict ? "poor" : "");
  $("#micTips").innerHTML = (m.tips || []).map((x) => `<li>${esc(x)}</li>`).join("");
  const a = $("#lastAudio");
  if (newRecording || !a.src) {
    a.hidden = false;
    a.onerror = () => { a.hidden = true; };                    // nothing recorded, deleted, or a meeting seen from another device
    a.src = `/api/audio/last.wav?t=${Date.now()}`;
  }
}

/* ------------------------------------------------------------------ mic test */
const MIC_SENTENCES = [
  { label: "English", text: "Let's finalise the budget for the new website by Friday, and share it with the whole team." },
  { label: "हिंदी", text: "कल सुबह दस बजे टीम मीटिंग होगी, सबको समय पर आना है।" },
  { label: "मराठी", text: "उद्या दुपारी आपण ग्राहकांना नवीन डिझाइन दाखवणार आहोत." },
];
let micPick = 0;
const micTests = (() => { try { return JSON.parse(localStorage.getItem("micTests") || "[]"); } catch { return []; } })();
function renderMicTest() {
  const st = S.micTest || {};
  $("#micTestSeg").innerHTML = MIC_SENTENCES.map((s, i) => `<button data-i="${i}" class="${i === micPick ? "on" : ""}">${s.label}</button>`).join("");
  $("#micSentence").textContent = MIC_SENTENCES[micPick].text;
  $("#micStart").textContent = st.armed ? "Cancel" : "Start";
  const last = st.last;
  const box = $("#micResult");
  if (st.armed) {
    box.innerHTML = `<p class="mic-heard">Waiting… hold <b>D7</b> on the keychain and read the sentence.</p>`;
  } else if (last) {
    const r = last.report || {};
    box.innerHTML = `<div class="mic-score"><b>${last.accuracy}%</b><span>of the words heard right${last.label ? ` · ${esc(last.label)}` : ""}</span></div>
      <p class="mic-heard">Heard: “${esc(last.heard || "(nothing)")}”</p>
      <p class="mic-heard">Voice ${Math.round(r.voice_dbfs ?? 0)} dBFS · background ${Math.round(r.noise_dbfs ?? 0)} dBFS ·
        ${Math.round(r.snr_db ?? 0)} dB apart · wind ${r.wind_pct ?? 0}% · ${esc(r.verdict || "")}</p>`;
  } else box.innerHTML = "";
  $("#micHistory").innerHTML = micTests.slice(0, 8).map((x) =>
    `<li><span>${esc(x.label || "test")} · ${fmtTime(x.ts)}</span><span>${x.accuracy}% · SNR ${x.snr} dB · ${esc(x.verdict)}</span></li>`).join("");
}
function onMicTest(m) {
  S.micTest = S.micTest || {};
  if ("armed" in m) S.micTest.armed = m.armed;
  if (m.test) {
    S.micTest.armed = false;
    S.micTest.last = m.test;
    const r = m.test.report || {};
    micTests.unshift({ label: m.test.label, ts: m.test.ts, accuracy: m.test.accuracy, snr: Math.round(r.snr_db ?? 0), verdict: r.verdict || "" });
    try { localStorage.setItem("micTests", JSON.stringify(micTests.slice(0, 20))); } catch {}
    toast(`Mic test: ${m.test.accuracy}% of words right`);
  }
  renderMicTest();
}
$("#micTestSeg").addEventListener("click", (e) => {
  const b = e.target.closest("button[data-i]");
  if (!b) return;
  micPick = +b.dataset.i;
  renderMicTest();
});
$("#micStart").addEventListener("click", () => {
  if (S.micTest?.armed) { wsSend({ t: "mic_test", cancel: true }); return; }
  if (!S.device.connected) { toast("Keychain offline — switch it on first", true); return; }
  wsSend({ t: "mic_test", text: MIC_SENTENCES[micPick].text, label: $("#micLabel").value.trim() || MIC_SENTENCES[micPick].label });
});
$("#pipeTest").addEventListener("submit", (e) => {
  e.preventDefault();
  const text = $("#pipeTestInput").value.trim();
  if (!text) return;
  if (!S.device.connected) toast("Keychain offline — answer will only show here", true);
  if (wsSend({ t: "ask", mode: $("#pipeTestMode").value, text })) { toast("Sent — watch the Device tab"); }
});

const LOG_GROUPS = { keychain: ["keychain", "discovery"], ai: ["stt", "llm", "pipeline"], app: ["app", "settings", "notes", "chat", "server"] };
function logLine(e) {
  return `<div class="${esc(e.level)}"><time>${fmtTime(e.ts)}</time><span class="src">${esc(e.src)}</span><span class="m">${esc(e.msg)}</span></div>`;
}
function passes(e) { return S.logFilter === "all" || (LOG_GROUPS[S.logFilter] || []).includes(e.src); }
function renderLog() {
  const el = $("#log");
  el.innerHTML = S.events.filter(passes).slice(-250).map(logLine).join("");
  el.scrollTop = el.scrollHeight;
}
function appendLog(e) {
  if (!isView("diag") || !passes(e)) return;
  const el = $("#log");
  const stick = el.scrollTop + el.clientHeight >= el.scrollHeight - 30;
  el.insertAdjacentHTML("beforeend", logLine(e));
  while (el.children.length > 300) el.firstChild.remove();
  if (stick) el.scrollTop = el.scrollHeight;
}
$("#logFilter").addEventListener("click", (e) => {
  const b = e.target.closest("button[data-f]");
  if (!b) return;
  S.logFilter = b.dataset.f;
  $$("#logFilter button").forEach((x) => x.classList.toggle("on", x === b));
  renderLog();
});

/* ------------------------------------------------------------------ keychain wi-fi */
$("#wifiForm").addEventListener("submit", (e) => {
  e.preventDefault();
  const ssid = $("#wifiSsid").value.trim();
  const password = $("#wifiPass").value;
  if (!ssid) return toast("Enter the network name", true);
  if (password && (password.length < 8 || password.length > 63)) return toast("Wi-Fi passwords are 8-63 characters", true);
  if (wsSend({ t: "wifi_add", ssid, password })) { $("#wifiSsid").value = ""; $("#wifiPass").value = ""; }
});
$("#wifiList").addEventListener("click", (e) => {
  const u = e.target.closest("[data-usenet]");
  if (u) {
    const ssid = u.dataset.usenet;
    if (ssid && !confirm(`Switch the keychain to "${ssid}" now? It stays on it until you choose Auto (it falls back if "${ssid}" disappears).`)) return;
    wsSend({ t: "wifi_use", ssid });
    return;
  }
  const b = e.target.closest("[data-delnet]");
  if (b && confirm(`Make the keychain forget "${b.dataset.delnet}"?`)) wsSend({ t: "wifi_del", ssid: b.dataset.delnet });
});

/* ------------------------------------------------------------------ settings */
function setAiName(n) {
  if (!n) return;
  S.aiName = n;
  $("#chatTitle").textContent = `Chat with ${n}`;
}
async function loadSettings() {
  const s = await api("/api/settings").catch(missed);
  if (!s) return;
  $("#addrList").innerHTML = s.addresses.map((ip) => {
    const url = `http://${ip}:${s.http_port}`;
    return `<li><span>${esc(url)}</span><button class="btn ghost" data-copyurl="${esc(url)}">Copy</button></li>`;
  }).join("");
  $("#keyState").textContent = s.api_key_set ? `Current key: ${s.api_key}` : "No API key set yet — the AI won't answer until you add one.";
  $("#setModel").value = s.model;
  if (s.ai_name) { $("#setName").value = s.ai_name; setAiName(s.ai_name); }
  $("#setVosk").value = s.vosk_model_dir;
  $("#geminiState").textContent = (s.gemini_key_set ? `Google key: ${s.gemini_key}. ` : "No Google key. ")
    + `Speech is recognised by ${s.speech_engine || "the NVIDIA model"}.` + (s.gemini_problem ? ` Right now: ${s.gemini_problem}` : "");
  $("#geminiOff").hidden = !s.gemini_key_set;
  const multi = Array.isArray(s.languages);
  $("#langCard").hidden = !multi;
  if (multi) {
    $$("#langSeg button").forEach((b) => b.classList.toggle("on", b.dataset.lang === s.language));
    $("#sttSelect").value = s.stt || "cloud";
  }
}
async function saveSetting(body, msg) {
  const r = await api("/api/settings", { json: body }).catch(() => ({ ok: false, error: "Server unreachable" }));
  if (r.ok === false) return toast(r.error, true);
  toast(msg);
  loadSettings();
}
$("#langSeg").addEventListener("click", (e) => {
  const b = e.target.closest("button[data-lang]");
  if (b) saveSetting({ language: b.dataset.lang }, `Language: ${b.textContent}`);
});
$("#sttSelect").addEventListener("change", (e) => saveSetting({ stt: e.target.value }, "Speech recognition updated"));
$("#addrList").addEventListener("click", (e) => {
  const b = e.target.closest("[data-copyurl]");
  if (b) copyText(b.dataset.copyurl, "Address copied");
});
$("#settingsForm").addEventListener("submit", async (e) => {
  e.preventDefault();
  const body = { api_key: $("#setKey").value.trim(), model: $("#setModel").value.trim(), vosk_model_dir: $("#setVosk").value.trim(), gemini_key: $("#setGemini").value.trim(), ai_name: $("#setName").value.trim() };
  const btn = $("button[type=submit]", e.target);
  btn.disabled = true;
  if (body.gemini_key) btn.textContent = "Checking the Google key…";
  const r = await api("/api/settings", { json: body }).catch(() => ({ ok: false, error: "Server unreachable" }));
  btn.disabled = false; btn.textContent = "Save settings";
  if (r.ok === false) return toast(r.error, true);
  $("#setKey").value = "";
  $("#setGemini").value = "";
  toast("Settings saved");
  loadSettings();
});

$("#geminiOff").addEventListener("click", () => {
  if (confirm("Remove the Google key? Speech then goes to the NVIDIA model.")) saveSetting({ gemini_off: true }, "Google key removed");
});

let deferredInstall = null;
window.addEventListener("beforeinstallprompt", (e) => {
  e.preventDefault();
  deferredInstall = e;
  $("#installBtn").hidden = false;
});
$("#installBtn").addEventListener("click", async () => {
  if (!deferredInstall) return;
  deferredInstall.prompt();
  await deferredInstall.userChoice;
  deferredInstall = null;
  $("#installBtn").hidden = true;
});

if (NATIVE) {
  $("#switchServer").hidden = false;
  $("#switchServer").addEventListener("click", () => AndroidBridge.changeServer());
  $("#connectHint").textContent = "The app found this server automatically. Use Switch server if you move it to another computer or to Termux on the phone.";
}

/* ------------------------------------------------------------------ Claude Code sessions on the laptop */
/* Only the app itself gets these, once it is paired with laptop_helper/: in a browser and without the helper there is no such tab. */
async function loadClaude() {
  const turn = (S.claudeTurn = (S.claudeTurn || 0) + 1);
  const r = await api(`/api/claude${isView("claude") ? "?look" : ""}`).catch(() => null);
  if (!r || turn !== S.claudeTurn) return;
  S.claude = r;
  $("#tabClaude").hidden = !r.paired;
  $$(".for-claude").forEach((x) => (x.hidden = !r.paired));
  SCREEN_HINTS.CLOCK = r.paired ? "D10 = Claude sessions · D6 or D7 = eyes" : "Any button goes back to the eyes";
  if (r.paired) renderClaude(); else if (isView("claude")) showView("device");
}
setInterval(() => { if (isView("claude") && !document.hidden) loadClaude(); }, 10000);

function renderClaude() {
  const c = S.claude, marks = { o: "open", b: "busy", r: "working", a: "working", q: "waiting" };
  $("#claudeState").textContent = !c.laptop ? "laptop not connected" : !c.keychain ? "keychain not connected" : "connected";
  $("#claudeHint").innerHTML = c.laptop
    ? "On the keychain press <b>D10</b> three times: status, clock, Claude. <b>D7</b> opens a session. Hold <b>D7</b>, speak, and send it with <b>D7</b>. The short answer comes on the keychain, the full one here."
    : "The helper on the laptop is not running, or the laptop is asleep or on another Wi-Fi. Start it there with <code>python3 laptop_helper/claude_helper.py run</code>";
  const list = $("#claudeAnswers"), html = (c.answers || []).map((a, i) => `<article class="note">
      <p class="q">${esc(a.title)}</p>
      <p class="meta">${esc(folder(a.folder))} · ${esc(at(a.time))}</p>
      ${a.said ? `<p class="bubble"><span class="who">You said</span>${esc(a.said)}</p>` : ""}
      ${(a.declined || []).length ? `<p class="warnline">Not allowed from the keychain: ${a.declined.map(esc).join(", ")}</p>` : ""}
      <div class="a">${markdown(a.answer)}</div>
      <footer><span></span><span><button data-copyanswer="${i}" title="Copy">Copy</button></span></footer></article>`).join("")
    || `<div class="empty">No answers yet.</div>`;
  if (list.dataset.html !== html) { list.innerHTML = html; list.dataset.html = html; }      // what is being read stays where it is
  $("#claudeSessions").hidden = !(c.sessions || []).length;
  $("#claudeList").innerHTML = (c.sessions || []).map((s) => `<li><span>${esc(s.title)}<small>${esc(folder(s.folder))} · ${esc(at(s.time))}</small></span>
      ${marks[s.mark[0]] ? `<span class="chip">${marks[s.mark[0]]}</span>` : ""}</li>`).join("");
}
const at = (seconds) => shortDate(new Date(seconds * 1000).toISOString());
const folder = (path) => String(path).split("/").filter(Boolean).pop() || "/";
$("#claudeAnswers").addEventListener("click", (e) => {
  const b = e.target.closest("[data-copyanswer]");
  if (b) copyText(S.claude.answers[b.dataset.copyanswer].answer);
});

/* Claude writes Markdown. All of it is escaped first, then a few signs become bold, lists and boxes: the text itself can't add anything to the page. */
function markdown(text) {
  const inline = (t) => t.replace(/`([^`]+)`/g, "<code>$1</code>").replace(/\*\*(.+?)\*\*/g, "<b>$1</b>")
    .replace(/(^|[\s(])\*([^\s*][^*]*)\*(?=[\s).,:;!?]|$)/g, "$1<i>$2</i>")
    .replace(/\[([^\]]+)\]\(([^)\s]+)\)/g, (all, name, to) => (/^https?:/.test(to) && to !== name ? `${name} (${to})` : name));
  const blocks = [];                                         // [kind, lines]
  const add = (kind, line) => { const last = blocks[blocks.length - 1]; if (last && last[0] === kind) last[1].push(line); else blocks.push([kind, [line]]); };
  let code = false;
  for (const line of esc(text).split("\n")) {
    const m = /^\s*(?:[-*+]) +(.*)$/.exec(line), h = /^#{1,6} +(.*)$/.exec(line);
    if (/^\s*```/.test(line)) { code = !code; if (code) blocks.push(["code", []]); }
    else if (code) blocks[blocks.length - 1][1].push(line);
    else if (/^\s*\|/.test(line)) add("table", line);
    else if (h) blocks.push(["h", [inline(h[1])]]);
    else if (m) add("list", inline(m[1]));
    else add("text", inline(line));
  }
  const row = (line, i) => `<tr>${line.trim().replace(/^\||\|$/g, "").split("|").map((c) => `<t${i ? "d" : "h"}>${inline(c.trim())}</t${i ? "d" : "h"}>`).join("")}</tr>`;
  const table = (l) => `<div class="cells"><table>${l.filter((x) => !/^[\s|:-]+$/.test(x)).map(row).join("")}</table></div>`;
  return blocks.map(([kind, l]) => (kind === "code" ? `<pre>${l.join("\n")}</pre>` : kind === "table" ? table(l) : kind === "h" ? `<h4>${l[0]}</h4>`
    : kind === "list" ? `<ul>${l.map((x) => `<li>${x}</li>`).join("")}</ul>` : l.join("\n").trim() && `<div>${l.join("\n").trim()}</div>`)).join("");
}

/* ------------------------------------------------------------------ boot */
if ("serviceWorker" in navigator) navigator.serviceWorker.register("/sw.js").catch(() => {});
renderDevice();
renderPipeline();
connect();
const start = location.hash.slice(1);
if (["device", "notes", "chat", "claude", "diag", "settings"].includes(start)) showView(start);
S.started = true;
sessionStorage.removeItem("again");
