const SOURCE_METERS = [
  ["solar", "Solar"], ["wind", "Wind"], ["extBattery", "External battery"],
  ["battery", "Battery / boost output"],
];
const LOAD_METERS = [
  ["load1", "Data center"], ["load2", "EV charging"],
  ["load3", "LED lamp"], ["load4", "Other load"],
];
const PERFORMANCE_METERS = [
  ["Boost duty cycle", "%", data => data.dutyPercent, "dutyPercent", "duty"],
  ["Buck duty cycle", "%", data => data.buckDutyPercent, "buckDutyPercent", "duty"],
  ["Efficiency", "%", data => data.efficiencyPercent, "efficiencyPercent", "efficiency"],
  ["Boost GaN temperature", "°C", data => data.temps?.valid ? data.temps.boostC : null, "boostTempC", "temperature"],
  ["Buck GaN temperature", "°C", data => data.temps?.valid ? data.temps.buckC : null, "buckTempC", "temperature"],
];
const POWER_MEASUREMENT = { V: "voltage", A: "current", W: "power" };
const TREND_WINDOW_SECONDS = 5;
const STEADY_SECONDS = 3;
const MAX_SAMPLE_GAP_SECONDS = 3;
const TREND_BUFFERS = { V: 0.20, A: 0.05, W: 0.25, "%": 1, "°C": 0.5 };
const TREND_LABELS = { rising: "↑ Rising", falling: "↓ Falling", steady: "— Steady", settling: "Settling" };
const RELAY_LABELS = {
  SOLAR: "Solar", WIND: "Wind",
  LOAD_DC: "Data center load", LOAD_EV: "EV charging load",
  LOAD_LED: "LED lamp load", LOAD_OTHER: "Other load",
  EXT_BATT_SRC: "External battery (source)", EXT_BATT_WIND: "External battery (wind motor)",
};

const gigaForm = document.getElementById("gigaForm");
const hostInput = document.getElementById("gigaHostInput");
const connectBtn = document.getElementById("connectBtn");
const stopBtn = document.getElementById("chargeStopBtn");
const resumeBtn = document.getElementById("chargeResumeBtn");
const resetBtn = document.getElementById("resetFaultBtn");
const allOnBtn = document.getElementById("allOnBtn");
const allOffBtn = document.getElementById("allOffBtn");
const statusPill = document.getElementById("statusPill");
const faultBanner = document.getElementById("faultBanner");
const feedback = document.getElementById("commandFeedback");
const historySummary = document.getElementById("historySummary");

const supabaseKeyForm = document.getElementById("supabaseKeyForm");
const supabaseKeyInput = document.getElementById("supabaseKeyInput");
const supabaseClearKeyBtn = document.getElementById("supabaseClearKeyBtn");
const supabasePushToggle = document.getElementById("supabasePushToggle");
const supabaseStatusNote = document.getElementById("supabaseStatusNote");
let supabaseBusy = false;

let status = { error: "not polled yet" };
let commandPending = false;
let savingHost = false;
let statusRequest;
let historyRequest;
let trendSamples = [];

function trendAt(samples, index, read, buffer) {
  const current = samples[index];
  const after = read(current);
  if (!Number.isFinite(after)) return "";
  const target = current.t - TREND_WINDOW_SECONDS;
  for (let i = index - 1; i >= 0; i--) {
    if (samples[i + 1].t - samples[i].t > MAX_SAMPLE_GAP_SECONDS) return "";
    const before = read(samples[i]);
    if (!Number.isFinite(before)) return "";
    if (samples[i].t > target) continue;
    const change = after - before;
    if (Math.abs(change) <= buffer + 1e-9) return "steady";
    return change > 0 ? "rising" : "falling";
  }
  return "";
}

function getTrend(samples, read, buffer) {
  const last = samples.length - 1;
  if (last < 1) return "";
  const current = trendAt(samples, last, read, buffer);
  if (current !== "steady") return current;

  for (let i = last - 1; i >= 0; i--) {
    if (trendAt(samples, i, read, buffer) !== "steady") return "settling";
    if (samples[last].t - samples[i].t >= STEADY_SECONDS) return "steady";
  }
  return "settling";
}

