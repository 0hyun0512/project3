"use strict";

const byId = (id) => document.getElementById(id);
const names = { metal: "금속", coil: "유도 코일", wifi: "Wi-Fi 활동" };
const boardNames = { uno: "UNO · 금속", stm32: "STM32 · 검색봉", esp32: "ESP32 · Wi-Fi", zybo: "Zybo · 중앙 제어" };
const target = 6;
const seatResults = new Map();
let seat = "B2";
let state = "idle";
let sensor = emptySensors();
let port;
let reader;
let writer;
let simulated = false;
let pendingStart;
let events = 0;
let count = 0;
let dropped = 0;

function emptySensors() {
  return Object.fromEntries(Object.keys(names).map((key) => [key, { n: 0, hit: false }]));
}

function go() {
  const requested = location.hash.slice(1);
  const page = ["classroom", "radio", "debug"].includes(requested) ? requested : "classroom";
  document.querySelectorAll(".page").forEach((element) => { element.hidden = element.id !== page; });
  document.querySelectorAll("nav a").forEach((link) => {
    if (link.dataset.page === page) link.setAttribute("aria-current", "page");
    else link.removeAttribute("aria-current");
  });
}

function render() {
  const anyHit = Object.values(sensor).some((item) => item.hit);
  const badge = byId("scan-state");
  badge.dataset.state = anyHit ? "alert" : state;
  badge.textContent = anyHit ? (state === "insufficient" ? "확인 필요 · 측정 부족" : "확인 필요") : ({
    idle: "검사 대기", running: "검사 중", complete: "검사 완료", insufficient: "측정 부족"
  })[state];
  byId("seat-id").textContent = seat;
  byId("start").disabled = state === "running" || Boolean(pendingStart);
  byId("connect").disabled = simulated || Boolean(pendingStart);
  byId("scenario").disabled = state === "running";
  byId("scenario").hidden = byId("scenario-label").hidden = Boolean(writer);
  for (const key of Object.keys(names)) {
    const { n, hit } = sensor[key];
    const output = byId("signal-" + key);
    output.dataset.status = hit ? "hit" : n >= target ? "ok" : "";
    output.textContent = hit ? "신호 감지" : n >= target ? "특이 신호 없음" : n ? "측정 중" : "대기";
    const progress = byId("progress-" + key);
    progress.value = n;
    byId("value-" + key).textContent = Math.round(n / target * 100) + "%";
  }
  byId("packet-count").textContent = `관측 ${count}개 · 헤더 생략 ${dropped}개`;
  for (const button of byId("seats").children) {
    const id = button.dataset.seat;
    button.setAttribute("aria-pressed", id === seat);
    const result = seatResults.get(id);
    button.dataset.result = result ? result.status : "";
    const status = { complete: "검사 완료", alert: "확인 필요", insufficient: "측정 부족" }[button.dataset.result];
    button.setAttribute("aria-label", status ? `${id} ${status}` : id);
    button.disabled = state === "running" || Boolean(pendingStart);
  }
}

function log(board, message) {
  if (boardNames[board]) byId("board-" + board).textContent = message;
  const li = document.createElement("li");
  li.textContent = `${new Date().toLocaleTimeString("ko-KR")} · ${boardNames[board] || board} · ${message}`;
  byId("events").prepend(li);
  if (++events > 120) { byId("events").lastChild.remove(); --events; }
}

function packet(data) {
  const tr = byId("packets").insertRow(0);
  for (const value of [data.ts, data.frame, data.tx, data.rx, data.bssid, data.rssi]) {
    tr.insertCell().textContent = value != null ? value : "—";
  }
  if (byId("packets").rows.length > 60) byId("packets").deleteRow(-1);
}

