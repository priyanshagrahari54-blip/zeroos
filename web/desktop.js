/* ZEROOS Desktop — working shell: boot → lock → desktop with window
 * manager, launcher, control center, task view, command deck (Ctrl+K),
 * Theme Studio with live animated-wallpaper picker, games HUD, tablet
 * mode, music capsule. Vanilla JS, zero dependencies. */
"use strict";

/* ---------------- helpers ---------------- */
const $ = (s, el = document) => el.querySelector(s);
const $$ = (s, el = document) => [...el.querySelectorAll(s)];
const el = (tag, cls, html) => {
  const n = document.createElement(tag);
  if (cls) n.className = cls;
  if (html != null) n.innerHTML = html;
  return n;
};
function toast(msg) {
  $$(".toast").forEach(t => t.remove());
  const t = el("div", "toast", msg);
  $("#shell").appendChild(t);
  setTimeout(() => t.remove(), 1900);
}

/* ---------------- state ---------------- */
const state = {
  theme: "dark", accent: "#8B5CF6", z: 10,
  wins: new Map(), musicOn: true, focus: false,
  game: false, tablet: false
};

/* ---------------- clock / calendar ---------------- */
function tickClock() {
  const d = new Date();
  const time = d.toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" });
  $("#tb-clock").textContent = time;
  $("#lock-time").textContent = time;
  $("#lock-date").textContent = d.toLocaleDateString([], {
    weekday: "long", month: "long", day: "numeric" });
}
setInterval(tickClock, 1000); tickClock();

(function buildCal() {
  const g = $("#cal-grid");
  ["M","T","W","T","F","S","S"].forEach(h =>
    g.appendChild(el("span", "head", h)));
  for (let d = 1; d <= 30; d++)
    g.appendChild(el("span", d === 24 ? "today" : "", String(d)));
})();

/* ---------------- window manager ---------------- */
function createWindow(opts) {
  if (state.wins.has(opts.id)) {
    const w = state.wins.get(opts.id);
    w.el.classList.remove("hidden"); focusWin(w); return w;
  }
  const w = el("div", "win");
  w.style.cssText = `left:${opts.x}px;top:${opts.y}px;width:${opts.w}px;height:${opts.h}px`;
  const bar = el("div", "win-bar");
  const dots = el("div", "wdots",
    `<b class="x"></b><b class="m"></b><b class="c"></b>`);
  const title = el("div", "win-title",
    `<span class="di ${opts.icon}" style="width:20px;height:20px;border-radius:6px"></span>${opts.title}`);
  bar.append(dots, title);
  const body = el("div", "win-body");
  w.append(bar, body);
  $("#windows").appendChild(w);

  const win = { el: w, body, id: opts.id, max: false, prev: null };
  state.wins.set(opts.id, win);
  opts.render(body, win);
  markRunning(opts.id, true);

  dots.querySelector(".x").onclick = e => { e.stopPropagation(); closeWin(win); };
  dots.querySelector(".m").onclick = e => { e.stopPropagation(); w.classList.add("hidden"); };
  dots.querySelector(".c").onclick = e => {
    e.stopPropagation();
    if (state.tablet) return;
    if (!win.max) {
      win.prev = { l: w.style.left, t: w.style.top, w: w.style.width, h: w.style.height };
      w.style.cssText = "left:2.5%;top:88px;width:95%;height:calc(100% - 210px)";
      win.max = true;
    } else {
      w.style.cssText = `left:${win.prev.l};top:${win.prev.t};width:${win.prev.w};height:${win.prev.h}`;
      win.max = false;
    }
  };

  w.addEventListener("pointerdown", () => focusWin(win));
  dragify(w, bar);
  focusWin(win);
  return win;
}
function focusWin(win) {
  state.z += 1;
  win.el.style.zIndex = state.z;
  $$(".win").forEach(x => x.classList.remove("focused"));
  win.el.classList.add("focused");
}
function closeWin(win) {
  win.el.remove(); state.wins.delete(win.id);
  markRunning(win.id, false);
  toast(`${win.id} closed`);
}
function markRunning(id, on) {
  $$(`.dock-app[data-app="${id}"]`).forEach(b =>
    b.classList.toggle("running", on));
}
function dragify(win, handle) {
  let sx, sy, ox, oy, on = false;
  handle.addEventListener("pointerdown", e => {
    if (e.target.closest(".wdots") || state.tablet) return;
    on = true; sx = e.clientX; sy = e.clientY;
    ox = win.offsetLeft; oy = win.offsetTop;
    handle.setPointerCapture(e.pointerId);
  });
  handle.addEventListener("pointermove", e => {
    if (!on) return;
    win.style.left = Math.max(0, ox + e.clientX - sx) + "px";
    win.style.top = Math.max(70, oy + e.clientY - sy) + "px";
  });
  handle.addEventListener("pointerup", () => on = false);
}