function format(value, unit, digits = 2) {
  return Number.isFinite(value) ? `${value.toFixed(digits)} ${unit}` : "—";
}

function readingTrend(value, unit, read) {
  if (!Number.isFinite(value)) return "";
  return getTrend(trendSamples, read, TREND_BUFFERS[unit]);
}

function trendLabel(trend) {
  return trend ? `<span class="trend trend-${trend}">${TREND_LABELS[trend]}</span>` : "";
}

function meter(label, value, unit, digits, read, measurement, details = "") {
  const hasValue = Number.isFinite(value);
  const trend = readingTrend(value, unit, read);
  return `<article class="meter"${trend ? ` data-trend="${trend}"` : ""}>
    <h3>${label}</h3>
    <span class="meter-value" data-measurement="${measurement}">${hasValue ? value.toFixed(digits) : "—"} <small>${hasValue ? unit : ""}</small></span>
    <div class="meter-trend">${trendLabel(trend)}</div>
    ${details}
  </article>`;
}

function powerDetail(key, reading, field, unit, label) {
  const trend = readingTrend(reading[field], unit, sample => sample[key]?.[field]);
  return `<span class="meter-detail-value">
    <span data-measurement="${POWER_MEASUREMENT[unit]}" aria-label="${label}: ${format(reading[field], unit)}">${format(reading[field], unit)}</span>
    ${trendLabel(trend)}
  </span>`;
}

function renderPowerGrid(id, meters, power) {
  document.getElementById(id).innerHTML = meters.map(([key, label]) => {
    const reading = power[key] || {};
    return meter(label, reading.v, "V", 2, sample => sample[key]?.v, POWER_MEASUREMENT.V,
      `<div class="meter-detail">
        ${powerDetail(key, reading, "i", "A", "Current")}
        ${powerDetail(key, reading, "w", "W", "Power")}
      </div>`);
  }).join("");
}

function renderTelemetry(data) {
  const power = data.power || {};
  renderPowerGrid("sourceGrid", SOURCE_METERS, power);
  renderPowerGrid("loadGrid", LOAD_METERS, power);
  const total = power.load || {};
  document.getElementById("loadTotal").innerHTML = `
    <span>Total load</span>${powerDetail("load", total, "v", "V", "Voltage")}
    ${powerDetail("load", total, "i", "A", "Current")}${powerDetail("load", total, "w", "W", "Power")}`;
  document.getElementById("statsGrid").innerHTML = PERFORMANCE_METERS
    .map(([label, unit, read, key, measurement]) =>
      meter(label, read(data), unit, 1, sample => sample[key], measurement)).join("");
}

const relayGrid = document.getElementById("relayGrid");
const relays = Object.entries(RELAY_LABELS).map(([key, label]) => {
  const row = document.createElement("article");
  row.className = "relay-row";
  row.innerHTML = `<div><h3 class="relay-name" id="relay-${key}">${label}</h3>
    <span class="relay-state" id="state-${key}"></span></div>
    <button class="toggle" type="button" role="switch" aria-labelledby="relay-${key}"
      aria-describedby="state-${key}" aria-checked="false" disabled></button>`;
  const button = row.querySelector("button");
  button.addEventListener("click", () => {
    const enable = !status.relays?.[key]?.desired;
    sendCommand(`/api/relay?name=${encodeURIComponent(key)}&state=${Number(enable)}`,
      `${label} ${enable ? "on" : "off"} requested.`);
  });
  relayGrid.appendChild(row);
  return { key, button, state: row.querySelector(".relay-state") };
});

