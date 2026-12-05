const PING_MODE_KEY = "argusPingMode";

export function getPingMode() {
  const mode = localStorage.getItem(PING_MODE_KEY);
  if (mode === "web" || mode === "local") {
    return mode;
  }

  // Primeira execucao: define local como padrao.
  localStorage.setItem(PING_MODE_KEY, "local");
  return "local";
}

export function setPingMode(mode) {
  const normalized = mode === "web" ? "web" : "local";
  localStorage.setItem(PING_MODE_KEY, normalized);
}
