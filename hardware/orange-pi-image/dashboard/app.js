const components = ["reader", "esp32", "gateway", "cloud"];
const $ = (selector) => document.querySelector(selector);

function formatDuration(seconds) {
  if (seconds === null || seconds === undefined) return "Unavailable";
  const days = Math.floor(seconds / 86400);
  const hours = Math.floor((seconds % 86400) / 3600);
  const minutes = Math.floor((seconds % 3600) / 60);
  if (days) return `${days}d ${hours}h`;
  if (hours) return `${hours}h ${minutes}m`;
  return `${minutes}m`;
}

function updateClock() {
  const now = new Date();
  $("#clock").textContent = now.toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" });
  $("#date").textContent = now.toLocaleDateString([], { weekday: "short", month: "short", day: "numeric" });
}

function updateNode(name, value) {
  const node = document.querySelector(`[data-component="${name}"]`);
  if (!node || !value) return;
  node.dataset.state = ["ready", "waiting", "error"].includes(value.state) ? value.state : "waiting";
  node.querySelector('[data-field="label"]').textContent = value.label || "Unknown";
  node.querySelector('[data-field="detail"]').textContent = value.detail || "No detail reported";
}

function renderVerdict(data) {
  const verdict = $(".verdict");
  const states = components.map((name) => data[name]?.state || "waiting");
  const hasError = states.includes("error");
  const allReady = states.every((state) => state === "ready");
  if (allReady) {
    verdict.dataset.overall = "ready";
    $(".verdict-mark").textContent = "✓";
    $("#verdict-heading").innerHTML = "Ready for<br>badge";
    $("#verdict-detail").textContent = "The reader, controller, gateway, and authorization service are connected.";
    $("#next-action").textContent = "Present badge";
    return;
  }
  if (hasError) {
    verdict.dataset.overall = "error";
    $(".verdict-mark").textContent = "×";
    $("#verdict-heading").innerHTML = "Service<br>blocked";
  } else {
    verdict.dataset.overall = "waiting";
    $(".verdict-mark").textContent = "!";
    $("#verdict-heading").innerHTML = "Setup<br>needed";
  }
  const actionOrder = ["gateway", "esp32", "reader", "cloud"];
  const firstBlocked = actionOrder.find((name) => data[name]?.state !== "ready");
  const instructions = {
    reader: ["The badge reader has not reported ready.", "Check PN532 wiring"],
    esp32: ["The reader controller is not connected by USB.", "Connect ESP32 USB"],
    gateway: ["The Orange Pi is waiting for wired Ethernet.", "Connect Ethernet"],
    cloud: ["Cloud authorization has not been configured.", "Provision cloud access"],
  };
  const [detail, action] = instructions[firstBlocked] || ["One or more gateway services need attention.", "Check signal path"];
  $("#verdict-detail").textContent = detail;
  $("#next-action").textContent = action;
}

function renderActivity(items) {
  const list = $("#activity");
  const safeItems = Array.isArray(items) && items.length ? items.slice(-2).reverse() : [{ state: "waiting", title: "Waiting for first device event", detail: "Connect the ESP32 to begin reporting reader activity." }];
  list.replaceChildren(...safeItems.map((item, index) => {
    const row = document.createElement("li");
    const time = document.createElement("time");
    time.textContent = index === 0 ? "NOW" : "EARLIER";
    const mark = document.createElement("span");
    mark.className = `event-state ${["ready", "error"].includes(item.state) ? item.state : "waiting"}`;
    const copy = document.createElement("div");
    const title = document.createElement("strong");
    const detail = document.createElement("small");
    title.textContent = item.title || "Gateway event";
    detail.textContent = item.detail || "No additional detail";
    copy.append(title, detail);
    row.append(time, mark, copy);
    return row;
  }));
}

async function refreshStatus() {
  const button = $("#refresh");
  button.disabled = true;
  button.innerHTML = '<span aria-hidden="true">↻</span> Checking';
  try {
    const response = await fetch("/api/status", { cache: "no-store" });
    if (!response.ok) throw new Error(`HTTP ${response.status}`);
    const data = await response.json();
    components.forEach((name) => updateNode(name, data[name]));
    renderVerdict(data);
    $("#metric-ip").textContent = data.system.ipv4 || "Waiting for Ethernet";
    $("#metric-temp").textContent = data.system.temperature_c === null ? "Unavailable" : `${data.system.temperature_c} °C`;
    $("#metric-uptime").textContent = formatDuration(data.system.uptime_seconds);
    $("#metric-usb").textContent = data.system.serial_devices.length ? "Connected" : "Not present";
    $("#version").textContent = `Software ${data.version}`;
    $("#last-updated").textContent = `Updated ${new Date(data.generated_at * 1000).toLocaleTimeString([], { hour: "2-digit", minute: "2-digit", second: "2-digit" })}`;
    renderActivity(data.activity);
  } catch (error) {
    const fallback = { state: "error", label: "Service unavailable", detail: "The local status service did not respond" };
    updateNode("gateway", fallback);
    renderVerdict({ gateway: fallback });
    $("#last-updated").textContent = "Update failed";
  } finally {
    button.disabled = false;
    button.innerHTML = '<span aria-hidden="true">↻</span> Check now';
  }
}

$("#refresh").addEventListener("click", refreshStatus);
updateClock();
refreshStatus();
setInterval(updateClock, 1000);
setInterval(refreshStatus, 10000);
