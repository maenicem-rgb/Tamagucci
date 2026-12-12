/* Minimal ~55-line bridge: displays C-rendered 3D ASCII stream & syncs HUD */
(() => {
  const $ = (id) => document.getElementById(id);
  const screen = $("ascii-screen");
  const scene = $("scene");

  function setGauge(key, val) {
    const el = $("g-" + key);
    el.style.setProperty("--val", val.toFixed(1) + "%");
    el.classList.toggle("is-low", val < 25);
    $("v-" + key).textContent = Math.round(val) + "%";
  }

  function setCare(id, cd, max, blockTag) {
    const btn = $(id);
    const meta = btn.querySelector(".act-meta");
    if (cd > 0.05) {
      btn.disabled = true;
      btn.classList.add("is-cooldown");
      btn.classList.remove("is-full");
      btn.style.setProperty("--cd", Math.min(100, (cd / max) * 100).toFixed(1) + "%");
      meta.textContent = Math.ceil(cd) + "s";
    } else if (blockTag) {
      btn.disabled = true;
      btn.classList.remove("is-cooldown");
      btn.classList.add("is-full");
      btn.style.setProperty("--cd", "0%");
      meta.textContent = blockTag;
    } else {
      btn.disabled = false;
      btn.classList.remove("is-cooldown", "is-full");
      btn.style.setProperty("--cd", "0%");
      meta.textContent = "";
    }
  }

  const dialog = $("name-dialog");
  const nameInput = $("name-input");
  dialog.addEventListener("cancel", (e) => e.preventDefault());   // Échap ne ferme pas : le nom est obligatoire

  $("name-form").addEventListener("submit", (e) => {
    e.preventDefault();
    const name = nameInput.value.trim();
    if (!name) return;
    fetch("/api/action", { method: "POST", body: "action=name:" + encodeURIComponent(name) })
      .then((r) => r.json()).then(applyState).catch(() => {});
  });

  function applyState(s) {
    if (!s.named && !dialog.open) { nameInput.placeholder = s.name; dialog.showModal(); nameInput.focus(); }
    if (s.named && dialog.open) dialog.close();
    $("hud-name").textContent = s.name;
    document.title = "Tamagucci — Sanctuaire 3D de " + s.name;
    $("btn-pet").querySelector(".act-lbl").textContent = "Caresser " + s.name;
    scene.dataset.phase = s.phase;
    scene.dataset.weather = s.weather;
    $("hud-stage").textContent = s.stage === "adult" ? s.variant_name : s.stage_name;
    $("hud-mood").textContent = s.mood_name;
    $("hud-thought").textContent = s.thought;
    $("hud-style").textContent = s.style_points + " ★";
    $("btn-sleep").querySelector(".act-lbl").textContent = s.sleeping ? "Réveiller" : "Dormir";
    $("btn-sleep").disabled = !s.alive || s.stage === "egg";
    $("btn-sleep").classList.toggle("is-full", !s.alive || s.stage === "egg");
    $("meta-day").textContent = "Jour " + s.world_day;
    $("meta-time").textContent = s.clock + " — " + s.phase_name;
    $("meta-weather").textContent = s.weather_name;
    $("btn-x1").classList.toggle("is-active", s.time_scale === 1);
    $("btn-x5").classList.toggle("is-active", s.time_scale === 5);

    for (const p of ["dawn", "day", "dusk", "night"]) {
      $("ph-" + p).classList.toggle("is-active", s.phase === p);
    }

    setGauge("hunger", s.hunger);
    setGauge("energy", s.energy);
    setGauge("happiness", s.happiness);
    setGauge("health", s.health);

    const dead = !s.alive;
    const isEgg = s.stage === "egg";
    setCare("btn-feed", s.cd.feed, s.cd_max.feed, dead ? "—" : (!isEgg && s.hunger >= 99.5 ? "Repu" : ""));
    setCare("btn-play", s.cd.play, s.cd_max.play, dead ? "—" : (!isEgg && s.energy < 12 ? "Épuisé" : ""));
    setCare("btn-heal", s.cd.heal, s.cd_max.heal, dead ? "—" : (!s.sick && s.health >= 85 ? "Sain" : ""));
    setCare("btn-pet",  s.cd.pet,  s.cd_max.pet,  dead ? "—" : "");

    document.querySelectorAll("#hud-wardrobe .acc-btn").forEach((btn, i) => {
      const unlocked = Boolean(s.acc_unlocked & (1 << i));
      btn.disabled = !unlocked;
      btn.classList.toggle("is-locked", !unlocked);
      btn.classList.toggle("is-equipped", s.acc_equipped === i);
    });

    const list = $("hud-history");
    list.replaceChildren(...s.history.map((h) => {
      const li = document.createElement("li");
      li.innerHTML = "<time></time> <b></b> ";
      li.firstChild.textContent = h.t;
      li.querySelector("b").textContent = h.a;
      li.append(document.createTextNode(h.d));
      return li;
    }));
  }

  const stream = new EventSource("/api/stream");
  // Une seule image par rafraîchissement d'écran : si le navigateur prend du retard, il saute des images au lieu de les empiler.
  let pending = null;
  stream.addEventListener("f", (e) => {
    if (pending === null) requestAnimationFrame(() => { screen.innerHTML = pending; pending = null; });
    pending = e.data;
  });
  stream.addEventListener("s", (e) => { applyState(JSON.parse(e.data)); });

  document.addEventListener("click", (e) => {
    const btn = e.target.closest("[data-action]");
    if (!btn || btn.disabled) return;
    fetch("/api/action", { method: "POST", body: "action=" + btn.dataset.action })
      .then((r) => r.json()).then(applyState).catch(() => {});
  });
})();
