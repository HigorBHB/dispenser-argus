import { getPingMode } from "./config.js";
import { connectLocal, disconnectLocal, isLocalConnected, pingLocal } from "./local.js";
import { pingWeb } from "./web.js";

function setStatus(message, tone = "neutral") {
  const status = document.getElementById("pingStatus");
  const led = document.getElementById("pingLed");
  const resultado = document.getElementById("pingResultado");
  if (!status) return;

  status.textContent = message;
  status.className = "text-sm mt-4";
  if (resultado) resultado.className = "text-sm font-semibold";

  if (tone === "success") {
    status.classList.add("text-emerald-700");
    if (resultado) {
      resultado.textContent = "Com resposta";
      resultado.classList.add("text-emerald-700");
    }
    if (led) led.className = "w-2.5 h-2.5 rounded-full bg-emerald-500";
  } else if (tone === "error") {
    status.classList.add("text-red-700");
    if (resultado) {
      resultado.textContent = "Sem resposta";
      resultado.classList.add("text-red-700");
    }
    if (led) led.className = "w-2.5 h-2.5 rounded-full bg-red-500";
  } else {
    status.classList.add("text-slate-600");
    if (resultado) {
      resultado.textContent = "Aguardando teste";
      resultado.classList.add("text-slate-700");
    }
    if (led) led.className = "w-2.5 h-2.5 rounded-full bg-slate-300";
  }
}

function updateLocalControls() {
  const mode = getPingMode();
  const connectBtn = document.getElementById("btnConectarSerial");
  if (!connectBtn) return;

  if (mode !== "local") {
    connectBtn.disabled = true;
    connectBtn.classList.add("opacity-50", "cursor-not-allowed");
    connectBtn.textContent = "Conectar Serial (somente modo local)";
    return;
  }

  connectBtn.disabled = false;
  connectBtn.classList.remove("opacity-50", "cursor-not-allowed");
  connectBtn.textContent = isLocalConnected() ? "Desconectar Serial" : "Conectar Serial";
}

async function handleConnectClick() {
  if (getPingMode() !== "local") return;

  try {
    if (isLocalConnected()) {
      await disconnectLocal();
      setStatus("Serial desconectada.", "neutral");
    } else {
      await connectLocal();
      setStatus("Serial conectada ao ESP32.", "success");
    }
  } catch (error) {
    setStatus(error.message || "Falha ao conectar serial.", "error");
  } finally {
    updateLocalControls();
  }
}

async function handlePingClick() {
  const mode = getPingMode();
  const pingBtn = document.getElementById("btnPing");
  if (!pingBtn) return;

  pingBtn.disabled = true;
  pingBtn.classList.add("opacity-70", "cursor-wait");
  setStatus("Enviando ping...", "neutral");

  try {
    if (mode === "local") {
      const result = await pingLocal();
      if (result.ok) {
        setStatus(`ESP32 respondeu ${result.response} em ${result.elapsedMs} ms.`, "success");
      } else {
        setStatus(`Resposta inesperada: ${result.response}`, "error");
      }
    } else {
      await pingWeb();
    }
  } catch (error) {
    setStatus(error.message || "Falha no ping.", "error");
  } finally {
    pingBtn.disabled = false;
    pingBtn.classList.remove("opacity-70", "cursor-wait");
  }
}

function setupBackButton() {
  const backBtn = document.getElementById("btnVoltar");
  if (!backBtn) return;
  backBtn.addEventListener("click", () => {
    if (window.history.length > 1) {
      window.history.back();
      return;
    }
    window.location.href = "dash.html";
  });
}

function init() {
  setupBackButton();

  const modeLabel = document.getElementById("modoAtual");
  if (modeLabel) {
    modeLabel.textContent = getPingMode() === "local" ? "Local (Serial)" : "Web";
  }

  const configLink = document.getElementById("linkConfig");
  if (configLink) {
    configLink.setAttribute("href", "configuracoes.html");
  }

  const connectBtn = document.getElementById("btnConectarSerial");
  if (connectBtn) connectBtn.addEventListener("click", handleConnectClick);

  const pingBtn = document.getElementById("btnPing");
  if (pingBtn) pingBtn.addEventListener("click", handlePingClick);

  updateLocalControls();
  setStatus("Pronto para teste de ping.", "neutral");
}

init();
