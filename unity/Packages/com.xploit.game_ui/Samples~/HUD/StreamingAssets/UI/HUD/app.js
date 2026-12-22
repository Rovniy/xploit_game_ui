// The page side of the HUD. It knows nothing about the game beyond the names of the
// values and messages below and of one texture, unity:minimap.
const hud = document.querySelector(".hud");
const healthFill = document.getElementById("health-fill");
const healthValue = document.getElementById("health-value");
const ammoFill = document.getElementById("ammo-fill");
const ammoValue = document.getElementById("ammo-value");
const toast = document.getElementById("toast");
const minimap = document.getElementById("minimap");
const player = document.getElementById("player");

function setBar(fill, value, label, max) {
  const clamped = Math.max(0, Math.min(max, value));
  fill.style.width = (clamped / max) * 100 + "%";
  label.textContent = String(clamped);
}

// What the page shows all the time is state: it is there after a reload as well.
// A value is undefined until the game has set it, hence the defaults.
Unity.watch("health", (value = 100) => setBar(healthFill, value, healthValue, 100));
Unity.watch("ammo", (value = 30) => setBar(ammoFill, value, ammoValue, 30));

// Degrees clockwise from north, and undefined while there is no minimap. The map itself
// needs no message: the texture is live.
Unity.watch("heading", (heading) => {
  minimap.classList.toggle("on", heading !== undefined);
  player.style.transform = `rotate(${heading ?? 0}deg)`;
});

// What happens is a message.
Unity.on("hit", () => {
  hud.classList.remove("hit");
  void hud.offsetWidth; // starts the animation again when the last hit was a moment ago
  hud.classList.add("hit");
});

document.getElementById("inventory").addEventListener("click", () => Unity.emit("inventory"));

// A call waits for the game to answer, so the button can report the result.
document.getElementById("reload").addEventListener("click", async () => {
  toast.textContent = "reloading...";
  try {
    const rounds = await Unity.call("reload");
    toast.textContent = `+${rounds} rounds`;
  } catch (error) {
    toast.textContent = error.message;
  }
});