function renderControls() {
  const offline = Boolean(status.error);
  const locked = offline || commandPending || savingHost;
  const faulted = !offline && Boolean(status.faulted);
  stopBtn.disabled = locked || faulted || Boolean(status.remoteStopped);
  resumeBtn.disabled = locked || faulted || !status.remoteStopped;
  resetBtn.disabled = locked || !faulted;
  allOnBtn.disabled = locked;
  allOffBtn.disabled = locked;
  connectBtn.disabled = savingHost || commandPending;
  hostInput.disabled = savingHost;

  for (const { key, button, state } of relays) {
    const relay = offline ? null : status.relays?.[key];
    button.disabled = locked || !relay;
    button.setAttribute("aria-checked", String(Boolean(relay?.desired)));
    const waiting = relay && relay.desired !== relay.actual;
    state.className = "relay-state" + (waiting ? " wait" : relay?.actual ? " on" : "");
    state.textContent = !relay ? "Unavailable" : waiting
      ? (relay.actual ? "On · Off requested" : "Off · On requested")
      : relay.actual ? "On" : "Off";
  }
}

function renderStatus(data) {
  status = data;
  if (data.error) trendSamples = [];
  let css = "offline";
  let label = "GIGA unreachable";
  if (data.error === "not polled yet") {
    label = "Connecting";
  } else if (data.faulted) {
    css = "fault";
    label = "Fault";
  } else if (data.remoteStopped) {
    css = "stopped";
    label = "Charging stopped";
  } else if (!data.error) {
    css = "ok";
    label = "Online";
  }

  if (statusPill.textContent !== label) {
    statusPill.className = `status ${css}`;
    statusPill.textContent = label;
  }
  faultBanner.hidden = css !== "fault";
  const faultText = css === "fault" ? `Fault: ${data.faultReason || "Unknown cause"}` : "";
  if (faultBanner.textContent !== faultText) faultBanner.textContent = faultText;
  renderTelemetry(data.error ? {} : data);
  renderControls();
}

function report(message, isError = false) {
  feedback.textContent = message;
  feedback.dataset.error = String(isError);
}

async function readJson(url, options) {
  const response = await fetch(url, options);
  const data = await response.json();
  if (!response.ok) throw new Error(data.error || `HTTP ${response.status}`);
  return data;
}

async function refreshStatus() {
  if (statusRequest || savingHost) return;
  const request = new AbortController();
  statusRequest = request;
  try {
    const data = await readJson("/api/status", { signal: request.signal });
    if (!request.signal.aborted) renderStatus(data);
  } catch {
    if (!request.signal.aborted) renderStatus({ error: "status request failed" });
  } finally {
    if (statusRequest === request) statusRequest = null;
  }
}

async function sendCommand(url, success) {
  if (commandPending || savingHost || status.error) return;
  commandPending = true;
  renderControls();
  report("Sending command…");
  try {
    const data = await readJson(url, { method: "POST" });
    if (!data.ok) throw new Error(data.error || "The GIGA did not accept the command.");
    report(success);
  } catch (error) {
    report(`Couldn’t confirm the command. ${error.message}`, true);
  } finally {
    await refreshStatus();
    commandPending = false;
    renderControls();
  }
}

stopBtn.addEventListener("click", () => sendCommand("/api/charge?action=stop", "Stop charging requested."));
resumeBtn.addEventListener("click", () => sendCommand("/api/charge?action=resume", "Resume charging requested."));
allOnBtn.addEventListener("click", () => sendCommand("/api/relay/all?state=1", "All relays on requested."));
allOffBtn.addEventListener("click", () => sendCommand("/api/relay/all?state=0", "All relays off requested."));
resetBtn.addEventListener("click", () => {
  if (!status.faulted || resetBtn.disabled) return;
  if (confirm("Have you inspected the hardware and confirmed it is safe to clear the fault? Charging stays paused until you select Resume Charging.")) {
    sendCommand("/api/reset", "Fault reset requested.");
  }
});

async function loadGigaHost() {
  try {
    const { gigaHost } = await readJson("/api/config");
    if (!hostInput.value && !savingHost) hostInput.value = gigaHost || "";
  } catch {
    if (!feedback.textContent) report("Couldn’t load the saved GIGA address.", true);
  }
}

