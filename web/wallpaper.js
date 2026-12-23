/* ZEROOS animated wallpapers — canvas ports of the paint.c procedural
 * styles. Same zero-load contract: pure math, no image assets, motion
 * stops completely when idle (state.idle) or the tab is hidden. */
"use strict";

const WP = (() => {
  const cv = document.getElementById("wallpaper");
  const ctx = cv.getContext("2d");
  let W = 0, H = 0, t0 = performance.now();
  let style = 0;            // 0 aurora 1 waves 2 grid 3 mesh 4 stars
  let motion = true;        // user toggle (control center)
  let idle = false;         // auto zero-load after inactivity
  const stars = [];
  let seed = 7;

  function rnd() { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed / 0x7fffffff; }

  function resize() {
    W = cv.width = innerWidth; H = cv.height = innerHeight;
  }
  addEventListener("resize", resize);
  resize();

  function base(g) {
    const bg = g.createLinearGradient(0, 0, W * .7, H);
    bg.addColorStop(0, "#0B1020"); bg.addColorStop(1, "#1B2545");
    g.fillStyle = bg; g.fillRect(0, 0, W, H);
  }
  function blob(g, x, y, r, color, a) {
    const rg = g.createRadialGradient(x, y, 0, x, y, r);
    rg.addColorStop(0, color + Math.round(a * 255).toString(16).padStart(2, "0"));
    rg.addColorStop(1, color + "00");
    g.fillStyle = rg; g.fillRect(x - r, y - r, r * 2, r * 2);
  }

  function aurora(g, p) {
    base(g);
    blob(g, W * .72 + Math.sin(p) * W * .1, H * .22 + Math.cos(p) * H * .1, W * .42, "#60A5FA", .55);
    blob(g, W * .18 + Math.sin(p + 2.1) * W * .12, H * .72 + Math.cos(p + 2.1) * H * .1, W * .42, "#8B5CF6", .55);
    blob(g, W * .5 + Math.sin(p + 4.2) * W * .1, H * .5 + Math.cos(p + 4.2) * H * .12, W * .3, "#EF4444", .38);
    blob(g, W * .85, H * .88, W * .3, "#10B981", .3);
  }
  function waves(g, p) {
    base(g);
    const cols = ["#60A5FA", "#8B5CF6", "#EF4444", "#10B981", "#3B82F6", "#60A5FA"];
    for (let i = 0; i < 6; i++) {
      g.beginPath();
      const baseY = H * (i + 1) / 7, amp = H / 12 + i * 6;
      for (let x = 0; x <= W; x += 8) {
        const y = baseY + Math.sin(x / 130 + p * 1.4 + i * 1.1) * amp;
        x === 0 ? g.moveTo(x, y) : g.lineTo(x, y);
      }
      g.strokeStyle = cols[i]; g.globalAlpha = i < 3 ? .85 : .55;
      g.lineWidth = i < 3 ? 3 : 2; g.stroke();
    }
    g.globalAlpha = 1;
  }
  function grid(g, p) {
    base(g);
    for (let y = 14; y < H; y += 26) for (let x = 14; x < W; x += 26) {
      const w = Math.sin((x + y) / 90 + p * 1.6);
      const a = .12 + (w + 1) * .16;
      g.fillStyle = (w > .55 ? "#60A5FA" : w < -.55 ? "#8B5CF6" : "#FFFFFF");
      g.globalAlpha = a;
      g.beginPath(); g.arc(x, y, w > .8 ? 3.2 : 2.2, 0, 7); g.fill();
    }
    g.globalAlpha = 1;
  }
  function mesh(g, p) {
    base(g);
    blob(g, W * .5 + Math.sin(p) * W * .16, H * .28, W * .38, "#60A5FA", .5);
    blob(g, W * .3 + Math.cos(p * .8) * W * .12, H * .62, W * .38, "#8B5CF6", .5);
    blob(g, W * .72 + Math.sin(p * .6) * W * .12, H * .7, W * .3, "#FBBF73", .38);
    blob(g, W * .55 + Math.cos(p * .5) * W * .14, H * .45, W * .28, "#10B981", .38);
  }
  function starsf(g, p) {
    base(g);
    if (stars.length === 0) {
      seed = 7;
      for (let i = 0; i < 140; i++) stars.push([rnd(), rnd(), rnd(), rnd()]);
    }
    for (const [sx, sy, sr, st] of stars) {
      const x = sx * W, y = (sy * H + p * 18) % H;
      const tw = .35 + .65 * (0.5 + 0.5 * Math.sin(p * 2 + st * 12));
      g.globalAlpha = tw * .9;
      g.fillStyle = sr > .75 ? "#60A5FA" : "#FFFFFF";
      g.beginPath(); g.arc(x, y, sr > .88 ? 2.4 : 1.3, 0, 7); g.fill();
    }
    g.globalAlpha = 1;
    blob(g, W * .2, H * .25, W * .35, "#8B5CF6", .3);
    blob(g, W * .8, H * .75, W * .35, "#60A5FA", .28);
  }

  const styles = [aurora, waves, grid, mesh, starsf];

  function frame(now) {
    /* zero-load: paint only when motion is on and not idle/hidden */
    if (motion && !idle && !document.hidden) {
      const p = (now - t0) / 32000 * Math.PI * 2; /* 32 s cycle */
      styles[style](ctx, p);
    }
    requestAnimationFrame(frame);
  }
  requestAnimationFrame(frame);

  return {
    setStyle(i) { style = i % styles.length; t0 = performance.now(); },
    getStyle() { return style; },
    setMotion(on) { motion = on; },
    poke() { idle = false; },          /* interaction: motion resumes */
    rest() { idle = true; },           /* 30 s idle: motion stops */
    styles: ["Aurora Drift", "Wave Lines", "Geo Grid", "Mesh Drift", "Starfield"]
  };
})();