/* ---------------- apps ---------------- */
const APPS = {
  files: {
    title: "Files", icon: "di-folder",
    render(b) {
      const items = [
        ["Projects", "#10B981"], ["Design", "#3B82F6"], ["Music", "#8B5CF6"],
        ["Photos", "#EF4444"], ["Documents", "#FBBF73"], ["Downloads", "#60A5FA"],
      ];
      b.innerHTML = `
        <div class="row" style="margin:6px 0 14px">
          <input placeholder="Search files…" style="max-width:280px">
          <div class="grow"></div>
          <button class="btn ghost">New folder</button>
        </div>
        <div class="row" style="gap:14px;align-items:stretch">
          <div style="width:180px">
            ${["Home","Recent","Favorites","Trash","Cloud Drive"].map((s, i) =>
              `<div class="side-item ${i===0?"active":""}">▸ ${s}</div>`).join("")}
          </div>
          <div class="grow">
            <div style="display:grid;grid-template-columns:repeat(3,1fr);gap:12px">
              ${items.map(([n, c]) => `
                <div class="tile" style="background:${c}22;border-color:${c}55">
                  <div style="width:38px;height:28px;border-radius:7px;background:${c};margin-bottom:10px"></div>
                  <b style="font-size:13px">${n}</b>
                  <div class="muted">12 items</div>
                </div>`).join("")}
            </div>
            <div class="pane" style="margin-top:14px">
              <div class="muted" style="margin-bottom:8px">Recent</div>
              ${["aurora-sketch.png","notes-april.md","demo.mp4","budget.csv"].map(f =>
                `<div class="row" style="padding:7px 4px;font-size:13px">
                   <span>◈</span><span>${f}</span>
                   <div class="grow"></div><span class="muted">2 days ago</span>
                 </div>`).join("")}
            </div>
          </div>
        </div>`;
      b.querySelectorAll(".tile").forEach(t =>
        t.onclick = () => toast("Folder opened · " + t.querySelector("b").textContent));
    }
  },
  browser: {
    title: "Nova Browser", icon: "di-globe",
    render(b) {
      b.innerHTML = `
        <div class="row" style="margin:8px 0 12px;gap:8px">
          <button class="btn ghost" style="padding:8px 12px">←</button>
          <button class="btn ghost" style="padding:8px 12px">→</button>
          <input value="nova.search" style="border-radius:999px">
          <button class="btn">Search</button>
        </div>
        <div style="text-align:center;margin:22px 0">
          <div style="width:88px;height:88px;border-radius:24px;margin:0 auto 14px;
            background:linear-gradient(135deg,#60A5FA,#EF4444 55%,#8B5CF6);
            box-shadow:0 18px 50px rgba(139,92,246,.5)"></div>
          <h2 style="font-size:30px">Nova Search</h2>
          <p class="muted" style="font-size:14px;margin-top:6px">Search without limits. Find with clarity.</p>
        </div>
        <div class="row" style="justify-content:center;gap:8px;margin:12px 0 18px">
          ${["All","Images","Videos","Articles","Products","News"].map((c, i) =>
            `<button class="chip ${i===0?"active":""}">${c}</button>`).join("")}
        </div>
        <div style="display:grid;grid-template-columns:repeat(3,1fr);gap:12px">
          ${[["Article","Minimal Interfaces","Simplicity creates meaningful digital design.","#8B5CF6"],
             ["Video","Designing Fluid Motion","Motion and light shape human experiences.","#EF4444"],
             ["Product","Aura Pro X1 Headphones","Immersive sound. Effortless style.","#10B981"]]
            .map(([tag, t, d, c]) => `
            <div class="tile" style="background:${c}1c">
              <div style="height:86px;border-radius:10px;background:linear-gradient(140deg,${c},${c}66);margin-bottom:10px">
                <span class="chip" style="margin:10px">${tag}</span></div>
              <b style="font-size:13.5px">${t}</b>
              <div class="muted" style="margin-top:4px">${d}</div>
            </div>`).join("")}
        </div>`;
    }
  },
  music: {
    title: "Music", icon: "di-music",
    render(b) {
      b.innerHTML = `
        <div class="row" style="gap:18px;align-items:flex-start">
          <div>
            <div id="alb" style="width:180px;height:180px;border-radius:18px;
              background:linear-gradient(150deg,#22D3EE,#3B82F6 55%,#F472B6);
              box-shadow:0 24px 60px rgba(59,130,246,.45)"></div>
          </div>
          <div class="grow">
            <h2 style="font-size:22px">Aurora Skies</h2>
            <div class="muted">Nova Lune · Silk Horizon · 2026</div>
            <canvas id="bigwave" width="360" height="64" style="margin:14px 0;width:100%"></canvas>
            <div class="row"><span class="muted">1:58</span>
              <div class="grow" style="height:6px;border-radius:3px;background:#ffffff33">
                <div style="width:52%;height:100%;border-radius:3px;background:linear-gradient(90deg,#8B5CF6,#F472B6)"></div>
              </div>
              <span class="muted">3:47</span></div>
            <div class="row" style="gap:18px;margin-top:14px">
              <button class="cap-play" id="prev" style="width:38px;height:38px;font-size:13px;background:linear-gradient(135deg,#8B5CF6,#3B82F6)">◀◀</button>
              <button class="cap-play" id="play" style="width:56px;height:56px;font-size:17px">▶</button>
              <button class="cap-play" id="next" style="width:38px;height:38px;font-size:13px;background:linear-gradient(135deg,#8B5CF6,#3B82F6)">▶▶</button>
            </div>
          </div>
        </div>
        <div class="pane" style="margin-top:16px">
          <div class="muted" style="margin-bottom:8px">Playlist</div>
          ${[["Midnight Drive","3:47",1],["Glass Cities","4:12",0],["Slow Orbit","3:20",0],
             ["Paper Planes","4:05",0],["Afterglow","3:31",0]].map(([n, d, cur]) => `
            <div class="row" style="padding:9px 10px;border-radius:10px;${cur?"background:#8B5CF633":""}">
              <span class="di di-music" style="width:26px;height:26px;border-radius:8px"></span>
              <b style="font-size:13px">${n}</b>
              <div class="grow"></div><span class="muted">${d}</span>
            </div>`).join("")}
        </div>`;
      /* animated waveform on the big canvas */
      const c = $("#bigwave"), g = c.getContext("2d");
      let ph = 0;
      (function wv() {
        if (!document.body.contains(c)) return;
        g.clearRect(0, 0, 360, 64);
        for (let x = 0; x < 360; x += 4) {
          const h = 8 + 22 * Math.abs(Math.sin(x / 34 + ph)) * (0.5 + 0.5 * Math.sin(x / 11 - ph));
          const gr = g.createLinearGradient(0, 32 - h, 0, 32 + h);
          gr.addColorStop(0, "#22D3EE"); gr.addColorStop(1, "#F472B6");
          g.fillStyle = gr;
          g.fillRect(x, 32 - h, 2.4, h * 2);
        }
        if (state.musicOn) ph += .06;
        requestAnimationFrame(wv);
      })();
      $("#play").onclick = e => {
        state.musicOn = !state.musicOn;
        e.target.textContent = state.musicOn ? "▶" : "❚❚";
        $("#cap-play").textContent = state.musicOn ? "▶" : "❚❚";
      };
    }
  },
  terminal: {
    title: "Terminal", icon: "di-term",
    render(b) {
      b.innerHTML = `
        <div class="row" style="gap:8px;margin:6px 0 10px">
          <button class="chip active">Terminal</button>
          <button class="chip">Build</button>
          <button class="chip">Logs</button>
          <div class="grow"></div>
          <button class="btn ghost" style="padding:7px 14px">Clear</button>
        </div>
        <div class="row" style="gap:12px;align-items:flex-start">
          <div class="pane" style="width:210px">
            <div class="muted">PROJECT</div>
            ${["zeroos-kernel","arch","x86_64","drivers","session.zig","Makefile"].map((f, i) =>
              `<div class="side-item ${i===4?"active":""}">▸ ${f}</div>`).join("")}
            <div class="muted" style="margin-top:10px">SESSIONS</div>
            <div class="side-item active"><span class="dot dot-mint"></span> kernel-build</div>
            <div class="side-item"><span class="dot" style="background:#ffffff55"></span> driver-test</div>
            <button class="btn" style="width:100%;margin-top:10px">+ New session</button>
          </div>
          <div id="term-out" class="grow" style="background:#0A0F1E;border-radius:14px;padding:16px;
               font:13px/1.75 ui-monospace,Consolas,monospace;color:#9FE8C7;height:340px;overflow:auto">
            <div><span style="color:#60A5FA">ae@zeroos</span>:<span style="color:#C4B5FD">~/kernel</span>$ make session-font-check</div>
            <div>&gt; make session-font-check</div>
            <div>✓ Checking session font configuration... [PASS]</div>
            <div>✓ Verifying font files... [PASS]</div>
            <div>✓ Validating glyph coverage (1285 glyphs)... [PASS]</div>
            <div>✓ Testing font rendering pipeline... [PASS]</div>
            <div>✓ Comparing against baseline... [PASS]</div>
            <div style="margin-top:8px">All 5 checks passed. <span style="color:#FBBF73">0 disk reads · 0 allocations</span></div>
            <div style="margin-top:8px"><span style="color:#60A5FA">ae@zeroos</span>:<span style="color:#C4B5FD">~/kernel</span>$ <span style="background:#fff;width:8px;height:15px;display:inline-block;vertical-align:middle"></span></div>
          </div>
          <div class="pane" style="width:210px">
            <div class="muted">SYSTEM</div>
            ${[["CPU","18%","#10B981"],["Memory","54%","#60A5FA"],["Disk","0%","#8B5CF6"]].map(([k, v, c]) => `
              <div style="margin:12px 0">
                <div class="row"><span style="font-size:12px">${k}</span>
                  <div class="grow"></div><b style="color:${c}">${v}</b></div>
                <div style="height:5px;border-radius:3px;background:#ffffff22;margin-top:6px">
                  <div style="width:${v};height:100%;border-radius:3px;background:${c}"></div></div>
              </div>`).join("")}
            <div class="muted" style="margin:14px 0 8px">QUICK ACTIONS</div>
            ${["Clean cache","Run font check","Build kernel","View logs"].map(a =>
              `<div class="side-item" data-run="${a}">▸ ${a}</div>`).join("")}
          </div>
        </div>`;
      b.querySelectorAll("[data-run]").forEach(x =>
        x.onclick = () => {
          const o = $("#term-out");
          o.insertAdjacentHTML("beforeend",
            `<div><span style="color:#60A5FA">ae@zeroos</span>:<span style="color:#C4B5FD">~/kernel</span>$ ${x.dataset.run.toLowerCase().replace(/ /g, "-")}</div><div>✓ done — zero disk I/O</div>`);
          o.scrollTop = o.scrollHeight;
        });
    }
  },
  settings: {
    title: "Settings", icon: "di-gear",
    render(b) {
      const cards = [
        ["Wi-Fi","Connected","#60A5FA"],["Bluetooth","On","#8B5CF6"],["Display","65%","#10B981"],
        ["Sound","Speakers","#EF4444"],["Storage","RAM-only · 0 HDD","#10B981"],["Battery","87%","#FBBF73"],
        ["Workspaces","2 active","#60A5FA"],["Focus","Schedule","#EF4444"],["Updates","Available","#8B5CF6"]];
      b.innerHTML = `
        <div class="row" style="margin:8px 0 16px">
          <div class="avatar a-sky">A</div>
          <div><h2 style="font-size:22px">Alex R.</h2>
            <div class="muted">ZEROOS · ZeroBook 14 · on-device</div></div>
          <div class="grow"></div>
          <input placeholder="Search settings…" style="max-width:220px">
        </div>
        <div style="display:grid;grid-template-columns:repeat(3,1fr);gap:12px">
          ${cards.map(([t, s, c]) => `
            <div class="tile" style="background:${c}22">
              <div class="la-icon" style="background:${c};width:34px;height:34px;border-radius:10px;margin-bottom:8px"></div>
              <b style="font-size:13.5px">${t}</b>
              <div class="muted">${s}</div>
            </div>`).join("")}
        </div>`;
    }
  },
  theme: {
    title: "Theme Studio", icon: "di-spark",
    render(b) {
      b.innerHTML = `
        <div class="row" style="margin:8px 0 14px">
          <h2 style="font-size:20px">Prism Studio</h2>
          <div class="grow"></div>
          <span class="chip active">ANIMATED</span>
        </div>
        <div class="muted" style="margin:6px 0 10px">Accent color</div>
        <div class="row" style="gap:12px">
          ${["#60A5FA","#8B5CF6","#EF4444","#10B981","#FBBF73"].map(c => `
            <button class="acc" data-c="${c}" style="width:42px;height:42px;border-radius:50%;cursor:pointer;
              border:3px solid ${c === state.accent ? "#fff" : "transparent"};background:${c};
              box-shadow:0 10px 26px ${c}66"></button>`).join("")}
        </div>
        <div class="muted" style="margin:18px 0 10px">Animated wallpaper — zero-load</div>
        <div class="row" style="gap:12px;align-items:stretch" id="wpick">
          ${WP.styles.map((n, i) => `
            <div class="wp-item" data-i="${i}" style="cursor:pointer;flex:1">
              <canvas class="wp-thumb" data-i="${i}" width="132" height="80"
                style="width:100%;border-radius:12px;border:2px solid ${i === WP.getStyle() ? "#fff" : "#ffffff2c"}"></canvas>
              <div class="muted" style="text-align:center;margin-top:6px">${n}</div>
            </div>`).join("")}
        </div>
        <div class="row" style="margin-top:18px">
          <div class="pane grow">
            <b style="font-size:13px">Motion</b>
            <div class="muted">Animation pauses when idle — 0 load</div>
          </div>
          <button class="btn" id="motion-toggle">Motion: ON</button>
          <button class="btn ghost" id="light-toggle">Light mode</button>
        </div>`;
      /* live thumbnails: paint each style once + animate the selected */
      const thumbs = $$(".wp-thumb", b);
      thumbs.forEach(c => {
        const g = c.getContext("2d");
        const img = g.createLinearGradient(0, 0, 132, 80);
        img.addColorStop(0, "#0B1020"); img.addColorStop(1, "#1B2545");
        g.fillStyle = img; g.fillRect(0, 0, 132, 80);
        const i = +c.dataset.i;
        const mini = [
          () => { g.fillStyle = "#60A5FA55"; g.beginPath(); g.arc(40, 26, 30, 0, 7); g.fill();
                  g.fillStyle = "#8B5CF655"; g.beginPath(); g.arc(95, 55, 34, 0, 7); g.fill(); },
          () => { ["#60A5FA","#8B5CF6","#EF4444"].forEach((col, k) => { g.strokeStyle = col; g.beginPath();
                    for (let x = 0; x <= 132; x += 6) { const y = 22 + k * 18 + Math.sin(x / 16 + k) * 7;
                      x ? g.lineTo(x, y) : g.moveTo(x, y); } g.stroke(); }); },
          () => { for (let y = 8; y < 80; y += 12) for (let x = 8; x < 132; x += 12) {
                    g.fillStyle = ((x + y) % 24 ? "#ffffff33" : "#60A5FA88");
                    g.beginPath(); g.arc(x, y, 1.8, 0, 7); g.fill(); } },
          () => { g.fillStyle = "#60A5FA55"; g.beginPath(); g.arc(38, 30, 28, 0, 7); g.fill();
                  g.fillStyle = "#FBBF7355"; g.beginPath(); g.arc(100, 50, 30, 0, 7); g.fill(); },
          () => { for (let k = 0; k < 26; k++) { g.fillStyle = k % 3 ? "#ffffff88" : "#60A5FAaa";
                    g.beginPath(); g.arc((k * 47) % 132, (k * 31) % 80, k % 5 ? 1 : 1.8, 0, 7); g.fill(); } },
        ][i];
        mini();
      });
      $$(".wp-item", b).forEach(it => it.onclick = () => {
        WP.setStyle(+it.dataset.i);
        $$(".wp-thumb", b).forEach(c =>
          c.style.borderColor = +c.dataset.i === WP.getStyle() ? "#fff" : "#ffffff2c");
        toast("Wallpaper → " + WP.styles[+it.dataset.i] + " · zero-load");
      });
      $$(".acc", b).forEach(a => a.onclick = () => setAccent(a.dataset.c, b));
      $("#motion-toggle", b).onclick = e => {
        const on = e.target.textContent.includes("ON");
        WP.setMotion(!on);
        e.target.textContent = "Motion: " + (on ? "OFF" : "ON");
      };
      $("#light-toggle", b).onclick = () => setTheme(state.theme === "dark" ? "light" : "dark");
    }
  },
  ai: {
    title: "ZERO AI", icon: "di-ai",
    render(b) {
      b.innerHTML = `
        <div class="row" style="margin:8px 0 14px">
          <div class="la-icon" style="width:44px;height:44px;border-radius:14px;
            background:linear-gradient(135deg,#8B5CF6,#3B82F6)">✦</div>
          <div><b style="font-size:16px">ZERO AI</b>
            <div class="muted">On-device · private by default</div></div>
          <div class="grow"></div>
          <span class="chip"><span class="dot dot-mint"></span> local</span>
        </div>
        <div class="pane" style="background:#8B5CF622">
          <div class="row"><div class="avatar a-sky" style="width:32px;height:32px;font-size:14px">A</div>
            <div>Summarize the selected text and list action items.</div></div>
        </div>
        <div class="pane" style="margin-top:12px;background:linear-gradient(135deg,#8B5CF633,#3B82F622)">
          <div class="row" style="align-items:flex-start">
            <div class="la-icon" style="width:32px;height:32px;background:linear-gradient(135deg,#8B5CF6,#60A5FA)">✦</div>
            <div><b>Summary</b>
              <div style="margin-top:6px;font-size:13px;line-height:1.6">
                ZERO Material gives four surface levels with a solid fallback for glass.
                <div style="margin-top:10px" class="muted">✓ 3 action items found</div>
                <div>· Finalize surface tokens</div>
                <div>· Document glass fallback</div>
                <div>· Ship motion budget spec</div>
              </div></div>
          </div>
        </div>
        <div class="row" style="gap:8px;margin:14px 0">
          ${["Summarize","Translate","Explain","Rewrite"].map((c, i) =>
            `<button class="chip ${i===0?"active":""}">${c}</button>`).join("")}
        </div>
        <div class="row">
          <input id="ai-in" placeholder="Ask anything…">
          <button class="btn" id="ai-send">Send</button>
        </div>
        <div class="pane" style="margin-top:14px;text-align:center">
          <span class="dot dot-mint"></span> On-device — data stays local
        </div>`;
      const replies = [
        "Here are 3 action items from your text — all handled locally.",
        "Translated to Hindi: aapka content taiyar hai. 0 bytes left the device.",
        "Explained: glass surfaces fall back to solid fill when blur is off.",
        "Rewritten in a concise tone — see the panel above."];
      $("#ai-send", b).onclick = () => {
        const q = $("#ai-in", b).value.trim();
        toast(q ? "ZERO AI (on-device): " + replies[Math.floor(Math.random() * replies.length)]
                : "Type something to ask ZERO AI");
        $("#ai-in", b).value = "";
      };
    }
  },

  security: {
    title: "Security & Privacy", icon: "di-spark",
    render(b) {
      b.innerHTML = `
        <div class="row" style="margin:8px 0 16px">
          <div class="la-icon" style="width:46px;height:46px;border-radius:14px;
            background:linear-gradient(135deg,#60A5FA,#8B5CF6)">◈</div>
          <h2 style="font-size:22px">Security & Privacy</h2>
          <div class="grow"></div>
          <span class="chip active" style="background:#10B981">All Clear</span>
        </div>
        <div class="row" style="gap:14px;align-items:stretch">
          <div class="pane" style="width:260px;text-align:center">
            <div style="width:130px;height:130px;border-radius:50%;margin:14px auto;
              border:10px solid #fff;box-shadow:0 0 40px #60A5FA88;display:grid;place-items:center">
              <b style="font-size:34px">92</b></div>
            <div class="muted">Protection score</div>
            ${["Firewall active","Encryption on","Biometrics enrolled"].map(r => `
              <div class="row" style="margin-top:12px"><span style="font-size:13px">${r}</span>
                <div class="grow"></div><span style="color:#10B981">✓</span></div>`).join("")}
          </div>
          <div style="display:grid;grid-template-columns:1fr 1fr;gap:10px;flex:1">
            ${[["Camera","5 apps","#10B981",1],["Microphone","3 apps","#EF4444",1],
               ["Location","2 apps","#3B82F6",1],["Files","7 apps","#8B5CF6",1]]
              .map(([t, s2, c, on]) => `
              <div class="tile" style="background:${c}1c;display:flex;flex-direction:column">
                <div class="la-icon" style="width:36px;height:36px;background:${c}"></div>
                <b style="margin-top:8px;font-size:14px">${t}</b>
                <div class="muted">${s2}</div>
                <div class="grow"></div>
                <div style="width:44px;height:25px;border-radius:99px;background:${on ? c : "#ffffff33"};position:relative">
                  <div style="width:19px;height:19px;border-radius:50%;background:#fff;position:absolute;top:3px;right:3px"></div></div>
              </div>`).join("")}
          </div>
          <div class="pane" style="width:280px">
            <b style="font-size:14px">On-device activity</b>
            <canvas id="sec-graph" width="240" height="90" style="width:100%;margin:10px 0"></canvas>
            <div><b style="color:#10B981">0 bytes</b> <span class="muted">uploaded today</span></div>
            <div style="margin-top:6px"><b style="color:#10B981">3 apps</b> <span class="muted">blocked from tracking</span></div>
            <div class="row" style="background:#070B14;border-radius:99px;padding:12px 18px;margin-top:12px">
              <span>🔒</span><b style="font-size:13px">Vault - locked</b><div class="grow"></div><span>🔒</span></div>
            <button class="btn ghost" style="width:100%;margin-top:10px" id="sec-unlock">Unlock with fingerprint</button>
          </div>
        </div>
        <div class="pane" style="margin-top:12px">
          <div class="row" style="justify-content:space-between">
            ${["Firewall updated","Vault locked","Permission blocked","Scan complete"].map((l, i) => `
              <div style="text-align:center;font-size:11px">
                <div style="width:10px;height:10px;border-radius:50%;margin:0 auto 6px;
                  background:${i === 3 ? "#94A3B8" : "#10B981"};box-shadow:0 0 10px ${i === 3 ? "#94A3B8" : "#10B981"}"></div>
                <span class="muted">${l}</span></div>`).join("")}
          </div>
        </div>`;
      const c = $("#sec-graph"), g = c.getContext("2d");
      g.strokeStyle = "#10B981"; g.lineWidth = 3; g.beginPath();
      for (let x = 0; x <= 240; x += 6) {
        const y = 60 - Math.sin(x / 24) * 22 - Math.sin(x / 9) * 10 - x / 8;
        x ? g.lineTo(x, y) : g.moveTo(x, y);
      }
      g.stroke();
      $("#sec-unlock", b).onclick = () => toast("Vault unlocked · on-device biometrics");
    }
  },
  game: {
    title: "Game Mode", icon: "di-spark",
    render(b) {
      b.innerHTML = `
        <div class="row"><h2 style="font-size:20px">Game Mode</h2>
          <div class="grow"></div>
          <span class="chip active"><span class="dot dot-mint"></span> 144 FPS</span></div>
        <div style="display:grid;grid-template-columns:repeat(3,1fr);gap:12px;margin-top:14px">
          ${[["FPS","144","#10B981"],["Frame time","8.2 ms","#60A5FA"],["GPU","71°C","#FBBF73"]]
            .map(([k, v, c]) => `
            <div class="tile" style="background:${c}22;text-align:center">
              <div style="font-size:26px;font-weight:800;color:${c}">${v}</div>
              <div class="muted">${k}</div></div>`).join("")}
        </div>
        <div class="pane" style="margin-top:14px">
          <div class="muted" style="margin-bottom:10px">Performance profile</div>
          <div class="row" style="gap:8px">
            <button class="chip">Eco</button><button class="chip">Balanced</button>
            <button class="chip active">Turbo</button>
            <div class="grow"></div>
            <button class="btn" id="rec">● Capture</button>
          </div>
        </div>
        <div class="pane" style="margin-top:12px">
          <div class="muted">Histogram — last 20 frames</div>
          <div class="row" style="gap:3px;height:70px;align-items:flex-end;margin-top:8px">
            ${Array.from({ length: 20 }, (_, i) =>
              `<div style="flex:1;height:${40 + ((i * 37) % 60)}%;border-radius:3px;
                 background:${i === 12 ? "#fff" : "#10B981"}"></div>`).join("")}
          </div>
        </div>`;
      $("#rec", b).onclick = () => toast("Capture saved · 1080p60 · in RAM");
    }
  },
  notes: {
    title: "Notes", icon: "di-folder",
    render(b) {
      b.innerHTML = `
        <div class="row" style="gap:8px;margin:6px 0 12px">
          ${["✎","✓","▶","🔍","🔒"].map((ic, i) =>
            `<button class="chip ${i===0?"active":""}" style="font-size:15px">${ic}</button>`).join("")}
        </div>
        <div class="pane" style="min-height:300px;font-size:14px;line-height:2">
          <b>April 24 — design review</b><br>
          · Surface tokens: 4 levels locked<br>
          · Animated wallpaper ships zero-load<br>
          · Motion budget: idle pauses all animation<br>
          <span style="opacity:.6">Type here…</span>
        </div>`;
    }
  }
};

/* ---------------- launcher ---------------- */
function openLauncher() {
  const L = $("#launcher");
  const ids = Object.keys(APPS);
  L.innerHTML = `
    <div class="cmdk-input"><span class="muted" style="font-size:18px">⌕</span>
      <input id="la-q" placeholder="Search apps, files, actions…"></div>
    <div class="la-grid" id="la-grid">
      ${ids.map(id => `
        <div class="la-app" data-app="${id}">
          <div class="la-icon" style="background:linear-gradient(135deg,var(--accent),var(--blue))">${APPS[id].title[0]}</div>
          <div><b style="font-size:13.5px">${APPS[id].title}</b>
            <div class="muted">Open ${APPS[id].title.toLowerCase()}</div></div>
        </div>`).join("")}
    </div>`;
  L.classList.remove("hidden");
  const q = $("#la-q"); q.focus();
  q.oninput = () => {
    const f = q.value.toLowerCase();
    $$(".la-app", L).forEach(a =>
      a.classList.toggle("hidden", !a.textContent.toLowerCase().includes(f)));
  };
  $$(".la-app", L).forEach(a => a.onclick = () => {
    L.classList.add("hidden");
    const id = a.dataset.app;
    createWindow({ id, ...APPS[id], x: 240 + Math.random() * 160,
                   y: 120 + Math.random() * 80, w: 860, h: 560 });
  });
}

/* ---------------- control center ---------------- */
function openControl() {
  const C = $("#control");
  const tog = (n, s, on) => `
    <div class="tile row" style="background:${s}22;cursor:pointer" data-t="${n}">
      <div class="la-icon" style="width:36px;height:36px;background:${s}"></div>
      <b style="font-size:13px">${n}</b><div class="grow"></div>
      <div style="width:44px;height:25px;border-radius:99px;background:${on ? s : "#ffffff33"};
        position:relative"><div style="width:19px;height:19px;border-radius:50%;background:#fff;
        position:absolute;top:3px;${on ? "right:3px" : "left:3px"}"></div></div>
    </div>`;
  C.innerHTML = `
    <div class="pane" style="background:rgba(10,14,28,.8)">
      <div class="row">
        <div style="width:46px;height:46px;border-radius:14px;
          background:linear-gradient(135deg,#22D3EE,#3B82F6 55%,#F472B6)"></div>
        <div><b>Ethereal Drift</b><div class="muted">Solaris</div></div>
        <div class="grow"></div>
        <button class="cap-play" id="cc-play">▶</button>
      </div>
      <canvas id="cc-wave" width="340" height="30" style="width:100%;margin-top:10px"></canvas>
      <div class="row muted"><span>1:24</span>
        <div class="grow" style="height:5px;border-radius:3px;background:#ffffff22">
          <div style="width:42%;height:100%;border-radius:3px;background:#fff"></div></div>
        <span>3:58</span></div>
    </div>
    <div style="display:grid;grid-template-columns:1fr 1fr;gap:10px;margin-top:12px">
      ${tog("Wi-Fi", "#60A5FA", 1)}${tog("Bluetooth", "#8B5CF6", 1)}
      ${tog("Do Not Disturb", "#EF4444", 1)}${tog("Night Light", "#FBBF73", 0)}
      ${tog("Focus", "#EF4444", 1)}${tog("Airplane", "#60A5FA", 0)}
    </div>
    <div class="pane" style="margin-top:12px">
      <div class="row"><b style="font-size:12.5px">Brightness</b><div class="grow"></div>
        <input type="range" min="0" max="100" value="76" style="width:170px"></div>
      <div class="row" style="margin-top:10px"><b style="font-size:12.5px">Volume</b><div class="grow"></div>
        <input type="range" min="0" max="100" value="64" style="width:170px"></div>
    </div>
    <div class="row" style="margin-top:12px">
      <button class="btn ghost grow" id="cc-game">Game Mode</button>
      <button class="btn ghost grow" id="cc-tablet">Tablet Mode</button>
      <button class="btn grow" id="cc-all">All Settings</button>
    </div>`;
  C.classList.remove("hidden");
  $$("[data-t]", C).forEach(t => t.onclick = () =>
    toast(t.dataset.t + " toggled"));
  $("#cc-play").onclick = e => {
    state.musicOn = !state.musicOn;
    e.target.textContent = state.musicOn ? "▶" : "❚❚";
    $("#cap-play").textContent = state.musicOn ? "▶" : "❚❚";
  };
  $("#cc-game").onclick = () => { C.classList.add("hidden"); toggleGame(); };
  $("#cc-tablet").onclick = () => { C.classList.add("hidden"); toggleTablet(); };
  $("#cc-all").onclick = () => {
    C.classList.add("hidden");
    createWindow({ id: "settings", ...APPS.settings, x: 220, y: 110, w: 900, h: 580 });
  };
  /* mini waveform */
  const c = $("#cc-wave"), g = c.getContext("2d");
  let ph = 0;
  (function wv() {
    if (!document.body.contains(c)) return;
    g.clearRect(0, 0, 340, 30);
    for (let x = 0; x < 340; x += 4) {
      const h = 3 + 11 * Math.abs(Math.sin(x / 26 + ph));
      g.fillStyle = x < 150 ? "#F472B6" : "#60A5FA";
      g.fillRect(x, 15 - h, 2, h * 2);
    }
    if (state.musicOn) ph += .07;
    requestAnimationFrame(wv);
  })();
}

/* ---------------- task view ---------------- */
function openTaskView() {
  const T = $("#taskview");
  if (state.wins.size === 0) { toast("No open windows"); return; }
  T.innerHTML = "";
  [...state.wins.values()].forEach(w => {
    const c = el("div", "tv-card",
      `<b>${w.id[0].toUpperCase() + w.id.slice(1)}</b>`);
    c.onclick = () => { T.classList.add("hidden"); focusWin(w); w.el.classList.remove("hidden"); };
    T.appendChild(c);
  });
  T.classList.remove("hidden");
  T.onclick = e => { if (e.target === T) T.classList.add("hidden"); };
}

/* ---------------- command deck (Ctrl+K) ---------------- */
const COMMANDS = [
  ["Files", "F", () => openApp("files")],
  ["Nova Browser", "B", () => openApp("browser")],
  ["Terminal", "T", () => openApp("terminal")],
  ["Take Screenshot", "S", () => toast("Screenshot saved to RAM · 0 disk")],
  ["Start Focus Session", "D", () => { state.focus = !state.focus;
    $("#btn-focus").classList.toggle("active", state.focus);
    toast(state.focus ? "Focus on · notifications muted" : "Focus off"); }],
  ["Toggle Dark Mode", "L", () => setTheme(state.theme === "dark" ? "light" : "dark")],
  ["Ask ZERO AI", "AI", () => openApp("ai")],
  ["Open Theme Studio", "TS", () => openApp("theme")],
  ["Game Mode", "G", toggleGame],
  ["Tablet Mode", "TB", toggleTablet],
  ["Security & Privacy", "SE", () => openApp("security")],
];
function openCmdk() {
  const K = $("#cmdk");
  K.innerHTML = `
    <div class="cmdk glass">
      <div class="row" style="margin-bottom:12px">
        <div class="prism-logo"></div>
        <b style="letter-spacing:.2em;font-size:13px">HALO</b>
        <div class="grow"></div>
        <span class="kbd">Ctrl</span><span class="kbd">K</span>
      </div>
      <div class="cmdk-input">⌕<input id="ck-q" placeholder="deploy the staging build…"></div>
      <div class="cmdk-list" id="ck-list">
        ${COMMANDS.map((c, i) => `
          <div class="cmdk-row ${i === 4 ? "sel" : ""}" data-i="${i}">
            <div class="la-icon" style="width:32px;height:32px;background:var(--accent)"></div>
            <b style="font-size:13.5px">${c[0]}</b><div class="grow"></div>
            <span class="kbd">${c[1]}</span>
          </div>`).join("")}
      </div>
      <div class="row muted" style="margin-top:12px">
        <span>↑↓ navigate</span><span>⏎ run</span><span>esc close</span>
        <div class="grow"></div>
        <span class="chip"><span class="dot dot-mint"></span> on-device</span>
      </div>
    </div>`;
  K.classList.remove("hidden");
  const q = $("#ck-q"); q.focus();
  q.oninput = () => {
    const f = q.value.toLowerCase();
    $$(".cmdk-row", K).forEach(r =>
      r.classList.toggle("hidden", !r.textContent.toLowerCase().includes(f)));
  };
  $$(".cmdk-row", K).forEach(r => r.onclick = () => {
    K.classList.add("hidden");
    COMMANDS[+r.dataset.i][2]();
  });
}


/* ---------------- notification center (screen 19) ---------------- */
function openNotif() {
  const N = $("#control");
  N.style.cssText = "right:28px;top:80px;width:420px;max-height:82vh;overflow:auto;padding:18px";
  N.innerHTML = `
    <div class="row"><h2 style="font-size:26px">Today</h2>
      <div class="grow"></div>
      <button class="chip" id="na-clear">Clear all</button></div>
    <div class="muted">Thu, April 24</div>
    <div class="row" style="justify-content:space-between;margin:14px 0">
      ${["Mon|21","Tue|22","Wed|23","Thu|24","Fri|25","Sat|26","Sun|27"].map(d => {
        const [dd, n] = d.split("|");
        const today = n === "24", sel = n === "25";
        return `<div style="text-align:center;font-size:11px">
          <div class="muted">${dd}</div>
          <div style="width:30px;height:30px;line-height:30px;border-radius:50%;margin-top:4px;
            font-weight:700;font-size:13px;${today ? "background:#10B981;color:#fff;box-shadow:0 0 14px #10B98188"
            : sel ? "border:2px solid #10B981;color:#10B981" : "color:var(--txt-2)"}">${n}</div>
        </div>`;}).join("")}
    </div>
    ${[["Music","Aurora Skies - playing","#8B5CF6","♫",""],
       ["Messages","Maya: design review at 5?","#60A5FA","✉","Reply"],
       ["Calendar","Design review starts in 5 minutes","#FBBF73","▦","Join"],
       ["Downloads","build-1042.img - done","#10B981","↓","status bar"],
       ["System","Battery healthy - 87%","#94A3B8","▣",""]]
      .map(([t, s2, c, ic, a]) => `
      <div class="tile" style="background:${c}22;display:flex;gap:12px;align-items:center;margin-bottom:10px">
        <div class="la-icon" style="width:36px;height:36px;background:${c}">${ic}</div>
        <div><b style="font-size:13px">${t}</b><div class="muted">${s2}</div></div>
        <div class="grow"></div>
        ${a ? `<button class="chip">${a}</button>` : ""}
      </div>`).join("")}
    <div class="row" style="margin:14px 4px">
      <div><b>Focus</b><div class="muted">Until 6:00 PM</div></div>
      <div class="grow"></div>
      <div style="width:48px;height:27px;border-radius:99px;background:#10B981;position:relative">
        <div style="width:21px;height:21px;border-radius:50%;background:#fff;position:absolute;top:3px;right:3px"></div></div>
    </div>
    <div class="row" style="gap:10px">
      <div class="pane grow"><div class="muted">Weather</div>
        <b style="font-size:18px">18°</b> <span class="muted">Partly cloudy</span></div>
      <div class="pane grow"><div class="muted">CPU</div>
        <b style="font-size:18px;color:#10B981">18%</b> <span class="muted">CPU</span></div>
    </div>
    <div class="row" style="gap:8px;margin-top:12px">
      <button class="btn ghost grow">Screenshot</button>
      <button class="btn ghost grow">Lock</button>
      <button class="btn ghost grow" id="na-set">Settings</button>
    </div>`;
  N.classList.remove("hidden");
  $("#na-clear").onclick = () => { N.classList.add("hidden"); toast("Notifications cleared"); };
  $("#na-set").onclick = () => { N.classList.add("hidden"); openApp("settings"); };
  $$(".tile .chip", N).forEach(b => b.onclick = () => toast("Action: " + b.textContent));
}

/* ---------------- toggles / theming ---------------- */
function openApp(id) {
  createWindow({ id, ...APPS[id], x: 240 + Math.random() * 140,
                 y: 110 + Math.random() * 70, w: 880, h: 560 });
}
function toggleGame() {
  state.game = !state.game;
  const H = $("#gamehud");
  if (!state.game) { H.classList.add("hidden"); return; }
  H.innerHTML = `
    <div class="row"><b>🎮 Game Mode</b><div class="grow"></div>
      <span class="chip active" style="padding:3px 10px">144 FPS</span></div>
    <div class="row" style="margin-top:10px" class="muted">
      <span class="muted">CPU 62°C</span><div class="grow"></div>
      <span class="muted">GPU 71°C</span></div>
    <div class="muted" style="margin-top:8px">8.2 ms frame time · Turbo</div>
    <button class="btn" style="width:100%;margin-top:12px" id="gh-cap">Capture</button>`;
  H.classList.remove("hidden");
  $("#gh-cap").onclick = () => toast("Capture saved · RAM only");
}
function toggleTablet() {
  state.tablet = !state.tablet;
  document.body.classList.toggle("tablet", state.tablet);
  $("#widgets").style.display = state.tablet ? "none" : "flex";
  toast(state.tablet ? "Tablet mode — touch layout" : "Desktop mode");
}
function setTheme(mode) {
  state.theme = mode;
  document.body.classList.toggle("light", mode === "light");
  toast(mode === "light" ? "Light mode" : "Dark mode");
}
function setAccent(c, scope) {
  state.accent = c;
  document.documentElement.style.setProperty("--accent", c);
  if (scope) $$(".acc", scope).forEach(a =>
    a.style.borderColor = a.dataset.c === c ? "#fff" : "transparent");
  toast("Accent updated");
}

/* ---------------- capsule ---------------- */
(function capWave() {
  const c = $("#cap-wave"), g = c.getContext("2d");
  let ph = 0;
  (function wv() {
    g.clearRect(0, 0, 110, 22);
    const cols = ["#22D3EE", "#8B5CF6", "#F472B6"];
    for (let x = 0; x < 110; x += 3) {
      const h = 3 + 8 * Math.abs(Math.sin(x / 12 + ph * 1.3)) * (0.5 + 0.5 * Math.sin(x / 7 - ph));
      g.fillStyle = cols[Math.floor(x / 38) % 3];
      g.fillRect(x, 11 - h, 1.8, h * 2);
    }
    if (state.musicOn) ph += .08;
    requestAnimationFrame(wv);
  })();
})();

/* ---------------- wiring ---------------- */
$("#btn-launcher").onclick = openLauncher;
$("#tb-clock").onclick = () => {
  const C = $("#control");
  if (!C.classList.contains("hidden") && C.dataset.mode === "notif") {
    C.classList.add("hidden"); return;
  }
  C.dataset.mode = "notif";
  openNotif();
};
$("#btn-search").onclick = openLauncher;
$("#btn-control").onclick = () => {
  const C = $("#control");
  C.classList.contains("hidden") ? openControl() : C.classList.add("hidden");
};
$("#btn-focus").onclick = () => {
  state.focus = !state.focus;
  $("#btn-focus").classList.toggle("active", state.focus);
  toast(state.focus ? "Focus on" : "Focus off");
};
$("#music-capsule").onclick = () => openApp("music");
$("#cap-play").onclick = e => {
  e.stopPropagation();
  state.musicOn = !state.musicOn;
  e.target.textContent = state.musicOn ? "▶" : "❚❚";
};
$$(".dock-app").forEach(b => b.onclick = () => openApp(b.dataset.app));

document.addEventListener("keydown", e => {
  WP.poke();
  if (e.key === "Escape")
    $$(".overlay").forEach(o => o.classList.add("hidden"));
  if (e.ctrlKey && e.key.toLowerCase() === "k") {
    e.preventDefault();
    $("#cmdk").classList.contains("hidden") ? openCmdk()
      : $("#cmdk").classList.add("hidden");
  }
  if (e.ctrlKey && e.key === " ") { e.preventDefault(); openLauncher(); }
  if (e.key === "F4") { e.preventDefault(); openTaskView(); }
  if (e.key === "Enter" && !$("#lock").classList.contains("hidden")) unlock();
});
document.addEventListener("pointerdown", () => WP.poke());

/* zero-load: wallpaper motion stops after 30 s of inactivity */
let idleTimer = setTimeout(function rest() {
  WP.rest();
  idleTimer = setTimeout(rest, 30000);
}, 30000);
document.addEventListener("pointerdown", () => {
  WP.poke();
  clearTimeout(idleTimer);
  idleTimer = setTimeout(() => WP.rest(), 30000);
});

/* ---------------- boot → lock → desktop ---------------- */
function unlock() {
  $("#lock").classList.add("hidden");
  $("#shell").classList.remove("hidden");
  toast("Welcome back, Alex · ZEROOS ready");
}
function boot() {
  setTimeout(() => {
    $("#boot").classList.add("hidden");
    $("#lock").classList.remove("hidden");
    const unlockOnce = () => { unlock(); document.removeEventListener("pointerdown", unlockOnce); };
    document.addEventListener("pointerdown", unlockOnce);
  }, 1250);
}
$("#lock").addEventListener("click", unlock);
boot();

/* open the flagship windows like the hero design */
setTimeout(() => {
  openApp("music");
  openApp("files");
}, 1600);