gigaForm.addEventListener("submit", async event => {
  event.preventDefault();
  const host = hostInput.value.trim();
  if (!host || savingHost || commandPending) return;

  savingHost = true;
  renderControls();
  report("Saving GIGA address…");
  statusRequest?.abort();
  historyRequest?.abort();
  statusRequest = historyRequest = null;
  try {
    const data = await readJson(`/api/config?host=${encodeURIComponent(host)}`, { method: "POST" });
    hostInput.value = data.gigaHost;
    trendSamples = [];
    renderStatus({ error: "not polled yet" });
    renderHistory([]);
    report("");
  } catch (error) {
    report(`Couldn’t save the GIGA address. ${error.message}`, true);
  } finally {
    savingHost = false;
    renderControls();
    refreshStatus();
    refreshHistory();
  }
});

// -----------------------------------------------------------------------------
// Public dashboard (Supabase) controls -- the key is held in app.py's
// process memory only (supabase_push.py), never written to disk, so this
// always starts "not set" on a fresh server process. The toggle is a
// separate, independent switch: knowing the key doesn't turn pushing on by
// itself, and turning pushing off doesn't forget the key.
// -----------------------------------------------------------------------------
function renderSupabaseStatus({ hasKey, enabled }) {
  supabasePushToggle.setAttribute("aria-checked", String(enabled));
  supabasePushToggle.disabled = !hasKey || supabaseBusy;
  supabaseClearKeyBtn.disabled = !hasKey || supabaseBusy;
  if (!hasKey) {
    supabaseStatusNote.textContent = "No key set this session -- public push is off.";
  } else {
    supabaseStatusNote.textContent = enabled
      ? "Key set -- pushing to the public dashboard every 5s."
      : "Key set, but push is paused.";
  }
}

async function loadSupabaseStatus() {
  try {
    renderSupabaseStatus(await readJson("/api/supabase/status"));
  } catch {
    supabaseStatusNote.textContent = "Couldn’t reach the local server to check public-push status.";
  }
}

supabaseKeyForm.addEventListener("submit", async event => {
  event.preventDefault();
  const key = supabaseKeyInput.value.trim();
  if (!key || supabaseBusy) return;
  supabaseBusy = true;
  try {
    const data = await readJson("/api/supabase/key", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ key }),
    });
    renderSupabaseStatus(data);
  } catch (error) {
    supabaseStatusNote.textContent = `Couldn’t set the key. ${error.message}`;
  } finally {
    supabaseKeyInput.value = "";   // Never leave the typed secret sitting in the field
    supabaseBusy = false;
  }
});

supabaseClearKeyBtn.addEventListener("click", async () => {
  if (supabaseBusy) return;
  supabaseBusy = true;
  try {
    renderSupabaseStatus(await readJson("/api/supabase/key", { method: "DELETE" }));
  } catch (error) {
    supabaseStatusNote.textContent = `Couldn’t clear the key. ${error.message}`;
  } finally {
    supabaseBusy = false;
  }
});

supabasePushToggle.addEventListener("click", async () => {
  if (supabaseBusy || supabasePushToggle.disabled) return;
  const nextEnabled = supabasePushToggle.getAttribute("aria-checked") !== "true";
  supabaseBusy = true;
  try {
    renderSupabaseStatus(await readJson(`/api/supabase/toggle?enabled=${nextEnabled ? "1" : "0"}`, { method: "POST" }));
  } catch (error) {
    supabaseStatusNote.textContent = `Couldn’t change public push. ${error.message}`;
  } finally {
    supabaseBusy = false;
  }
});

loadSupabaseStatus();
setInterval(loadSupabaseStatus, 5000);