function handle(data) {
  if (!data || typeof data !== "object") return;
  switch (data.kind) {
    case "scan":
      if (data.state === "running") {
        clearTimeout(pendingStart);
        pendingStart = undefined;
        state = "running";
        sensor = emptySensors();
        seatResults.delete(seat);
        count = dropped = 0;
        byId("packets").replaceChildren();
      } else if (state === "running" && ["complete", "insufficient"].includes(data.state)) {
        state = data.state;
        const status = Object.values(sensor).some((item) => item.hit) ? "alert" : state;
        seatResults.set(seat, { state, status, sensor });
        byId("token").textContent = "토큰 대기";
      } else return;
      log("zybo", `검사 ${state} · ${seat}`);
      break;
    case "sensor":
    case "wifi": {
      const key = data.kind === "wifi" ? "wifi" : data.sensor;
      if (state !== "running" || !Object.hasOwn(names, key)) return;
      const channel = sensor[key];
      if (data.valid === true && Number.isInteger(data.n)) {
        channel.n = Math.min(target, Math.max(channel.n, data.n));
        channel.hit ||= data.hit === true;
      }
      if (key === "wifi") {
        count += Math.max(0, Number(data.count) || 0);
        dropped += Math.max(0, Number(data.dropped) || 0);
      }
      log({ wifi: "esp32", metal: "uno", coil: "stm32" }[key],
          data.valid ? `${names[key]} · 유효 ${channel.n}/${target}${data.hit ? " · 신호 감지" : ""}${key === "coil" ? ` · FIR 에너지 ${data.energy ?? "—"}` : ""}` : "유효 응답 없음");
      break;
    }
    case "packet":
      if (state === "running") packet(data);
      break;
    case "token":
      if (!Object.hasOwn(names, data.owner)) return;
      byId("token").textContent = `${names[data.owner]} 토큰 · ${data.ms} ms`;
      log("zybo", byId("token").textContent);
      break;
    case "debug":
      if (Object.hasOwn(boardNames, data.board) && typeof data.message === "string") log(data.board, data.message);
      break;
    default:
      return;
  }
  render();
}

async function simulate() {
  const scenario = byId("scenario").value;
  simulated = true;
  handle({ kind: "scan", state: "running" });
  const progress = { metal: 0, coil: 0, wifi: 0 };
  for (let round = 0; round < target; round++) {
    for (const key of ["wifi", "metal", "coil"]) {
      handle({ kind: "token", owner: key, ms: key === "wifi" ? 300 : 425 });
      await new Promise((resolve) => setTimeout(resolve, 155));
      const valid = !(scenario === "timeout" && key === "coil");
      const hit = scenario === key && round >= 1;
      if (valid) progress[key]++;
      if (key === "wifi") {
        handle({ kind: "packet", frame: hit ? "데이터" : "관리", ts: round * 465 + 100, tx: "a1b2c3d4", rx: hit ? "11aa22bb" : "ffffffff", bssid: "a1b2c3d4", rssi: hit ? -38 : -67 });
      }
      handle({ kind: key === "wifi" ? "wifi" : "sensor", sensor: key, valid, n: progress[key],
        hit, count: hit ? 22 : 1, dropped: hit ? 14 : 0, energy: hit ? 88490 : 480 });
    }
  }
  if (scenario === "timeout") {
    for (let retry = 0; retry < 2; retry++) {
      handle({ kind: "token", owner: "coil", ms: 425 });
      await new Promise((resolve) => setTimeout(resolve, 155));
      handle({ kind: "sensor", sensor: "coil", valid: false });
    }
    log("stm32", "시뮬레이션 · ADC 응답 누락, 코일 토큰 재할당 후 시간 초과");
  }
  simulated = false;
  handle({ kind: "scan", state: scenario === "timeout" ? "insufficient" : "complete" });
}

function resetResults() {
  clearTimeout(pendingStart);
  pendingStart = undefined;
  seatResults.clear();
  sensor = emptySensors();
  state = "idle";
  count = dropped = 0;
  byId("packets").replaceChildren();
  byId("token").textContent = "토큰 대기";
  byId("clear").click();
  render();
}

