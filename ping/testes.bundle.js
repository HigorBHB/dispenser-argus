(function () {
  const PING_MODE_KEY = "argusPingMode";
  const ESP32_BASE_URL_KEY = "argusEsp32BaseUrl";
  const LEGACY_API_BASE_STORAGE_KEY = "argusApiBase";
  const DEFAULT_WIFI_BASE = "http://192.168.1.14";
  let serialPort = null;
  let reader = null;
  let writer = null;
  let lineBuffer = "";
  let pingSequence = 0;

  function appendLog(message) {
    const el = document.getElementById("serialLog");
    if (!el) return;
    const now = new Date().toLocaleTimeString("pt-BR");
    el.textContent += `[${now}] ${message}\n`;
    el.scrollTop = el.scrollHeight;
  }

  function normalizeBaseUrl(value) {
    const raw = String(value || "").trim();
    if (!raw) return "";
    if (raw === "192.168.1.4" || raw === "http://192.168.1.4") {
      return DEFAULT_WIFI_BASE;
    }
    if (raw.startsWith("http://") || raw.startsWith("https://")) {
      return raw.replace(/\/+$/, "");
    }
    return `http://${raw}`.replace(/\/+$/, "");
  }

  function getEsp32BaseUrl() {
    const direct = normalizeBaseUrl(localStorage.getItem(ESP32_BASE_URL_KEY) || "");
    if (direct) return direct;
    const legacy = normalizeBaseUrl(localStorage.getItem(LEGACY_API_BASE_STORAGE_KEY) || "");
    if (legacy) return legacy;
    return DEFAULT_WIFI_BASE;
  }

  function setEsp32BaseUrl(value) {
    const normalized = normalizeBaseUrl(value);
    const nextValue = normalized || DEFAULT_WIFI_BASE;
    localStorage.setItem(ESP32_BASE_URL_KEY, nextValue);
    localStorage.setItem(LEGACY_API_BASE_STORAGE_KEY, nextValue);
    return nextValue;
  }

  async function requestEsp32(path, timeoutMs) {
    const baseUrl = getEsp32BaseUrl();
    if (!baseUrl) {
      throw new Error("Informe a URL do ESP32 antes de enviar comandos Wi-Fi.");
    }

    const controller = new AbortController();
    const timeout = setTimeout(() => controller.abort(), timeoutMs);

    try {
      const response = await fetch(`${baseUrl}${path}`, {
        method: "GET",
        signal: controller.signal,
      });
      if (!response.ok) {
        throw new Error(`ESP32 retornou HTTP ${response.status}.`);
      }

      const data = await response.json();
      return data;
    } catch (error) {
      if (error && error.name === "AbortError") {
        throw new Error("Timeout na comunicacao Wi-Fi com o ESP32.");
      }
      throw error;
    } finally {
      clearTimeout(timeout);
    }
  }

  function getPingMode() {
    const mode = localStorage.getItem(PING_MODE_KEY);
    if (mode === "web" || mode === "local") return mode;
    localStorage.setItem(PING_MODE_KEY, "local");
    return "local";
  }

  function setStatus(message, tone) {
    const status = document.getElementById("pingStatus");
    const led = document.getElementById("pingLed");
    const resultado = document.getElementById("pingResultado");
    if (!status) return;

    status.textContent = message;
    status.className = "text-sm";
    if (resultado) resultado.className = "text-sm font-semibold";

    if (tone === "success") {
      status.classList.add("text-emerald-700");
      if (resultado) {
        resultado.textContent = "Com resposta";
        resultado.classList.add("text-emerald-700");
      }
      if (led) led.className = "w-2.5 h-2.5 rounded-full bg-emerald-500";
      return;
    }

    if (tone === "error") {
      status.classList.add("text-red-700");
      if (resultado) {
        resultado.textContent = "Sem resposta";
        resultado.classList.add("text-red-700");
      }
      if (led) led.className = "w-2.5 h-2.5 rounded-full bg-red-500";
      return;
    }

    status.classList.add("text-slate-600");
    if (resultado) {
      resultado.textContent = "Aguardando teste";
      resultado.classList.add("text-slate-700");
    }
    if (led) led.className = "w-2.5 h-2.5 rounded-full bg-slate-300";
  }

  function isLocalConnected() {
    return !!(serialPort && reader && writer);
  }

  async function openPort() {
    if (!("serial" in navigator)) {
      throw new Error("Web Serial nao suportado neste navegador.");
    }

    if (!serialPort) {
      // O usuario deve selecionar a COM4 aqui na lista.
      serialPort = await navigator.serial.requestPort();
    }

    if (!serialPort.readable || !serialPort.writable) {
      try {
        await serialPort.open({ baudRate: 115200 });
      } catch (error) {
        // Tenta recuperar sessao travada e reabrir uma vez.
        try {
          await disconnectLocal();
          if (!serialPort) {
            serialPort = await navigator.serial.requestPort();
          }
          await serialPort.open({ baudRate: 115200 });
        } catch (_retryError) {
          throw error;
        }
      }
    }

    writer = serialPort.writable.getWriter();
    reader = serialPort.readable.getReader();
    appendLog("Serial aberta em 115200 baud.");
  }

  async function disconnectLocal() {
    try {
      if (reader) {
        await reader.cancel();
        reader.releaseLock();
      }
    } catch (_error) {}
    reader = null;

    try {
      if (writer) writer.releaseLock();
    } catch (_error) {}
    writer = null;

    if (serialPort) {
      try {
        await serialPort.close();
      } catch (_error) {}
    }
    serialPort = null;
    lineBuffer = "";
    appendLog("Serial desconectada.");
  }

  async function readLine(timeoutMs) {
    const decoder = new TextDecoder();
    const started = Date.now();

    while (Date.now() - started < timeoutMs) {
      const left = timeoutMs - (Date.now() - started);
      const readPromise = reader.read();
      const timeoutPromise = new Promise((resolve) =>
        setTimeout(() => resolve({ timedOut: true }), Math.max(10, left))
      );
      const result = await Promise.race([readPromise, timeoutPromise]);

      if (result && result.timedOut) {
        throw new Error("Timeout aguardando resposta do ESP32.");
      }

      if (result.done) {
        throw new Error("Conexao serial foi encerrada.");
      }

      lineBuffer += decoder.decode(result.value, { stream: true });
      const idx = lineBuffer.indexOf("\n");
      if (idx >= 0) {
        const line = lineBuffer.slice(0, idx).trim();
        lineBuffer = lineBuffer.slice(idx + 1);
        if (line) appendLog(`RX: ${line}`);
        return line;
      }
    }

    throw new Error("Timeout aguardando resposta do ESP32.");
  }

  async function flushIncoming(maxMs) {
    const decoder = new TextDecoder();
    const endAt = Date.now() + maxMs;
    while (Date.now() < endAt) {
      if (!reader) return;
      const waitMs = endAt - Date.now();
      const readPromise = reader.read();
      const timeoutPromise = new Promise((resolve) =>
        setTimeout(() => resolve({ timedOut: true }), Math.max(5, waitMs))
      );
      const result = await Promise.race([readPromise, timeoutPromise]);
      if (result && result.timedOut) return;
      if (result.done) return;

      // Mantem bytes no buffer de linha para nao perder fragmentos ("P" de PONG, por exemplo).
      lineBuffer += decoder.decode(result.value, { stream: true });

      let idx = lineBuffer.indexOf("\n");
      while (idx >= 0) {
        const line = lineBuffer.slice(0, idx).trim();
        lineBuffer = lineBuffer.slice(idx + 1);
        if (line) appendLog(`RX(flush): ${line}`);
        idx = lineBuffer.indexOf("\n");
      }
    }
  }

  async function readUntilCommandResponse(commandName, requestId, timeoutMs) {
    const deadline = Date.now() + timeoutMs;
    let lastLine = "";

    while (Date.now() < deadline) {
      const line = await readLine(Math.max(20, deadline - Date.now()));
      if (!line) continue;
      lastLine = line;

      const upperLine = line.toUpperCase();
      const middle = `:${commandName}:${requestId}:`;
      const idx = upperLine.indexOf(middle);
      if (idx >= 0) {
        const value = upperLine.substring(idx + middle.length).trim();
        return { raw: line, value };
      }
    }

    throw new Error(lastLine ? `Sem resposta ${commandName} do id ${requestId}. Ultima linha: ${lastLine}` : "Timeout aguardando resposta do ESP32.");
  }

  async function sendCommandLocal(commandName, expectedValue, responseTimeoutMs) {
    if (!isLocalConnected()) {
      await openPort();
    }

    // Ao abrir serial, alguns ESP32 resetam. Espera curta evita timeout falso.
    await flushIncoming(200);

    let lastError = null;
    const start = performance.now();
    const requestId = `${Date.now()}-${++pingSequence}`;

    for (let attempt = 1; attempt <= 3; attempt += 1) {
      try {
        if (attempt === 1) {
          await new Promise((resolve) => setTimeout(resolve, 700));
        } else {
          await new Promise((resolve) => setTimeout(resolve, 200));
        }

        await flushIncoming(120);
        const cmd = `CMD:${commandName}:${requestId}`;
        appendLog(`TX: ${cmd}`);
        await writer.write(new TextEncoder().encode(`${cmd}\n`));
        const response = await readUntilCommandResponse(commandName, requestId, responseTimeoutMs);
        const elapsedMs = Math.round(performance.now() - start);
        const ok = response.value === expectedValue;
        return { ok, response: response.raw, value: response.value, elapsedMs };
      } catch (error) {
        lastError = error;
      }
    }

    throw lastError || new Error("Timeout aguardando resposta do ESP32.");
  }

  async function pingLocal() {
    return sendCommandLocal("PING", "PONG", 1800);
  }

  async function verificarLoraLocal() {
    // O firmware pode esperar alguns ciclos de ping/pong via LoRa.
    // Timeout maior evita reenvio prematuro do mesmo CMD:LORA.
    return sendCommandLocal("LORA", "FOUND", 5200);
  }

  async function piscarLedWeb() {
    const start = performance.now();
    const data = await requestEsp32("/cmd/led", 6000);
    const elapsedMs = Math.round(performance.now() - start);
    return {
      ok: !!(data && data.ok && String(data.response || "").toUpperCase() === "OK"),
      response: data && data.response ? data.response : "SEM_RESPOSTA",
      elapsedMs,
    };
  }

  async function detectarR307Web() {
    const start = performance.now();
    const data = await requestEsp32("/r307/status", 5000);
    const elapsedMs = Math.round(performance.now() - start);
    return {
      ok: !!(data && data.ok),
      status: data && data.status ? data.status : "UNKNOWN",
      detail: data || null,
      elapsedMs,
    };
  }

  async function testarDedoR307Web() {
    const start = performance.now();
    const data = await requestEsp32("/r307/finger", 12000);
    const elapsedMs = Math.round(performance.now() - start);
    return {
      ok: !!(data && data.ok),
      finger: data && data.finger ? data.finger : "UNKNOWN",
      status: data && data.status ? data.status : "",
      message: data && data.message ? String(data.message) : "",
      detail: data || null,
      elapsedMs,
    };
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
        await openPort();
        setStatus("Serial conectada com ESP32.", "success");
      }
    } catch (error) {
      const msg = (error && error.message) || "Falha ao conectar serial.";
      if (msg.includes("Failed to open serial port")) {
        setStatus("Nao foi possivel abrir a porta. Feche Arduino IDE/monitor serial e tente novamente.", "error");
      } else {
        setStatus(msg, "error");
      }
    } finally {
      updateLocalControls();
    }
  }

  async function handlePingClick() {
    const pingBtn = document.getElementById("btnPing");
    if (!pingBtn) return;

    pingBtn.disabled = true;
    pingBtn.classList.add("opacity-70", "cursor-wait");
    setStatus("Enviando ping...", "neutral");

    try {
      if (getPingMode() !== "local") {
        throw new Error("Troque para modo local em Configuracoes.");
      }

      const result = await pingLocal();
      if (result.ok) {
        setStatus(`ESP32 respondeu ${result.response} em ${result.elapsedMs} ms.`, "success");
      } else {
        setStatus(`Resposta inesperada: ${result.response}`, "error");
      }
    } catch (error) {
      const msg = (error && error.message) || "Falha no ping.";
      if (msg.includes("Failed to open serial port")) {
        setStatus("Porta serial ocupada. Feche apps usando COM4 e tente de novo.", "error");
      } else {
        setStatus(msg, "error");
      }
    } finally {
      pingBtn.disabled = false;
      pingBtn.classList.remove("opacity-70", "cursor-wait");
      updateLocalControls();
    }
  }

  async function handleVerificarLoraClick() {
    const loraBtn = document.getElementById("btnVerificarLora");
    if (!loraBtn) return;

    loraBtn.disabled = true;
    loraBtn.classList.add("opacity-70", "cursor-wait");
    setStatus("Verificando modulo LoRa...", "neutral");

    try {
      if (getPingMode() !== "local") {
        throw new Error("Troque para modo local em Configuracoes.");
      }

      const result = await verificarLoraLocal();
      if (result.ok) {
        setStatus(`Modulo LoRa encontrado (${result.response}).`, "success");
      } else {
        setStatus(`Modulo LoRa nao encontrado (${result.response}).`, "error");
      }
    } catch (error) {
      const msg = (error && error.message) || "Falha ao verificar LoRa.";
      setStatus(msg, "error");
    } finally {
      loraBtn.disabled = false;
      loraBtn.classList.remove("opacity-70", "cursor-wait");
      updateLocalControls();
    }
  }

  async function handlePiscarLedClick() {
    const ledBtn = document.getElementById("btnPiscarLed");
    if (!ledBtn) return;

    ledBtn.disabled = true;
    ledBtn.classList.add("opacity-70", "cursor-wait");
    setStatus("Enviando comando Wi-Fi para piscar o LED...", "neutral");

    try {
      const result = await piscarLedWeb();
      if (result.ok) {
        appendLog(`WiFi RX: LED ${result.response}`);
        setStatus(`LED piscou via Wi-Fi (${result.response}) em ${result.elapsedMs} ms.`, "success");
      } else {
        setStatus(`Resposta inesperada: ${result.response}`, "error");
      }
    } catch (error) {
      const msg = (error && error.message) || "Falha ao piscar LED.";
      setStatus(msg, "error");
    } finally {
      ledBtn.disabled = false;
      ledBtn.classList.remove("opacity-70", "cursor-wait");
      updateLocalControls();
    }
  }

  async function handleDetectarR307Click() {
    const btn = document.getElementById("btnDetectarR307");
    if (!btn) return;
    btn.disabled = true;
    btn.classList.add("opacity-70", "cursor-wait");
    setStatus("Verificando sensor R307 via Wi-Fi...", "neutral");

    try {
      const result = await detectarR307Web();
      if (result.detail) {
        appendLog(`R307 /r307/status: ${JSON.stringify(result.detail)}`);
      }
      if (result.ok) {
        appendLog("WiFi RX: R307 FOUND");
        const tpl =
          result.detail && typeof result.detail.templates === "number"
            ? ` · templates=${result.detail.templates}`
            : "";
        setStatus(`R307 encontrado (${result.status}) em ${result.elapsedMs} ms.${tpl}`, "success");
      } else {
        appendLog(`WiFi RX: R307 ${result.status}`);
        setStatus(`R307 nao encontrado (${result.status}). Veja log JSON (rx/tx/baud/hint).`, "error");
      }
    } catch (error) {
      const msg = (error && error.message) || "Falha ao detectar R307.";
      setStatus(msg, "error");
    } finally {
      btn.disabled = false;
      btn.classList.remove("opacity-70", "cursor-wait");
    }
  }

  async function handleTestarDedoR307Click() {
    const btn = document.getElementById("btnTestarDedoR307");
    if (!btn) return;
    btn.disabled = true;
    btn.classList.add("opacity-70", "cursor-wait");
    setStatus("Aguardando dedo no R307 (ate 5 s)...", "neutral");

    try {
      const result = await testarDedoR307Web();
      if (result.detail) {
        appendLog(`R307 /r307/finger: ${JSON.stringify(result.detail)}`);
      }
      if (result.status === "NOT_FOUND") {
        appendLog("WiFi RX: R307 NOT_FOUND");
        setStatus("R307 nao encontrado.", "error");
      } else if (result.finger === "MATCH" && result.ok) {
        const fid =
          result.detail && result.detail.fingerprintId
            ? String(result.detail.fingerprintId)
            : "";
        appendLog(`WiFi RX: digital reconhecida ${fid || "(sem id)"}`);
        setStatus(`Digital reconhecida: ${fid || "ok"} (${result.elapsedMs} ms).`, "success");
      } else if (result.finger === "NONE" || (result.message && result.message.includes("nao conectado"))) {
        appendLog("WiFi RX: dedo nao conectado ao sensor (timeout 5 s).");
        setStatus("Dedo nao conectado ao sensor (espere o aviso e toque no R307).", "neutral");
      } else if (result.finger === "DETECTED" && result.detail && result.detail.registered === false) {
        appendLog("WiFi RX: dedo nao cadastrado.");
        setStatus("Dedo no sensor, mas nao cadastrado no modulo.", "neutral");
      } else if (!result.ok) {
        const m = result.message || result.finger;
        appendLog(`WiFi RX: R307 ${m}`);
        setStatus(String(m || "Resposta inesperada do R307."), "error");
      } else {
        appendLog(`WiFi RX: R307 finger ${result.finger}`);
        setStatus(`Resposta: ${result.message || result.finger}`, "neutral");
      }
    } catch (error) {
      const msg = (error && error.message) || "Falha ao testar dedo no R307.";
      setStatus(msg, "error");
    } finally {
      btn.disabled = false;
      btn.classList.remove("opacity-70", "cursor-wait");
    }
  }

  function init() {
    const esp32UrlInput = document.getElementById("esp32BaseUrl");
    if (esp32UrlInput) {
      const initialBase = getEsp32BaseUrl();
      esp32UrlInput.value = initialBase;
      setEsp32BaseUrl(initialBase);
      esp32UrlInput.addEventListener("change", function () {
        const normalized = setEsp32BaseUrl(esp32UrlInput.value);
        esp32UrlInput.value = normalized;
        appendLog(`URL ESP32 salva: ${normalized || "(vazia)"}`);
      });
    }

    const modeLabel = document.getElementById("modoAtual");
    if (modeLabel) {
      modeLabel.textContent = getPingMode() === "local" ? "Local (Serial)" : "Web";
    }

    const backBtn = document.getElementById("btnVoltar");
    if (backBtn) {
      backBtn.addEventListener("click", function () {
        if (window.history.length > 1) {
          window.history.back();
          return;
        }
        window.location.href = "dash.html";
      });
    }

    const connectBtn = document.getElementById("btnConectarSerial");
    if (connectBtn) connectBtn.addEventListener("click", handleConnectClick);

    const pingBtn = document.getElementById("btnPing");
    if (pingBtn) pingBtn.addEventListener("click", handlePingClick);

    const loraBtn = document.getElementById("btnVerificarLora");
    if (loraBtn) loraBtn.addEventListener("click", handleVerificarLoraClick);

    const ledBtn = document.getElementById("btnPiscarLed");
    if (ledBtn) ledBtn.addEventListener("click", handlePiscarLedClick);

    const detectarR307Btn = document.getElementById("btnDetectarR307");
    if (detectarR307Btn) detectarR307Btn.addEventListener("click", handleDetectarR307Click);

    const testarDedoR307Btn = document.getElementById("btnTestarDedoR307");
    if (testarDedoR307Btn) testarDedoR307Btn.addEventListener("click", handleTestarDedoR307Click);

    const clearLogBtn = document.getElementById("btnLimparLog");
    if (clearLogBtn) {
      clearLogBtn.addEventListener("click", function () {
        const el = document.getElementById("serialLog");
        if (el) el.textContent = "";
      });
    }

    updateLocalControls();
    setStatus("Pronto para teste de ping.", "neutral");
    appendLog("Interface iniciada.");
  }

  init();
})();