const BLUE = "#245bad";
const GREEN = "#148267";
const ORANGE = "#bd5e24";
const PURPLE = "#7251a1";
const chartSeries = {
  batteryVoltageChart: [["Battery voltage (V)", BLUE, sample => sample.battery?.v]],
  batteryCurrentChart: [["Battery current (A)", ORANGE, sample => sample.battery?.i]],
  efficiencyChart: [["Efficiency (%)", GREEN, sample => sample.efficiencyPercent]],
  dutyChart: [
    ["Boost (%)", BLUE, sample => sample.dutyPercent],
    ["Buck (%)", GREEN, sample => sample.buckDutyPercent],
  ],
  loadPowerChart: [
    ["Data center (W)", BLUE, sample => sample.load1?.w],
    ["EV (W)", ORANGE, sample => sample.load2?.w],
    ["LED (W)", GREEN, sample => sample.load3?.w],
    ["Other (W)", PURPLE, sample => sample.load4?.w],
  ],
  tempChart: [
    ["Boost (°C)", BLUE, sample => sample.boostTempC],
    ["Buck (°C)", GREEN, sample => sample.buckTempC],
  ],
};

const clock = new Intl.DateTimeFormat(undefined, { hour: "numeric", minute: "2-digit" });
const preciseClock = new Intl.DateTimeFormat(undefined, { hour: "numeric", minute: "2-digit", second: "2-digit" });
const charts = [];

function setupCharts() {
  for (const [id, series] of Object.entries(chartSeries)) {
    const chart = new Chart(document.getElementById(id), {
      type: "line",
      data: { datasets: series.map(([label, color], index) => ({
        label, data: [], borderColor: color, backgroundColor: color,
        borderWidth: 1.5, borderDash: [[], [5, 3], [2, 3], [8, 3, 2, 3]][index],
        pointRadius: 0, pointHoverRadius: 3,
      })) },
      options: {
        responsive: true, maintainAspectRatio: false, animation: false,
        parsing: false, normalized: true,
        interaction: { intersect: false, mode: "index" },
        scales: {
          x: {
            type: "linear", grid: { display: false },
            ticks: { color: "#546277", font: { size: 10 }, maxTicksLimit: 4,
              callback: value => clock.format(value * 1000) },
          },
          y: {
            grid: { color: "#e8ecf3" },
            ticks: { color: "#546277", font: { size: 10 }, maxTicksLimit: 5 },
          },
        },
        plugins: {
          legend: {
            display: series.length > 1,
            position: "bottom",
            labels: { color: "#44546c", boxWidth: 14, boxHeight: 7, padding: 10, font: { size: 10 } },
          },
          tooltip: { callbacks: { title: items => preciseClock.format(items[0].parsed.x * 1000) } },
        },
      },
    });
    charts.push({ chart, series });
  }
}

function renderHistory(samples) {
  if (!charts.length) return;
  const timestamps = samples.map(sample => sample.t);
  for (const { chart, series } of charts) {
    chart.options.scales.x.display = samples.length > 0;
    for (const [index, [, , read]] of series.entries()) {
      chart.data.datasets[index].data = samples.map((sample, i) => ({ x: timestamps[i], y: read(sample) ?? null }));
    }
    chart.update();
  }
  historySummary.textContent = samples.length
    ? `${samples.length.toLocaleString()} ${samples.length === 1 ? "sample" : "samples"}`
    : "Waiting for samples";
}

async function refreshHistory() {
  if (historyRequest || savingHost) return;
  const request = new AbortController();
  historyRequest = request;
  try {
    const samples = await readJson("/api/history", { signal: request.signal });
    if (!request.signal.aborted) {
      trendSamples = status.error ? [] : samples.slice(-20);
      renderTelemetry(status.error ? {} : status);
      renderHistory(samples);
    }
  } catch {
    if (!request.signal.aborted) {
      trendSamples = [];
      renderTelemetry(status.error ? {} : status);
      if (charts.length) historySummary.textContent = "History unavailable";
    }
  } finally {
    if (historyRequest === request) historyRequest = null;
  }
}

try {
  setupCharts();
  renderHistory([]);
} catch (error) {
  charts.length = 0;
  historySummary.textContent = "Charts unavailable";
  console.error("Couldn’t initialize the history charts.", error);
}

renderStatus(status);
loadGigaHost();
refreshStatus();
refreshHistory();
setInterval(refreshStatus, 1000);
setInterval(refreshHistory, 5000);
