/* genesis-world observatory -- vanilla ES2017, no dependencies */
(() => {
  "use strict";

  const PRESET_DEFAULTS = {
    quantum_attraction: {
      energy_density: 1.0, frequency_diversity: 0.55,
      attraction_coupling: 0.75, thermal_gradient: 0.6,
    },
    pure_wave_emergent: {
      energy_density: 1.0, frequency_diversity: 0.55,
      attraction_coupling: 0.0, thermal_gradient: 0.6,
    },
    custom_seed: {
      energy_density: 1.0, frequency_diversity: 0.55,
      attraction_coupling: 0.35, thermal_gradient: 0.6,
    },
  };
  const PARAM_LABELS = {
    energy_density: ["energy density", 0.05, 3.0, 0.05],
    frequency_diversity: ["frequency diversity", 0, 1, 0.01],
    attraction_coupling: ["attraction coupling", 0, 1, 0.01],
    thermal_gradient: ["thermal gradient", 0, 1, 0.01],
  };
  const PRESET_SHORT = {
    quantum_attraction: "QTM",
    pure_wave_emergent: "WAVE",
    custom_seed: "CST",
  };
  const PRESET_CLASS = {
    quantum_attraction: "q",
    pure_wave_emergent: "p",
    custom_seed: "c",
  };

  const state = {
    worlds: [],
    activeId: null,
    world: null,
    senses: null,
    live: true,
    mapLayer: "terrain",
    sightLayer: "luminance",
    busy: false,
    preset: "quantum_attraction",
    newParams: { ...PRESET_DEFAULTS.quantum_attraction },
    chatSeen: 0,
  };

  const $ = (id) => document.getElementById(id);
  const el = (tag, cls, text) => {
    const n = document.createElement(tag);
    if (cls) n.className = cls;
    if (text !== undefined) n.textContent = text;
    return n;
  };
  const fmt = (v, d = 2) => (typeof v === "number" && isFinite(v) ? v.toFixed(d) : "—");
  const big = (v) => {
    if (!isFinite(v)) return "—";
    if (Math.abs(v) >= 1e6) return (v / 1e6).toFixed(2) + "M";
    if (Math.abs(v) >= 1e3) return (v / 1e3).toFixed(2) + "k";
    return v.toFixed(1);
  };

  async function api(path, opts) {
    const res = await fetch(path, opts);
    const text = await res.text();
    let data = {};
    try { data = text ? JSON.parse(text) : {}; } catch (e) { data = { raw: text }; }
    if (!res.ok) throw new Error(data.error || res.statusText);
    return data;
  }

  /* ------------------------------------------------------------- worlds */
  async function loadWorlds() {
    const data = await api("/api/worlds");
    state.worlds = data.worlds || [];
    if (!state.activeId || !state.worlds.some((w) => w.id === state.activeId)) {
      state.activeId = data.active || (state.worlds[0] && state.worlds[0].id) || null;
    }
    renderWorlds();
  }

  function renderWorlds() {
    const list = $("world-list");
    list.innerHTML = "";
    if (!state.worlds.length) {
      list.appendChild(el("div", "hint", "no worlds yet — hatch one"));
      return;
    }
    state.worlds.forEach((w) => {
      const card = el("div", "world-card" + (w.id === state.activeId ? " active" : ""));
      const top = el("div", "wc-top");
      top.appendChild(el("span", "wc-name", w.name));
      const del = el("span", "wc-del", "✕");
      del.title = "delete this world seed";
      del.onclick = (ev) => { ev.stopPropagation(); deleteWorld(w); };
      top.appendChild(del);
      card.appendChild(top);
      const meta = el("div", "wc-meta");
      const p = el("span", "wc-preset " + (PRESET_CLASS[w.preset] || ""), PRESET_SHORT[w.preset] || "?");
      meta.appendChild(p);
      meta.appendChild(el("span", null, "epoch " + big(w.epoch || 0)));
      card.appendChild(meta);
      if (w.inhabitant) card.appendChild(el("span", "wc-badge", "◈ " + (w.inhabitant.name || "seed")));
      card.onclick = () => selectWorld(w.id);
      list.appendChild(card);
    });
  }

  async function selectWorld(id) {
    if (state.activeId === id) return;
    state.activeId = id;
    state.world = null;
    state.senses = null;
    state.chatSeen = 0;
    renderWorlds();
    await api(`/api/worlds/${id}/activate`, { method: "POST" });
    refreshAll();
  }

  async function deleteWorld(w) {
    if (!confirm(`Delete world seed "${w.name}"? This cannot be undone.`)) return;
    await api(`/api/worlds/${w.id}`, { method: "DELETE" });
    if (state.activeId === w.id) state.activeId = null;
    await loadWorlds();
    refreshAll();
  }

  /* -------------------------------------------------------------- state */
  async function refreshState() {
    if (!state.activeId) return;
    try {
      const data = await api(`/api/worlds/${state.activeId}/state`);
      state.world = data;
      renderTelemetry();
      renderMap();
      renderCompanionMeta(data.inhabitant);
      $("epoch-pill").innerHTML = "epoch · <b>" + big(data.epoch) + "</b>";
      const drift = data.energy ? data.energy.drift : 0;
      const dp = $("drift-pill");
      dp.innerHTML = "ΔE · <b>" + (drift >= 0 ? "+" : "") + drift.toExponential(1) + "</b>";
      dp.style.color = Math.abs(drift) < 1e-9 ? "var(--accent)" : "var(--amber)";
    } catch (e) {
      console.warn("state", e);
    }
  }

  async function refreshSenses() {
    if (!state.activeId) return;
    try {
      const data = await api(`/api/worlds/${state.activeId}/senses?tick=${state.live ? 2 : 0}`);
      state.senses = data;
      renderSight();
      renderSpectrum();
      renderMeters();
      renderCompanionMeta(data.inhabitant);
      renderActionLog(data.actions || []);
      if (data.inhabitant) renderChat(data.inhabitant.chat || []);
      if (data.epoch !== undefined && state.world) {
        state.world.epoch = data.epoch;
        $("epoch-pill").innerHTML = "epoch · <b>" + big(data.epoch) + "</b>";
      }
    } catch (e) {
      console.warn("senses", e);
    }
  }

  async function refreshAll() {
    await loadWorlds();
    await refreshState();
    await refreshSenses();
  }

  /* ---------------------------------------------------------- telemetry */
  function renderTelemetry() {
    const w = state.world;
    if (!w) return;
    const box = $("telemetry");
    box.innerHTML = "";
    const e = w.energy || {};
    const t = w.terrain || {};
    const c = w.climate || {};
    const l = w.life || {};
    const drift = e.drift || 0;
    const items = [
      ["total energy", big(e.total), "in " + big(e.input) + " · out " + big(e.output)],
      ["conservation", drift === 0 ? "0" : (drift >= 0 ? "+" : "") + drift.toExponential(1),
        Math.abs(drift) < 1e-9 ? "closed budget" : "drift", Math.abs(drift) < 1e-9 ? "good" : "warn"],
      ["wave / thermal", big(e.wave) + " / " + big(e.thermal), "resonance vs heat"],
      ["crust / water", big(e.latent) + " / " + big(e.water), "solid vs liquid"],
      ["sea level", fmt(t.sea_level, 2), "land " + fmt((t.land_fraction || 0) * 100, 0) + "%"],
      ["relief σ", fmt(t.height_std, 2), "peak " + fmt(t.max_height, 1)],
      ["mean temp", fmt(c.mean_temp, 2), fmt(c.min_temp, 1) + " … " + fmt(c.max_temp, 1)],
      ["vapour", big(c.vapor_mass), "sun " + fmt(c.sun, 2)],
      ["population", String(l.population || 0), l.niches + " niches"],
      ["biomass", big(e.bio), "mean " + fmt(l.mean_energy, 2)],
      ["calls", big(l.calls || 0), "acoustic signals"],
      ["organisms", (w.organisms || []).length + "", "tracked bodies"],
    ];
    items.forEach(([label, value, sub, cls]) => {
      const d = el("div", "tm");
      d.appendChild(el("div", "tm-label", label));
      d.appendChild(el("div", "tm-value" + (cls ? " " + cls : ""), value));
      d.appendChild(el("div", "tm-sub", sub || ""));
      box.appendChild(d);
    });
    renderLegend();
  }

  function renderLegend() {
    const legend = $("map-legend");
    legend.innerHTML = "";
    const grad = state.mapLayer === "temp"
      ? ["#12305e", "#2f7fbf", "#7fc7a0", "#ffb454", "#ff5f6d"]
      : state.mapLayer === "water"
      ? ["#04070a", "#0d2b3a", "#15607a", "#35b6c8", "#9df0ff"]
      : state.mapLayer === "life"
      ? ["#05070a", "#123b2a", "#1f7a4d", "#4fd88a", "#c9ffe3"]
      : ["#061222", "#14608c", "#3c8f5e", "#8a7f52", "#eceee8"];
    grad.forEach((c) => {
      const s = el("span", "legend-swatch");
      s.style.background = c;
      legend.appendChild(s);
    });
  }

  /* ---------------------------------------------------------------- map */
  const OCEAN_RAMP = [[6, 18, 34], [12, 46, 78], [20, 84, 126], [40, 132, 172], [110, 196, 216]];
  const LAND_RAMP = [[196, 180, 132], [96, 138, 84], [50, 96, 62], [110, 106, 98], [236, 238, 232]];
  const TEMP_RAMP = [[18, 48, 94], [47, 127, 191], [127, 199, 160], [255, 180, 84], [255, 95, 109]];
  const WATER_RAMP = [[4, 7, 10], [13, 43, 58], [21, 96, 122], [53, 182, 200], [157, 240, 255]];
  const LIFE_RAMP = [[5, 7, 10], [18, 59, 42], [31, 122, 77], [79, 216, 138], [201, 255, 227]];

  function rampColor(ramp, t) {
    t = Math.max(0, Math.min(0.999, t));
    const x = t * (ramp.length - 1);
    const i = Math.floor(x);
    const f = x - i;
    const a = ramp[i], b = ramp[Math.min(ramp.length - 1, i + 1)];
    return [
      Math.round(a[0] + (b[0] - a[0]) * f),
      Math.round(a[1] + (b[1] - a[1]) * f),
      Math.round(a[2] + (b[2] - a[2]) * f),
    ];
  }

  function renderMap() {
    const w = state.world;
    const canvas = $("map-canvas");
    if (!w || !w.map) return;
    const m = w.map;
    const W = m.w, H = m.h;
    canvas.width = W;
    canvas.height = H;
    const ctx = canvas.getContext("2d");
    const img = ctx.createImageData(W, H);
    const heights = m.height, temps = m.temp, waters = m.water;
    let lo = Infinity, hi = -Infinity, tlo = Infinity, thi = -Infinity;
    for (let i = 0; i < heights.length; i++) {
      if (heights[i] < lo) lo = heights[i];
      if (heights[i] > hi) hi = heights[i];
      if (temps[i] < tlo) tlo = temps[i];
      if (temps[i] > thi) thi = temps[i];
    }
    const sea = (w.terrain && w.terrain.sea_level) || lo;
    const organisms = w.organisms || [];
    const occ = new Map();
    organisms.forEach(([x, y]) => {
      const key = Math.floor((x * W) / 64) + "," + Math.floor((y * H) / 48);
      occ.set(key, (occ.get(key) || 0) + 1);
    });

    for (let y = 0; y < H; y++) {
      for (let x = 0; x < W; x++) {
        const i = y * W + x;
        let col;
        if (state.mapLayer === "temp") {
          col = rampColor(TEMP_RAMP, (temps[i] - tlo) / (thi - tlo + 1e-9));
        } else if (state.mapLayer === "water") {
          col = rampColor(WATER_RAMP, Math.min(1, waters[i] / 1.2));
        } else if (state.mapLayer === "life") {
          const n = occ.get(x + "," + y) || 0;
          col = rampColor(LIFE_RAMP, Math.min(1, n / 6 + (waters[i] > 0.4 ? 0.12 : 0)));
        } else {
          if (heights[i] < sea) {
            const d = Math.min(1, (sea - heights[i]) / (sea - lo + 1e-9));
            col = rampColor(OCEAN_RAMP, d);
          } else {
            const h = (heights[i] - sea) / (hi - sea + 1e-9);
            col = rampColor(LAND_RAMP, h);
          }
          const n = occ.get(x + "," + y) || 0;
          if (n) col = [34, 226, 198];
        }
        const k = i * 4;
        img.data[k] = col[0];
        img.data[k + 1] = col[1];
        img.data[k + 2] = col[2];
        img.data[k + 3] = 255;
      }
    }
    ctx.putImageData(img, 0, 0);

    // avatar marker with heading
    const av = w.avatar;
    if (av) {
      const ax = (av.x * W) / 64, ay = (av.y * H) / 48;
      ctx.strokeStyle = "#35e0c8";
      ctx.lineWidth = 0.6;
      ctx.beginPath();
      ctx.moveTo(ax, ay);
      ctx.lineTo(ax + Math.cos(av.heading) * 2.4, ay + Math.sin(av.heading) * 2.4);
      ctx.stroke();
      ctx.fillStyle = "#ffffff";
      ctx.fillRect(ax - 0.5, ay - 0.5, 1.2, 1.2);
    }
  }

  /* ------------------------------------------------------------- senses */
  const SIGHT_RAMPS = {
    luminance: (v) => [
      Math.round(10 + v * 245), Math.round(16 + v * 232), Math.round(26 + v * 200),
    ],
    depth: (v) => [Math.round(20 + v * 40), Math.round(60 + v * 170), Math.round(120 + v * 135)],
    edges: (v) => [Math.round(v * 255), Math.round(v * 120), Math.round(v * 40)],
    motion: (v) => [Math.round(v * 80), Math.round(v * 230), Math.round(v * 200)],
  };

  function renderSight() {
    const s = state.senses && state.senses.senses;
    const canvas = $("sight-canvas");
    if (!s || !s.sight) return;
    const sight = s.sight;
    const W = sight.w, H = sight.h;
    canvas.width = W;
    canvas.height = H;
    const ctx = canvas.getContext("2d");
    const img = ctx.createImageData(W, H);
    const arr = sight[state.sightLayer] || sight.luminance;
    const f = SIGHT_RAMPS[state.sightLayer] || SIGHT_RAMPS.luminance;
    for (let i = 0; i < W * H; i++) {
      const c = f(arr[i] || 0);
      img.data[i * 4] = c[0];
      img.data[i * 4 + 1] = c[1];
      img.data[i * 4 + 2] = c[2];
      img.data[i * 4 + 3] = 255;
    }
    ctx.putImageData(img, 0, 0);
    $("viewport-meta").textContent = `${W} × ${H} · ${state.sightLayer} · fov 106°`;
  }

  function renderSpectrum() {
    const s = state.senses && state.senses.senses;
    const box = $("spectrum");
    if (!s || !s.hearing) return;
    const bands = s.hearing.bands || [];
    if (box.childElementCount !== bands.length) {
      box.innerHTML = "";
      bands.forEach(() => box.appendChild(el("div", "band")));
    }
    bands.forEach((v, i) => {
      const b = box.children[i];
      b.style.height = Math.max(1, v * 100) + "%";
      b.className = "band" + (v > 0.6 ? " hot" : "");
      b.title = `band ${i} · ${v.toFixed(3)}`;
    });
    $("cadence").textContent = "cadence " + fmt(s.hearing.cadence, 2);
  }

  function renderMeters() {
    const s = state.senses && state.senses.senses;
    const box = $("meters");
    if (!s || !s.touch) return;
    const t = s.touch;
    const p = s.proprioception || {};
    const items = [
      ["resistance", t.resistance, 1.5, "cool"],
      ["roughness", t.roughness, 1.0, ""],
      ["warmth", t.thermal_warmth, 1.0, "warm"],
      ["effort", t.effort_load, 1.0, ""],
      ["energy", p.body_energy, 4.0, "cool"],
      ["water", p.water_depth, 3.0, "cool"],
    ];
    if (box.childElementCount !== items.length) {
      box.innerHTML = "";
      items.forEach(() => {
        const d = el("div", "meter");
        d.appendChild(el("div", "meter-label"));
        const track = el("div", "meter-track");
        track.appendChild(el("div", "meter-fill"));
        d.appendChild(track);
        box.appendChild(d);
      });
    }
    items.forEach(([label, value, max, cls], i) => {
      const d = box.children[i];
      const v = Math.max(0, Math.min(1, (value || 0) / max));
      d.querySelector(".meter-label").innerHTML =
        `<span>${label}</span><b>${fmt(value, 2)}</b>`;
      const fill = d.querySelector(".meter-fill");
      fill.style.width = (v * 100).toFixed(1) + "%";
      fill.className = "meter-fill" + (cls ? " " + cls : "");
    });
  }

  /* ----------------------------------------------------------- companion */
  function renderCompanionMeta(inh) {
    $("comp-seed").textContent = inh ? inh.seed_name || inh.seed_id : "—";
    $("comp-mode").textContent = inh ? inh.mode : "—";
    $("comp-frames").textContent = inh ? inh.frames_sent : "0";
    $("comp-actions").textContent = inh ? inh.actions_applied : "0";
    $("companion-state").textContent = inh
      ? `${inh.seed_name || "seed"} inhabiting · ${inh.mode} · tick ${inh.tick}`
      : "no seed inhabiting this world";
    $("eject-btn").disabled = !inh;
    $("chat-text").disabled = !inh;
  }

  function renderChat(lines) {
    const box = $("chat");
    box.innerHTML = "";
    lines.forEach((l) => {
      const d = el("div", "chat-line " + (l.who || "system"));
      d.appendChild(el("span", "who", l.who || "sys"));
      d.appendChild(el("span", "txt", l.text));
      box.appendChild(d);
    });
    box.scrollTop = box.scrollHeight;
  }

  function renderActionLog(actions) {
    const box = $("actionlog");
    box.innerHTML = "";
    actions.slice().reverse().forEach((a) => {
      const d = el("div", "act-line");
      d.appendChild(el("span", "tick", "#" + a.tick));
      d.appendChild(el("span", "choice", a.choice));
      d.appendChild(el("span", a.ok ? "ok" : "no", a.ok ? "✓" : "✕"));
      d.appendChild(el("span", null, a.result || ""));
      box.appendChild(d);
    });
  }

  /* --------------------------------------------------------------- evolve */
  async function evolve(epochs) {
    if (!state.activeId || state.busy) return;
    state.busy = true;
    const btn = $("evolve-btn");
    btn.disabled = true;
    $("evolve-hint").textContent = `evolving ${epochs} epochs…`;
    const bar = $("evolve-bar");
    bar.style.width = "10%";
    const timer = setInterval(() => {
      const cur = parseFloat(bar.style.width) || 10;
      bar.style.width = Math.min(92, cur + 4) + "%";
    }, 220);
    try {
      const out = await api(`/api/worlds/${state.activeId}/evolve`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ epochs }),
      });
      $("evolve-hint").textContent = `epoch ${big(out.epoch)} · population ${out.population} · ΔE ${Number(out.drift).toExponential(1)}`;
      bar.style.width = "100%";
      await refreshAll();
    } catch (e) {
      $("evolve-hint").textContent = "evolution failed: " + e.message;
      bar.style.width = "0";
    } finally {
      clearInterval(timer);
      setTimeout(() => { bar.style.width = "0"; }, 900);
      state.busy = false;
      btn.disabled = false;
    }
  }

  /* --------------------------------------------------------------- import */
  async function importSeed(file) {
    if (!state.activeId) { alert("Select a world seed first."); return; }
    $("import-hint").textContent = `importing ${file.name}…`;
    try {
      const buf = await file.arrayBuffer();
      const out = await api(`/api/worlds/${state.activeId}/import-seed`, {
        method: "POST",
        headers: { "Content-Type": "application/zip" },
        body: buf,
      });
      $("import-hint").textContent =
        `${out.seed.name} embodied · ${out.inhabitant ? out.inhabitant.mode : "?"} · read ${out.seed.read_files.join(", ")}`;
      await refreshAll();
    } catch (e) {
      $("import-hint").textContent = "import failed: " + e.message;
    }
  }

  /* ---------------------------------------------------------------- modal */
  function openModal() {
    $("modal").hidden = false;
    renderSliders();
  }
  function closeModal() { $("modal").hidden = true; }

  function renderSliders() {
    const box = $("sliders");
    box.innerHTML = "";
    Object.entries(PARAM_LABELS).forEach(([key, [label, lo, hi, step]]) => {
      const wrap = el("div", "slider");
      const locked = state.preset === "pure_wave_emergent" && key === "attraction_coupling";
      if (locked) wrap.classList.add("locked");
      const top = el("div", "slider-top");
      top.appendChild(el("span", null, label));
      const val = el("b", null, fmt(state.newParams[key], 2));
      top.appendChild(val);
      wrap.appendChild(top);
      const input = document.createElement("input");
      input.type = "range";
      input.min = lo; input.max = hi; input.step = step;
      input.value = state.newParams[key];
      input.disabled = locked;
      input.oninput = () => {
        state.newParams[key] = parseFloat(input.value);
        val.textContent = fmt(state.newParams[key], 2);
      };
      wrap.appendChild(input);
      box.appendChild(wrap);
    });
  }

  function setPreset(preset) {
    state.preset = preset;
    state.newParams = { ...PRESET_DEFAULTS[preset] };
    document.querySelectorAll(".preset").forEach((b) => {
      b.classList.toggle("selected", b.dataset.preset === preset);
    });
    $("hatch-hint").textContent =
      preset === "pure_wave_emergent"
        ? "attraction is pinned to 0.0: structure can only come from local resonance"
        : preset === "quantum_attraction"
        ? "long-range phase attraction condenses energy into dense cores"
        : "tune the primordial field yourself";
    renderSliders();
  }

  async function hatch() {
    const name = $("new-name").value.trim();
    const seedRaw = $("new-seed").value.trim();
    const body = {
      preset: state.preset,
      params: state.newParams,
    };
    if (name) body.name = name;
    if (seedRaw) body.seed = parseInt(seedRaw, 10);
    $("hatch-btn").disabled = true;
    try {
      const out = await api("/api/worlds", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify(body),
      });
      state.activeId = out.world.id;
      closeModal();
      await refreshAll();
    } catch (e) {
      $("hatch-hint").textContent = "hatch failed: " + e.message;
    } finally {
      $("hatch-btn").disabled = false;
    }
  }

  /* ----------------------------------------------------------------- wire */
  function wire() {
    $("new-world-btn").onclick = openModal;
    $("modal-close").onclick = closeModal;
    $("modal").onclick = (ev) => { if (ev.target === $("modal")) closeModal(); };
    $("hatch-btn").onclick = hatch;
    document.querySelectorAll(".preset").forEach((b) => {
      b.onclick = () => setPreset(b.dataset.preset);
    });

    $("evolve-btn").onclick = () => evolve(parseInt($("epoch-input").value, 10) || 0);
    document.querySelectorAll("[data-epochs]").forEach((b) => {
      b.onclick = () => evolve(parseInt(b.dataset.epochs, 10));
    });

    $("seed-file").onchange = (ev) => {
      const f = ev.target.files && ev.target.files[0];
      if (f) importSeed(f);
      ev.target.value = "";
    };
    const drop = $("seed-drop");
    ["dragover", "dragenter"].forEach((ev) =>
      drop.addEventListener(ev, (e) => { e.preventDefault(); drop.style.borderColor = "var(--accent)"; }));
    ["dragleave", "drop"].forEach((ev) =>
      drop.addEventListener(ev, (e) => { e.preventDefault(); drop.style.borderColor = ""; }));
    drop.addEventListener("drop", (e) => {
      const f = e.dataTransfer.files && e.dataTransfer.files[0];
      if (f) importSeed(f);
    });

    $("eject-btn").onclick = async () => {
      if (!state.activeId) return;
      await api(`/api/worlds/${state.activeId}/eject`, { method: "POST" });
      refreshAll();
    };

    $("chat-form").onsubmit = async (ev) => {
      ev.preventDefault();
      const input = $("chat-text");
      const text = input.value.trim();
      if (!text || !state.activeId) return;
      input.value = "";
      try {
        await api(`/api/worlds/${state.activeId}/companion/message`, {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify({ text }),
        });
        await refreshSenses();
      } catch (e) {
        console.warn(e);
      }
    };

    $("map-tabs").onclick = (ev) => {
      const b = ev.target.closest(".tab");
      if (!b) return;
      state.mapLayer = b.dataset.layer;
      document.querySelectorAll("#map-tabs .tab").forEach((t) => t.classList.toggle("active", t === b));
      renderMap();
      renderLegend();
    };
    $("sight-tabs").onclick = (ev) => {
      const b = ev.target.closest(".tab");
      if (!b) return;
      state.sightLayer = b.dataset.layer;
      document.querySelectorAll("#sight-tabs .tab").forEach((t) => t.classList.toggle("active", t === b));
      renderSight();
    };
    $("live-pill").onclick = () => {
      state.live = !state.live;
      $("live-pill").classList.toggle("on", state.live);
      $("live-pill").textContent = "live · " + (state.live ? "on" : "off");
    };
  }

  async function boot() {
    wire();
    $("live-pill").classList.add("on");
    $("live-pill").textContent = "live · on";
    setPreset("quantum_attraction");
    try {
      const h = await api("/api/health");
      $("engine-pill").innerHTML = "engine · <b>" + (h.engine && h.engine.exists ? "ready" : "missing") + "</b>";
    } catch (e) {
      $("engine-pill").textContent = "engine · offline";
    }
    await refreshAll();
    setInterval(() => { if (state.live) refreshSenses(); }, 900);
    setInterval(refreshState, 2200);
    setInterval(loadWorlds, 5000);
  }

  document.addEventListener("DOMContentLoaded", boot);
})();