async function readSerial() {
  const decoder = new TextDecoder();
  let line = "";
  let discard = false;
  while (true) {
    const { value, done } = await reader.read();
    if (done) return;
    for (const character of decoder.decode(value, { stream: true })) {
      if (character === "\n") {
        if (!discard && line.trim()) {
          try { handle(JSON.parse(line)); }
          catch { log("zybo", "NDJSON 파싱 실패"); }
        }
        line = "";
        discard = false;
      } else if (line.length === 512) {
        line = "";
        discard = true;
      } else if (!discard) line += character;
    }
  }
}

async function connect() {
  if (port) {
    await reader?.cancel().catch(() => {});
    return;
  }
  if (!navigator.serial) {
    log("zybo", "Web Serial이 지원되는 데스크톱 Chrome 또는 Edge에서 여세요.");
    byId("connection").textContent = "Web Serial 미지원";
    return;
  }
  let selected;
  try {
    selected = await navigator.serial.requestPort();
    await selected.open({ baudRate: 115200 });
    port = selected;
    writer = port.writable.getWriter();
    reader = port.readable.getReader();
    resetResults();
    byId("connection").textContent = "실장 연결";
    byId("connect").textContent = "연결 해제";
    await readSerial();
  } catch (error) {
    if (error.name !== "NotFoundError") log("zybo", `USB UART 오류 · ${error.message}`);
  } finally {
    if (port && port === selected) {
      reader?.releaseLock();
      writer?.releaseLock();
      await port.close().catch(() => {});
      port = reader = writer = undefined;
      resetResults();
      log("zybo", "USB UART 연결 종료");
      byId("connection").textContent = "시뮬레이션";
      byId("connect").textContent = "Zybo 연결";
    }
  }
}

async function start() {
  if (!writer) { await simulate(); return; }
  try {
    pendingStart = setTimeout(() => {
      pendingStart = undefined;
      log("zybo", "검사 시작 응답 없음 · USB UART 및 PS 펌웨어 확인");
      render();
    }, 2000);
    render();
    await writer.write(new Uint8Array([83]));
  } catch (error) {
    clearTimeout(pendingStart);
    pendingStart = undefined;
    log("zybo", `검사 요청 실패 · ${error.message}`);
    render();
  }
}

for (const row of "ABCD") {
  for (let col = 1; col <= 5; ++col) {
    const id = row + col;
    const button = document.createElement("button");
    button.className = "seat";
    button.dataset.seat = id;
    button.innerHTML = `<span class="desk" aria-hidden="true"></span><span>${id}</span>`;
    button.addEventListener("click", () => {
      seat = id;
      const result = seatResults.get(id);
      sensor = result?.sensor ?? emptySensors();
      state = result?.state ?? "idle";
      render();
    });
    byId("seats").append(button);
  }
}
for (const [key, name] of Object.entries(names)) {
  byId("signals").insertAdjacentHTML("beforeend", `<div class="signal"><span>${name}</span><output id="signal-${key}"></output></div>`);
  byId("metrics").insertAdjacentHTML("beforeend", `<div class="metric"><label for="progress-${key}">${name}</label><strong id="value-${key}"></strong><progress id="progress-${key}" max="${target}"></progress></div>`);
}
for (const [key, name] of Object.entries(boardNames)) {
  byId("boards").insertAdjacentHTML("beforeend", `<section class="board"><h2>${name}</h2><p id="board-${key}">이벤트 대기</p></section>`);
}
byId("start").addEventListener("click", start);
byId("connect").addEventListener("click", connect);
byId("clear").addEventListener("click", () => {
  byId("events").replaceChildren();
  events = 0;
  Object.keys(boardNames).forEach((key) => { byId("board-" + key).textContent = "이벤트 대기"; });
});
window.addEventListener("hashchange", go);
go();
render();
