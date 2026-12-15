#!/usr/bin/env python3
"""Build a custom Hogwarts House Cup WebXDC mini-app (.xdc) for Deltagram screenshots."""
from __future__ import annotations

import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
DEFAULT_ICON = HERE / "assets" / "media" / "webxdc_icon.png"
DEFAULT_OUT = HERE / "assets" / "media" / "hogwarts_house_cup.xdc"

INDEX_HTML = """<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="utf-8" />
  <meta name="viewport" content="width=device-width, initial-scale=1.0" />
  <title>Hogwarts House Cup</title>
  <script src="webxdc.js"></script>
  <style>
    :root {
      --bg: #17212b;
      --card: #232e3c;
      --card-border: rgba(255, 255, 255, 0.08);
      --text: #f5f7fa;
      --muted: #8b9bb4;
      --accent: #5288c1;
    }
    * { box-sizing: border-box; margin: 0; padding: 0; }
    body {
      font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
      background: var(--bg);
      color: var(--text);
      padding: 20px;
      min-height: 100vh;
    }
    .header {
      display: flex;
      align-items: center;
      justify-content: space-between;
      margin-bottom: 18px;
    }
    .title-group h1 {
      font-size: 20px;
      font-weight: 700;
      letter-spacing: -0.01em;
    }
    .title-group p {
      font-size: 13px;
      color: var(--muted);
      margin-top: 2px;
    }
    .badge {
      background: rgba(82, 136, 193, 0.2);
      color: #6ab2f2;
      font-size: 12px;
      font-weight: 600;
      padding: 6px 10px;
      border-radius: 999px;
    }
    .houses {
      display: grid;
      gap: 12px;
      margin-bottom: 18px;
    }
    .house {
      background: var(--card);
      border: 1px solid var(--card-border);
      border-radius: 14px;
      padding: 13px 15px;
    }
    .house-top {
      display: flex;
      align-items: center;
      justify-content: space-between;
      margin-bottom: 8px;
    }
    .house-name {
      display: flex;
      align-items: center;
      gap: 9px;
      font-weight: 600;
      font-size: 15px;
    }
    .dot {
      width: 11px;
      height: 11px;
      border-radius: 50%;
      display: inline-block;
    }
    .house-right {
      display: flex;
      align-items: center;
      gap: 10px;
    }
    .pts {
      font-weight: 700;
      font-size: 15px;
      font-variant-numeric: tabular-nums;
    }
    button.award {
      border: none;
      border-radius: 9px;
      padding: 5px 10px;
      font-size: 12px;
      font-weight: 600;
      cursor: pointer;
      color: #fff;
      background: #3d7ec2;
    }
    button.award:hover { background: #4c8fd6; }
    .bar-bg {
      height: 8px;
      border-radius: 999px;
      background: rgba(255, 255, 255, 0.08);
      overflow: hidden;
    }
    .bar-fill {
      height: 100%;
      border-radius: 999px;
      transition: width 0.3s ease;
    }
    .log-card {
      background: var(--card);
      border: 1px solid var(--card-border);
      border-radius: 14px;
      padding: 13px 15px;
    }
    .log-card h2 {
      font-size: 13px;
      text-transform: uppercase;
      letter-spacing: 0.06em;
      color: var(--muted);
      margin-bottom: 10px;
    }
    .log-item {
      display: flex;
      justify-content: space-between;
      font-size: 13px;
      padding: 6px 0;
      border-top: 1px solid rgba(255, 255, 255, 0.05);
    }
    .log-item:first-of-type { border-top: none; }
    .log-reason { color: #dbe6f5; }
    .log-delta { color: #67d99a; font-weight: 600; white-space: nowrap; margin-left: 12px; }
  </style>
</head>
<body>
  <div class="header">
    <div class="title-group">
      <h1>Hogwarts House Cup</h1>
      <p>Live WebXDC Scoreboard &middot; Synced via Chatmail</p>
    </div>
    <div class="badge" id="playerBadge">Harry Potter</div>
  </div>

  <div class="houses" id="houses"></div>

  <div class="log-card">
    <h2>Recent Point Awards</h2>
    <div id="log"></div>
  </div>

  <script>
    const HOUSE_META = [
      { id: "gryffindor", name: "Gryffindor", color: "#e63946", base: 430 },
      { id: "ravenclaw",  name: "Ravenclaw",  color: "#3b82f6", base: 426 },
      { id: "slytherin",  name: "Slytherin",  color: "#22c55e", base: 412 },
      { id: "hufflepuff", name: "Hufflepuff", color: "#eab308", base: 352 }
    ];

    const state = {
      scores: { gryffindor: 430, ravenclaw: 426, slytherin: 412, hufflepuff: 352 },
      log: [
        { who: "Albus Dumbledore", house: "Gryffindor", delta: 50, reason: "Cool logic in the face of fire" },
        { who: "Albus Dumbledore", house: "Gryffindor", delta: 60, reason: "Pure nerve and outstanding courage" },
        { who: "Hermione Granger", house: "Ravenclaw", delta: 10, reason: "Flawless Wingardium Leviosa" }
      ]
    };
    state.scores.gryffindor = 480;

    function render() {
      const maxScore = Math.max(...Object.values(state.scores), 500);
      const container = document.getElementById("houses");
      container.innerHTML = "";
      HOUSE_META
        .slice()
        .sort((a, b) => state.scores[b.id] - state.scores[a.id])
        .forEach((h) => {
          const pts = state.scores[h.id];
          const pct = Math.min(100, Math.round((pts / maxScore) * 100));
          const el = document.createElement("div");
          el.className = "house";
          el.innerHTML = `
            <div class="house-top">
              <div class="house-name">
                <span class="dot" style="background:${h.color}"></span>
                <span>${h.name}</span>
              </div>
              <div class="house-right">
                <span class="pts">${pts} pts</span>
                <button class="award" data-house="${h.id}">+10</button>
              </div>
            </div>
            <div class="bar-bg">
              <div class="bar-fill" style="width:${pct}%;background:${h.color}"></div>
            </div>
          `;
          el.querySelector("button").addEventListener("click", () => award(h.id, 10));
          container.appendChild(el);
        });

      const logEl = document.getElementById("log");
      logEl.innerHTML = state.log.slice(0, 5).map((item) => `
        <div class="log-item">
          <span class="log-reason"><strong>${item.who}</strong> &mdash; ${item.reason}</span>
          <span class="log-delta">+${item.delta} ${item.house}</span>
        </div>
      `).join("");
    }

    function award(houseId, delta) {
      const meta = HOUSE_META.find((h) => h.id === houseId);
      const who = (window.webxdc && window.webxdc.selfName) || "Harry Potter";
      const nextScore = (state.scores[houseId] || 0) + delta;
      if (window.webxdc && window.webxdc.sendUpdate) {
        window.webxdc.sendUpdate({
          payload: { house: houseId, delta, who, reason: "Awarded via Deltagram" },
          summary: `${meta.name} leads — ${nextScore} pts`,
          info: `${who} awarded +${delta} points to ${meta.name}`
        }, `${who} awarded +${delta} to ${meta.name}`);
      } else {
        state.scores[houseId] = nextScore;
        state.log.unshift({ who, house: meta.name, delta, reason: "Awarded via Deltagram" });
        render();
      }
    }

    window.addEventListener("load", async () => {
      if (window.webxdc && window.webxdc.selfName) {
        document.getElementById("playerBadge").textContent = window.webxdc.selfName;
      }
      render();
      if (window.webxdc && window.webxdc.setUpdateListener) {
        await window.webxdc.setUpdateListener((update) => {
          const p = update.payload || {};
          if (p.house && typeof p.delta === "number") {
            state.scores[p.house] = (state.scores[p.house] || 0) + p.delta;
            const meta = HOUSE_META.find((h) => h.id === p.house);
            state.log.unshift({
              who: p.who || "Hogwarts",
              house: meta ? meta.name : p.house,
              delta: p.delta,
              reason: p.reason || "House points awarded"
            });
            render();
          }
        }, 0);
      }
    });
  </script>
</body>
</html>
"""


def build_hogwarts_xdc(out_path: Path = DEFAULT_OUT, icon_path: Path = DEFAULT_ICON) -> Path:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    manifest = 'name = "Hogwarts House Cup"\nsource_code_url = "https://deltagram.org"\n'
    with zipfile.ZipFile(out_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("manifest.toml", manifest)
        zf.writestr("icon.png", icon_path.read_bytes())
        zf.writestr("index.html", INDEX_HTML)
    return out_path


if __name__ == "__main__":
    p = build_hogwarts_xdc()
    print(f"Built WebXDC: {p}")
