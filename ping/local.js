let serialPort = null;
let reader = null;
let writer = null;

function ensureWebSerialSupport() {
  return "serial" in navigator;
}

async function openPort() {
  if (!ensureWebSerialSupport()) {
    throw new Error("Web Serial nao suportado neste navegador.");
  }

  if (!serialPort) {
    serialPort = await navigator.serial.requestPort();
  }

  if (!serialPort.readable || !serialPort.writable) {
    await serialPort.open({ baudRate: 115200 });
  }

  writer = serialPort.writable.getWriter();
  reader = serialPort.readable.getReader();
}

async function closePort() {
  try {
    if (reader) {
      await reader.cancel();
      reader.releaseLock();
      reader = null;
    }
  } catch (_error) {
    reader = null;
  }

  try {
    if (writer) {
      writer.releaseLock();
      writer = null;
    }
  } catch (_error) {
    writer = null;
  }

  if (serialPort) {
    try {
      await serialPort.close();
    } catch (_error) {
      // Ignora erro de fechamento para manter fluxo simples.
    }
  }

  serialPort = null;
}

async function readLine(timeoutMs) {
  const decoder = new TextDecoder();
  let buffer = "";
  const deadline = Date.now() + timeoutMs;

  while (Date.now() < deadline) {
    const timeoutLeft = deadline - Date.now();
    const readPromise = reader.read();
    const timeoutPromise = new Promise((resolve) =>
      setTimeout(() => resolve({ timedOut: true }), Math.max(10, timeoutLeft))
    );

    const result = await Promise.race([readPromise, timeoutPromise]);
    if (result && result.timedOut) {
      throw new Error("Timeout aguardando resposta do ESP32.");
    }

    const { value, done } = result;
    if (done) {
      throw new Error("Porta serial encerrada.");
    }

    buffer += decoder.decode(value, { stream: true });
    const lineBreakIndex = buffer.indexOf("\n");
    if (lineBreakIndex >= 0) {
      return buffer.slice(0, lineBreakIndex).trim();
    }
  }

  throw new Error("Timeout aguardando resposta do ESP32.");
}

export async function connectLocal() {
  await openPort();
}

export async function disconnectLocal() {
  await closePort();
}

export function isLocalConnected() {
  return !!(serialPort && reader && writer);
}

export async function pingLocal() {
  if (!isLocalConnected()) {
    throw new Error("ESP32 nao conectado. Clique em Conectar Serial.");
  }

  const start = performance.now();
  const encoder = new TextEncoder();
  await writer.write(encoder.encode("PING\n"));
  const response = await readLine(500);
  const elapsedMs = Math.round(performance.now() - start);

  return {
    ok: response.toUpperCase().includes("PONG"),
    response,
    elapsedMs,
  };
}
