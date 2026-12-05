(() => {
  const EMPLOYEE_STORAGE_KEY = "argusEmployees";
  const EMPLOYEE_COLLECTION = "employees";
  const ASEPSIA_COLLECTION = "asepsiaEvents";
  const ASEPSIA_STORAGE_KEY = "argusAsepsiaEvents";
  const FINGERPRINT_SLOT_COLLECTION = "fingerprintSlots";
  const DEFAULT_FINGERPRINT_MAX = 200;
  const FIREBASE_APP_NAME = "argus-web";
  const REQUIRED_FIREBASE_KEYS = ["apiKey", "appId", "projectId"];
  const API_BASE_STORAGE_KEY = "argusApiBase";
  const ENROLL_PATH_STORAGE_KEY = "argusEnrollPath";
  const DEBUG_PANEL_ID = "form-debug-log";
  const routes = {
    Dashboard: "dash.html",
    Painel: "dash.html",
    Employees: "funcionario.html",
    Funcionarios: "funcionario.html",
    Events: "eventos.html",
    Eventos: "eventos.html",
    LiveStatus: "livestatus.html",
    "Live Status": "livestatus.html",
    Cadastro: "cadastro.html",
    Testes: "testes.html",
  };

  function pageName() {
    const raw = window.location.pathname.split("/").pop();
    return (raw || "").toLowerCase();
  }

  function readEmployeesFromLocal() {
    try {
      const parsed = JSON.parse(localStorage.getItem(EMPLOYEE_STORAGE_KEY) || "[]");
      return Array.isArray(parsed) ? parsed : [];
    } catch (_error) {
      return [];
    }
  }

  function saveEmployeesToLocal(employees) {
    localStorage.setItem(EMPLOYEE_STORAGE_KEY, JSON.stringify(employees));
  }

  function upsertEmployeeInLocal(employee) {
    const employees = readEmployeesFromLocal();
    const key = `${employee.id || ""}|${employee.createdAt || ""}|${employee.fullName || ""}`;
    const exists = employees.some((item) => `${item.id || ""}|${item.createdAt || ""}|${item.fullName || ""}` === key);
    if (!exists) {
      employees.unshift(employee);
      saveEmployeesToLocal(employees);
    }
  }

  function readFirebaseConfig() {
    const config = window.ARGUS_FIREBASE_CONFIG;
    if (!config || typeof config !== "object") return null;
    if (config.projectId !== "dispenser-e4391") return null;
    const hasRequiredKeys = REQUIRED_FIREBASE_KEYS.every((key) => {
      const value = (config[key] || "").toString().trim();
      return value.length > 0;
    });
    return hasRequiredKeys ? config : null;
  }

  function getFirestoreDb() {
    const config = readFirebaseConfig();
    if (!config || !window.firebase || typeof window.firebase.initializeApp !== "function") {
      return null;
    }

    const matchingApp = window.firebase
      .apps
      .find((app) => app && app.options && app.options.projectId === config.projectId);
    const app = matchingApp || window.firebase.initializeApp(config, FIREBASE_APP_NAME);
    return app.firestore();
  }

  async function readEmployees() {
    const db = getFirestoreDb();
    const localEmployees = readEmployeesFromLocal();
    if (!db) {
      return localEmployees;
    }

    try {
      const snapshot = await db.collection(EMPLOYEE_COLLECTION).limit(200).get();

      const remoteEmployees = snapshot.docs
        .map((doc) => {
          const data = doc.data() || {};
          if (doc.id === "__header__" || doc.id === "_employees_header" || data.kind === "header") return null;
          return {
            id: data.id || doc.id,
            fullName: data.fullName || "",
            professionalId: data.professionalId || "",
            department: data.department || "",
            fingerprintId: data.fingerprintId || data.hardwareTag || "",
            notes: data.notes || "",
            createdAt: data.createdAt || new Date(0).toISOString(),
          };
        })
        .filter(Boolean);
      return remoteEmployees.sort(
        (a, b) => new Date(b.createdAt || 0).getTime() - new Date(a.createdAt || 0).getTime()
      );
    } catch (_error) {
      return localEmployees;
    }
  }

  async function saveEmployee(employee) {
    const db = getFirestoreDb();
    if (!db) {
      upsertEmployeeInLocal(employee);
      return { ok: true, storage: "local", error: "FIRESTORE_UNAVAILABLE" };
    }

    try {
      await db.collection(EMPLOYEE_COLLECTION).add(employee);
      // Espelho local para manter a lista funcionando mesmo se a leitura remota falhar.
      upsertEmployeeInLocal(employee);
      await syncEmployeeFingerToRtdb(employee);
      return { ok: true, storage: "firestore", error: null };
    } catch (error) {
      upsertEmployeeInLocal(employee);
      return {
        ok: false,
        storage: "local",
        error:
          (error && (error.code || error.message)) ||
          "FIRESTORE_WRITE_FAILED",
      };
    }
  }

  function readAsepsiaEventsFromLocal() {
    try {
      const parsed = JSON.parse(localStorage.getItem(ASEPSIA_STORAGE_KEY) || "[]");
      return Array.isArray(parsed) ? parsed : [];
    } catch (_error) {
      return [];
    }
  }

  function saveAsepsiaEventsToLocal(events) {
    localStorage.setItem(ASEPSIA_STORAGE_KEY, JSON.stringify(events));
  }

  function mapAsepsiaEventDoc(doc) {
    const data = doc.data() || {};
    return {
      id: data.id || doc.id,
      type: data.type || "assepsia",
      employeeId: data.employeeId || "",
      fullName: data.fullName || "",
      fingerprintId: (data.fingerprintId || "").toString().trim().toLowerCase(),
      department: data.department || "",
      recordedAt: data.recordedAt || new Date(0).toISOString(),
      source: data.source || "",
    };
  }

  function sortAsepsiaEvents(events) {
    return events
      .slice()
      .sort((a, b) => new Date(b.recordedAt || 0).getTime() - new Date(a.recordedAt || 0).getTime());
  }

  async function readAsepsiaEvents() {
    const db = getFirestoreDb();
    const localEvents = readAsepsiaEventsFromLocal();
    if (!db) {
      return localEvents;
    }
    try {
      const snapshot = await db.collection(ASEPSIA_COLLECTION).limit(500).get();
      const remoteEvents = sortAsepsiaEvents(snapshot.docs.map(mapAsepsiaEventDoc));
      saveAsepsiaEventsToLocal(remoteEvents);
      return remoteEvents;
    } catch (_error) {
      return localEvents;
    }
  }

  function subscribeAsepsiaEvents(onUpdate) {
    const db = getFirestoreDb();
    if (!db) {
      readAsepsiaEvents().then(onUpdate);
      const timer = setInterval(() => {
        readAsepsiaEvents().then(onUpdate);
      }, 12000);
      return () => clearInterval(timer);
    }

    const unsubscribe = db
      .collection(ASEPSIA_COLLECTION)
      .limit(500)
      .onSnapshot(
        (snapshot) => {
          const events = sortAsepsiaEvents(snapshot.docs.map(mapAsepsiaEventDoc));
          saveAsepsiaEventsToLocal(events);
          onUpdate(events);
        },
        () => {
          readAsepsiaEvents().then(onUpdate);
        }
      );

    return unsubscribe;
  }

  function renderDashAsepsiaEvents(events) {
    const now = Date.now();
    const dayMs = 24 * 60 * 60 * 1000;
    const in24h = events.filter((ev) => {
      const t = new Date(ev.recordedAt || 0).getTime();
      return Number.isFinite(t) && now - t <= dayMs;
    });

    const kpi24 = document.getElementById("dash-kpi-assepsia-24h");
    if (kpi24) kpi24.textContent = String(in24h.length);

    const totalEl = document.getElementById("dash-asepsia-total-all");
    if (totalEl) totalEl.textContent = String(events.length);

    const tbody = document.getElementById("dash-asepsia-tbody");
    const emptyEl = document.getElementById("dash-asepsia-empty");
    if (tbody) {
      const rows = events.slice(0, 15).map((ev) => {
        const when = ev.recordedAt ? new Date(ev.recordedAt).toLocaleString("pt-BR") : "-";
        return `
          <tr class="hover:bg-slate-50/50 dark:hover:bg-slate-800/30">
            <td class="py-3 px-4 font-data-mono text-xs">${when}</td>
            <td class="py-3 px-4 font-semibold">${ev.fullName || "-"}</td>
            <td class="py-3 px-4 text-on-surface-variant">${ev.department || "-"}</td>
            <td class="py-3 px-4 font-data-mono text-xs">${ev.fingerprintId || "-"}</td>
            <td class="py-3 px-4 text-on-surface-variant">${ev.source || "-"}</td>
          </tr>`;
      });
      tbody.innerHTML = rows.length ? rows.join("") : "";
    }
    if (emptyEl) {
      emptyEl.classList.toggle("hidden", events.length > 0);
    }
  }

  function renderEventosAsepsiaTable(events) {
    const tbody = document.querySelector("tbody.divide-y");
    if (!tbody) return;
    if (!events.length) {
      tbody.innerHTML = `
        <tr>
          <td colspan="6" class="px-8 py-8 text-sm text-on-surface-variant">
            Nenhum evento registrado no banco.
          </td>
        </tr>`;
      return;
    }
    tbody.innerHTML = events
      .slice(0, 100)
      .map((ev) => {
        const when = ev.recordedAt ? new Date(ev.recordedAt).toLocaleString("pt-BR") : "-";
        const ok = ev.type === "assepsia";
        return `
          <tr class="hover:bg-blue-50/20 transition-colors group">
            <td class="px-8 py-5">
              <div class="flex flex-col">
                <span class="font-data-mono text-data-mono text-on-surface">${when}</span>
                <span class="text-[10px] text-slate-400 uppercase tracking-tighter">ID do Evento: ${ev.id || "-"}</span>
              </div>
            </td>
            <td class="px-6 py-5"><span class="font-semibold text-sm">${ev.fullName || "-"}</span></td>
            <td class="px-6 py-5"><span class="text-sm font-medium">${ev.department || "-"}</span></td>
            <td class="px-6 py-5">
              <div class="flex items-center gap-2 px-3 py-1.5 rounded-full bg-surface-container text-on-surface-variant w-fit">
                <span class="material-symbols-outlined text-sm">fingerprint</span>
                <span class="text-xs font-bold uppercase tracking-wide">${ev.fingerprintId || "-"}</span>
              </div>
            </td>
            <td class="px-6 py-5">
              <div class="flex items-center gap-2 ${ok ? "text-secondary" : "text-error"}">
                <span class="material-symbols-outlined text-xl" style="font-variation-settings: 'FILL' 1;">
                  ${ok ? "check_circle" : "error"}
                </span>
                <span class="text-sm font-bold uppercase tracking-wider">${ok ? "Sucesso" : "Falha"}</span>
              </div>
            </td>
            <td class="px-8 py-5 text-right">
              <span class="text-xs font-data-mono text-slate-400">${ev.source || "-"}</span>
            </td>
          </tr>`;
      })
      .join("");
  }

  async function saveAsepsiaEvent(event) {
    const db = getFirestoreDb();
    const localEvents = readAsepsiaEventsFromLocal();
    const nextLocal = [event, ...localEvents].slice(0, 500);
    saveAsepsiaEventsToLocal(nextLocal);

    if (!db) {
      return { ok: true, storage: "local", error: null };
    }
    try {
      await db.collection(ASEPSIA_COLLECTION).add(event);
      return { ok: true, storage: "firestore", error: null };
    } catch (error) {
      return {
        ok: false,
        storage: "local",
        error: (error && (error.code || error.message)) || "FIRESTORE_WRITE_FAILED",
      };
    }
  }

  async function findEmployeeByFingerprintId(fingerprintId) {
    const normalized = (fingerprintId || "").toString().trim().toLowerCase();
    if (!normalized) return null;
    const employees = await readEmployees();
    return employees.find((e) => (e.fingerprintId || "").toString().trim().toLowerCase() === normalized) || null;
  }

  /**
   * Classifica o ACK do firmware para R503_FINGER / R307_FINGER (hardware / modulo).
   * @returns {{ type: string, tone: string, text: string, fingerprintId: string }}
   */
  function classifyFpFingerAck(ack) {
    if (!ack || typeof ack !== "object") {
      return { type: "unknown", tone: "error", text: "Resposta do modulo invalida.", fingerprintId: "" };
    }
    const msgRaw = String(ack.message || "").trim();
    const msg = msgRaw.toUpperCase();
    const finger = String(ack.r503Finger || ack.r307Finger || "").toUpperCase();
    const detail = String(ack.detail || "");
    const hint = String(ack.hint || "").trim();
    const fid =
      ack.fingerprintId != null && ack.fingerprintId !== ""
        ? String(ack.fingerprintId).trim().toLowerCase()
        : "";

    if (msg === "TOKEN_INVALID") {
      return { type: "token_invalid", tone: "error", text: "Token invalido — o ESP rejeitou o comando.", fingerprintId: "" };
    }

    const looksPtNaoCadastrado =
      (msg.includes("DEDO") || msg.includes("DIGITAL")) &&
      msg.includes("NAO") &&
      (msg.includes("CADASTRAD") || msg.includes("CADASTRADA"));

    if (ack.ok === true && fid) {
      return {
        type: "match",
        tone: "ok",
        text: `Digital reconhecida no modulo. ID: ${fid}`,
        fingerprintId: fid,
      };
    }

    if (msg === "SENSOR_NOT_FOUND") {
      return {
        type: "sensor_not_found",
        tone: "warn",
        text:
          hint ||
          "Modulo biometrico nao respondeu (sensor nao detetado / handshake falhou). Verifique UART, GND comum e alimentacao 3V3 do R503.",
        fingerprintId: "",
      };
    }

    if (msg === "DEDO_NAO_CONECTADO" || finger === "NONE") {
      return {
        type: "no_finger",
        tone: "warn",
        text: hint || "Nenhum dedo detetado no sensor no tempo limite.",
        fingerprintId: "",
      };
    }

    if (msg === "IMAGE2TZ_FAILED" || msg === "IMAGE_ERROR") {
      return { type: "image_fail", tone: "warn", text: "Imagem da digital fraca ou ilegivel.", fingerprintId: "" };
    }

    if (msg === "R503_FINGER_ERROR" || msg === "R307_FINGER_ERROR") {
      if (detail.indexOf("SEARCH_") === 0) {
        if (detail.indexOf("PACKET") >= 0 || detail.indexOf("TIMEOUT") >= 0) {
          return {
            type: "uart_glitch",
            tone: "warn",
            text: "Erro temporario na leitura (UART). Retire o dedo, aguarde e tente de novo.",
            fingerprintId: "",
          };
        }
        return {
          type: "search_fail",
          tone: "warn",
          text: "Falha na busca no modulo: " + detail.replace(/^SEARCH_/, "") + ".",
          fingerprintId: "",
        };
      }
      return {
        type: "fp_error",
        tone: "error",
        text: hint || "Erro no leitor: " + (detail || msgRaw || "desconhecido"),
        fingerprintId: "",
      };
    }

    if (msg === "DEDO_NAO_CADASTRADO" || looksPtNaoCadastrado || (finger === "DETECTED" && ack.ok === false)) {
      return {
        type: "no_register",
        tone: "warn",
        text: "Dedo detetado no sensor, mas esta digital nao esta cadastrada no modulo R503.",
        fingerprintId: "",
      };
    }

    if (hint) {
      return { type: "hint", tone: "neutral", text: hint, fingerprintId: "" };
    }

    return {
      type: "unknown",
      tone: ack.ok ? "neutral" : "error",
      text: msgRaw ? `Resposta: ${msgRaw}` : "Resposta nao reconhecida.",
      fingerprintId: fid,
    };
  }

  async function summarizeFingerprintReadForUi(ack) {
    const hardware = classifyFpFingerAck(ack);
    const fp = (hardware.fingerprintId || "").toString().trim().toLowerCase();
    let inDatabase = false;
    let employee = null;
    if (hardware.type === "match" && fp) {
      employee = await findEmployeeByFingerprintId(fp);
      inDatabase = !!employee;
    }
    const lines = [hardware.text];
    if (hardware.type === "match") {
      lines.push(
        inDatabase
          ? `Firestore: ID ${fp} ja cadastrado — ${employee.fullName || "?"} (${employee.department || "-"}).`
          : `Firestore: ID ${fp} nao tem funcionario. Conclua o cadastro em cadastro.html (gravar funcionario no banco).`
      );
    } else if (hardware.type === "no_register") {
      lines.push("Firestore: nao aplicavel — a digital ainda nao existe no modulo.");
    } else if (hardware.type === "no_finger") {
      lines.push("Firestore: nao consultado — nao houve digital valida no sensor.");
    } else if (hardware.type === "sensor_not_found") {
      lines.push("Firestore: nao consultado — modulo ou UART sem resposta util.");
    }
    const displayText = lines.join(" ");
    return { hardware, inDatabase, employee, lines, displayText };
  }

  async function runRemoteFpFinger() {
    try {
      const sent = await sendFirebaseCommand("R503_FINGER");
      const ack = await waitFirebaseAck({
        dbUrl: sent.dbUrl,
        deviceId: sent.deviceId,
        commandId: sent.commandId,
        commandName: "R503_FINGER",
        alternateCommandNames: ["R307_FINGER"],
        timeoutMs: 32000,
      });
      return { ok: true, sent, ack, error: null };
    } catch (error) {
      const message = error && error.message ? error.message : String(error);
      return { ok: false, sent: null, ack: null, error: message };
    }
  }

  async function recordAssepsiaFromFingerprint(fingerprintId, source) {
    const fp = (fingerprintId || "").toString().trim().toLowerCase();
    if (!fp) {
      return { ok: false, message: "Digital nao identificada." };
    }
    const employee = await findEmployeeByFingerprintId(fp);
    if (!employee) {
      return {
        ok: false,
        message: `Digital ${fp} reconhecida no leitor, mas nenhum funcionario com esse ID esta no banco. Cadastre o profissional primeiro.`,
      };
    }
    const event = {
      id: `ASP-${Date.now().toString(36)}`,
      type: "assepsia",
      employeeId: employee.id || "",
      fullName: employee.fullName || "",
      fingerprintId: fp,
      department: employee.department || "",
      recordedAt: new Date().toISOString(),
      source: source || "leitor",
    };
    await saveAsepsiaEvent(event);
    return { ok: true, message: `Assepsia registrada para ${employee.fullName}.`, event };
  }

  function buildDefaultFingerprintSlots() {
    return Array.from({ length: DEFAULT_FINGERPRINT_MAX }, (_value, index) => `fingerid${index + 1}`);
  }

  async function readFingerprintSlots() {
    const db = getFirestoreDb();
    if (!db) {
      return buildDefaultFingerprintSlots();
    }

    try {
      const snapshot = await db.collection(FINGERPRINT_SLOT_COLLECTION).orderBy("number", "asc").get();
      const slots = snapshot.docs
        .map((doc) => {
          const data = doc.data() || {};
          if (typeof data.number === "number" && Number.isFinite(data.number) && data.number > 0) {
            return `fingerid${Math.floor(data.number)}`;
          }
          const slotId = (data.id || data.fingerprintId || doc.id || "").toString().trim().toLowerCase();
          if (!slotId) return "";
          return slotId.startsWith("fingerid") ? slotId : "";
        })
        .filter(Boolean);
      return slots.length ? slots : buildDefaultFingerprintSlots();
    } catch (_error) {
      return buildDefaultFingerprintSlots();
    }
  }

  async function readAvailableFingerprintIds() {
    const [employees, slots] = await Promise.all([readEmployees(), readFingerprintSlots()]);
    const usedSet = new Set(
      employees
        .map((employee) => (employee.fingerprintId || "").toString().trim().toLowerCase())
        .filter(Boolean)
    );
    return slots.filter((slot) => !usedSet.has(slot.toLowerCase()));
  }

  async function readRegisteredFingerprintIds() {
    const employees = await readEmployees();
    const ids = Array.from(
      new Set(
        employees
          .map((employee) => (employee.fingerprintId || "").toString().trim().toLowerCase())
          .filter(Boolean)
      )
    );
    return ids.sort((a, b) => a.localeCompare(b));
  }

  async function clearCollectionDocs(db, collectionName) {
    let deleted = 0;
    for (;;) {
      const snapshot = await db.collection(collectionName).limit(200).get();
      if (snapshot.empty) break;
      const batch = db.batch();
      snapshot.docs.forEach((doc) => {
        batch.delete(doc.ref);
      });
      await batch.commit();
      deleted += snapshot.docs.length;
      if (snapshot.docs.length < 200) break;
    }
    return deleted;
  }

  async function clearAllAsepsiaEvents() {
    let remoteDeleted = 0;
    let remoteError = null;
    const db = getFirestoreDb();
    if (db) {
      try {
        remoteDeleted = await clearCollectionDocs(db, ASEPSIA_COLLECTION);
      } catch (error) {
        remoteError = (error && (error.code || error.message)) || "FIRESTORE_CLEAR_EVENTS_FAILED";
      }
    }
    saveAsepsiaEventsToLocal([]);
    return {
      ok: !remoteError,
      remote: { eventsDeleted: remoteDeleted, error: remoteError },
      local: { eventsDeleted: true },
      message: remoteError
        ? `Falha ao apagar eventos: ${remoteError}`
        : `${remoteDeleted} evento(s) apagado(s) no Firestore.`,
    };
  }

  async function clearAllData() {
    let remoteEmployeesDeleted = 0;
    let remoteEventsDeleted = 0;
    let remoteError = null;

    const db = getFirestoreDb();
    if (db) {
      try {
        remoteEmployeesDeleted = await clearCollectionDocs(db, EMPLOYEE_COLLECTION);
        remoteEventsDeleted = await clearCollectionDocs(db, ASEPSIA_COLLECTION);
      } catch (error) {
        remoteError = (error && (error.code || error.message)) || "FIRESTORE_CLEAR_FAILED";
      }
    }

    saveEmployeesToLocal([]);
    saveAsepsiaEventsToLocal([]);

    return {
      ok: !remoteError,
      remote: {
        employeesDeleted: remoteEmployeesDeleted,
        eventsDeleted: remoteEventsDeleted,
        error: remoteError,
      },
      local: {
        employeesDeleted: true,
        eventsDeleted: true,
      },
    };
  }

  async function clearUsersAndIdsKeepHeaders() {
    let remoteDeleted = 0;
    let remoteError = null;
    const db = getFirestoreDb();

    function isHeaderDoc(doc) {
      const data = doc.data() || {};
      return doc.id === "__header__" || doc.id === "_employees_header" || data.kind === "header";
    }

    if (db) {
      try {
        for (;;) {
          const snapshot = await db.collection(EMPLOYEE_COLLECTION).limit(200).get();
          if (snapshot.empty) break;

          const toDelete = snapshot.docs.filter((doc) => !isHeaderDoc(doc));
          if (!toDelete.length) break;

          const batch = db.batch();
          toDelete.forEach((doc) => batch.delete(doc.ref));
          await batch.commit();
          remoteDeleted += toDelete.length;

          if (snapshot.docs.length < 200) break;
        }
      } catch (error) {
        const code = error && error.code ? String(error.code) : "";
        const message = error && error.message ? String(error.message) : "";
        remoteError = message || code || "FIRESTORE_CLEAR_USERS_FAILED";
      }
    }

    saveEmployeesToLocal([]);

    try {
      await clearEmployeesFingerMapRtdb();
    } catch (_error) {}

    return {
      ok: !remoteError,
      remote: {
        employeesDeleted: remoteDeleted,
        error: remoteError,
      },
      local: {
        employeesDeleted: true,
      },
    };
  }

  async function clearModuleFingerprintsViaFirebase() {
    try {
      const sent = await sendFirebaseCommand("R503_CLEAR_ALL");
      const ack = await waitFirebaseAck({
        dbUrl: sent.dbUrl,
        deviceId: sent.deviceId,
        commandId: sent.commandId,
        commandName: "R503_CLEAR_ALL",
        alternateCommandNames: ["R307_CLEAR_ALL", "FINGERPRINT_CLEAR_ALL"],
        timeoutMs: 20000,
      });
      if (!ack) {
        return { ok: false, message: "Timeout aguardando ACK R503_CLEAR_ALL no modulo." };
      }
      if (ack.ok && ack.message === "CLEAR_ALL_OK") {
        return { ok: true, message: "Digitais apagadas no modulo R503." };
      }
      if (ack.message === "SENSOR_NOT_FOUND") {
        return { ok: false, message: "Sensor R503 nao encontrado ao apagar digitais." };
      }
      if (ack.message === "COMANDO_NAO_SUPORTADO") {
        return {
          ok: false,
          message: "Firmware do ESP nao suporta R503_CLEAR_ALL. Grave wifi.ino atualizado no ESP32.",
        };
      }
      return { ok: false, message: `Falha ao apagar modulo: ${ack.message || ack.detail || "desconhecido"}.` };
    } catch (error) {
      const message = error && error.message ? error.message : String(error);
      return { ok: false, message };
    }
  }

  async function clearUsersAndModuleFingerprints() {
    const module = await clearModuleFingerprintsViaFirebase();
    const users = await clearUsersAndIdsKeepHeaders();
    const parts = [];
    if (module.ok) parts.push(module.message);
    else parts.push(`Modulo: ${module.message}`);
    if (users.ok) {
      parts.push(`Firestore: ${users.remote.employeesDeleted} usuario(s) removido(s).`);
    } else {
      parts.push(`Firestore: ${users.remote.error || "falha ao apagar usuarios"}.`);
    }
    return {
      ok: module.ok && users.ok,
      partial: module.ok || users.ok,
      module,
      users,
      message: parts.join(" "),
    };
  }

  function normalizeNavLinks() {
    document.querySelectorAll("a").forEach((link) => {
      const label = (link.textContent || "").trim();
      Object.entries(routes).forEach(([name, file]) => {
        if (label.includes(name)) {
          link.setAttribute("href", file);
        }
      });
    });
  }

  function actionAlert(message) {
    window.alert(message);
  }

  function ensureDebugPanel() {
    const statusEl = document.getElementById("form-status");
    if (!statusEl) return null;
    let debugEl = document.getElementById(DEBUG_PANEL_ID);
    if (debugEl) return debugEl;
    debugEl = document.createElement("pre");
    debugEl.id = DEBUG_PANEL_ID;
    debugEl.className =
      "mt-3 text-[11px] bg-slate-900 text-slate-100 rounded-lg p-3 max-h-56 overflow-auto whitespace-pre-wrap";
    debugEl.textContent = "Debug: aguardando acao...";
    statusEl.insertAdjacentElement("afterend", debugEl);
    return debugEl;
  }

  function resolveFingerprintEnrollUrl() {
    const storedPath = localStorage.getItem(ENROLL_PATH_STORAGE_KEY) || "";
    const enrollPath = (storedPath || window.ARGUS_ENROLL_PATH || "/api/fingerprint/enroll").toString().trim() || "/api/fingerprint/enroll";
    const normalizedPath = enrollPath.startsWith("/") ? enrollPath : `/${enrollPath}`;
    const storedBase = localStorage.getItem(API_BASE_STORAGE_KEY) || "";
    // Prioriza base fixa da pagina (ex.: ESP32 via Wi-Fi) para evitar sobrescrita por valor antigo salvo no navegador.
    const explicitBase = (window.ARGUS_API_BASE || storedBase || "").toString().trim();
    if (explicitBase) {
      const normalized = explicitBase.replace(/\/+$/, "");
      return `${normalized}${normalizedPath}`;
    }

    return normalizedPath;
  }

  function normalizeDbUrl(value) {
    return String(value || "").trim().replace(/\/+$/, "");
  }

  function getRtdConnection() {
    const cfg = window.ARGUS_FIREBASE_CONFIG || {};
    const dbUrl = normalizeDbUrl(cfg.databaseURL || cfg.databaseUrl || "");
    const deviceId = String(cfg.rtdDeviceId || window.ARGUS_RTD_DEVICE_ID || "esp32-01").trim();
    const token = String(cfg.rtdCommandToken || window.ARGUS_RTD_COMMAND_TOKEN || "").trim();
    return { dbUrl, deviceId, token };
  }

  function assertRtdConfigured() {
    const { dbUrl, deviceId, token } = getRtdConnection();
    const missing = [];
    if (!dbUrl) missing.push("databaseURL");
    if (!deviceId) missing.push("rtdDeviceId");
    if (!token) missing.push("rtdCommandToken");
    if (missing.length) {
      throw new Error(
        `RTDB incompleto (falta: ${missing.join(", ")}). Recarregue com Ctrl+F5. Confira firebase-config.js.`
      );
    }
    return { dbUrl, deviceId, token };
  }

  async function fetchEnrollProgress() {
    const { dbUrl, deviceId } = getRtdConnection();
    if (!dbUrl || !deviceId) return null;
    const url = buildRtdPath(dbUrl, deviceId, "status/enrollProgress");
    const response = await fetch(url, { method: "GET", cache: "no-store" });
    const raw = await response.text().catch(() => "");
    if (!response.ok || !raw || raw === "null") return null;
    try {
      return JSON.parse(raw);
    } catch (_error) {
      return null;
    }
  }

  function watchEnrollProgress(onUpdate, intervalMs) {
    const ms = intervalMs || 350;
    const timer = setInterval(async () => {
      try {
        const data = await fetchEnrollProgress();
        if (data) onUpdate(data);
      } catch (_error) {}
    }, ms);
    return () => clearInterval(timer);
  }

  const ENROLL_VISUAL = {
    START: { tone: "place", title: "Cadastro iniciado", icon: "fingerprint" },
    PLACE: { tone: "place", title: "COLOQUE O DEDO", icon: "fingerprint" },
    RETRY: { tone: "retry", title: "Ajuste o dedo", icon: "warning" },
    CAPTURE_OK: { tone: "ok", title: "Leitura OK!", icon: "check_circle" },
    LIFT: { tone: "lift", title: "RETIRE O DEDO", icon: "back_hand" },
    LIFT_OK: { tone: "lift-ok", title: "Dedo retirado", icon: "done" },
    MERGE: { tone: "process", title: "Processando…", icon: "sync" },
    SAVE: { tone: "process", title: "Gravando…", icon: "save" },
    DONE: { tone: "done", title: "Digital cadastrada!", icon: "celebration" },
    ERROR: { tone: "error", title: "Erro no cadastro", icon: "error" },
  };

  function updateEnrollVisualOverlay(data) {
    const overlay = document.getElementById("enroll-overlay");
    const titleEl = document.getElementById("enroll-overlay-title");
    const msgEl = document.getElementById("enroll-overlay-message");
    const iconEl = document.getElementById("enroll-overlay-icon");
    const attemptEl = document.getElementById("enroll-overlay-attempt");
    const panelEl = document.getElementById("enroll-overlay-panel");
    if (!overlay || !titleEl || !msgEl) return;

    const step = String(data?.step || "").toUpperCase();
    const cfg = ENROLL_VISUAL[step] || ENROLL_VISUAL.PLACE;
    const message = String(data?.message || "").trim();

    overlay.classList.remove("hidden");
    overlay.setAttribute("aria-hidden", "false");

    if (panelEl) {
      panelEl.className =
        "enroll-panel enroll-tone-" +
        cfg.tone +
        (step === "LIFT" || step === "PLACE" ? " enroll-panel-pulse" : "");
    }
    if (iconEl) iconEl.textContent = cfg.icon;
    titleEl.textContent = cfg.title;
    msgEl.textContent = message || "Siga as instrucoes no sensor R503.";

    if (attemptEl) {
      const attempt = Number(data?.attempt || 0);
      const max = Number(data?.maxAttempts || 0);
      const slot = Number(data?.slot || 0);
      if (slot > 0 && max === 6 && attempt === 0) {
        attemptEl.textContent = `Leitura ${slot}/${max}`;
        attemptEl.classList.remove("hidden");
      } else if (attempt > 0 && max > 0) {
        attemptEl.textContent = slot > 0 ? `Leitura ${slot} · tentativa ${attempt}/${max}` : `Tentativa ${attempt}/${max}`;
        attemptEl.classList.remove("hidden");
      } else {
        attemptEl.textContent = "";
        attemptEl.classList.add("hidden");
      }
    }
  }

  function hideEnrollVisualOverlay() {
    const overlay = document.getElementById("enroll-overlay");
    if (!overlay) return;
    overlay.classList.add("hidden");
    overlay.setAttribute("aria-hidden", "true");
  }

  function buildRtdPath(dbUrl, deviceId, suffix) {
    return `${normalizeDbUrl(dbUrl)}/devices/${encodeURIComponent(deviceId)}/${suffix}.json`;
  }

  function buildArgusRtdPath(dbUrl, suffix) {
    return `${normalizeDbUrl(dbUrl)}/argus/${suffix}.json`;
  }

  async function syncEmployeeFingerToRtdb(employee) {
    const { dbUrl } = getRtdConnection();
    if (!dbUrl || !employee) return;
    const fp = (employee.fingerprintId || "").toString().trim().toLowerCase();
    if (!fp) return;
    const url = buildArgusRtdPath(dbUrl, `employeesByFinger/${encodeURIComponent(fp)}`);
    const payload = {
      employeeId: employee.id || "",
      fullName: employee.fullName || "",
      department: employee.department || "",
      updatedAt: new Date().toISOString(),
    };
    await fetch(url, {
      method: "PUT",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(payload),
    });
  }

  async function clearEmployeesFingerMapRtdb() {
    const { dbUrl } = getRtdConnection();
    if (!dbUrl) return;
    const url = buildArgusRtdPath(dbUrl, "employeesByFinger");
    await fetch(url, { method: "DELETE" });
  }

  async function syncAllEmployeesFingerMap() {
    const { dbUrl } = getRtdConnection();
    if (!dbUrl) return;
    try {
      const employees = await readEmployees();
      const map = {};
      employees.forEach((emp) => {
        const fp = (emp.fingerprintId || "").toString().trim().toLowerCase();
        if (!fp) return;
        map[fp] = {
          employeeId: emp.id || "",
          fullName: emp.fullName || "",
          department: emp.department || "",
          updatedAt: new Date().toISOString(),
        };
      });
      const url = buildArgusRtdPath(dbUrl, "employeesByFinger");
      await fetch(url, {
        method: "PUT",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify(map),
      });
    } catch (_error) {}
  }

  async function sendFirebaseCommand(commandName, payloadExtra) {
    const { dbUrl, deviceId, token } = assertRtdConfigured();
    const commandId = `cad-${Date.now()}`;
    const url = buildRtdPath(dbUrl, deviceId, "commands/latest");
    const payload = Object.assign(
      {
        id: commandId,
        command: commandName,
        token,
        createdAt: Date.now(),
      },
      payloadExtra || {}
    );
    const response = await fetch(url, {
      method: "PUT",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(payload),
    });
    if (!response.ok) {
      throw new Error(`Falha ao enviar comando Firebase. HTTP ${response.status}`);
    }
    return { dbUrl, deviceId, commandId };
  }

  async function waitFirebaseAck(opts) {
    const { dbUrl, deviceId, commandId, commandName, timeoutMs } = opts;
    const url = buildRtdPath(dbUrl, deviceId, "status/lastAck");
    const wantCmds = new Set([String(commandName || "").toUpperCase()]);
    (opts.alternateCommandNames || []).forEach((name) => wantCmds.add(String(name || "").toUpperCase()));
    const deadline = Date.now() + (timeoutMs || 32000);
    while (Date.now() < deadline) {
      const response = await fetch(url, { method: "GET", cache: "no-store" });
      const raw = await response.text().catch(() => "");
      if (response.ok && raw && raw !== "null") {
        try {
          const ack = JSON.parse(raw);
          const ackCmd = String(ack.command || "").trim().toUpperCase();
          if (ack.commandId === commandId && wantCmds.has(ackCmd)) {
            return ack;
          }
        } catch (_error) {}
      }
      await new Promise((resolve) => setTimeout(resolve, 280));
    }
    return null;
  }

  async function fetchLastFinger() {
    const { dbUrl, deviceId } = getRtdConnection();
    if (!dbUrl || !deviceId) return null;
    const url = buildRtdPath(dbUrl, deviceId, "status/lastFinger");
    const response = await fetch(url, { method: "GET", cache: "no-store" });
    const raw = await response.text().catch(() => "");
    if (!response.ok || !raw || raw === "null") return null;
    try {
      return JSON.parse(raw);
    } catch (_error) {
      return null;
    }
  }

  function startLiveFingerprintMonitor(options) {
    const intervalMs = (options && options.intervalMs) || 750;
    const onMatch = (options && options.onMatch) || (async () => {});
    const onError = (options && options.onError) || (() => {});
    let lastTs = 0;
    let lastFp = "";
    let lastFpWallMs = 0;
    let stopped = false;

    async function bootstrap() {
      try {
        const initial = await fetchLastFinger();
        if (initial && initial.ts != null) {
          lastTs = Number(initial.ts) || 0;
        }
      } catch (_error) {}
    }

    const timer = setInterval(async () => {
      if (stopped) return;
      try {
        const data = await fetchLastFinger();
        if (!data || !data.fingerprintId) return;
        const ts = Number(data.ts || 0);
        const fp = String(data.fingerprintId || "")
          .trim()
          .toLowerCase();
        if (!fp) return;
        if (ts && ts <= lastTs) return;
        const now = Date.now();
        if (fp === lastFp && now - lastFpWallMs < 4000) {
          if (ts) lastTs = ts;
          return;
        }
        lastTs = ts || lastTs;
        lastFp = fp;
        lastFpWallMs = now;
        await onMatch(data);
      } catch (error) {
        onError(error);
      }
    }, intervalMs);

    bootstrap();

    return {
      stop() {
        stopped = true;
        clearInterval(timer);
      },
    };
  }

  function setupCommonButtons() {
    const buttons = Array.from(document.querySelectorAll("button"));
    buttons.forEach((button) => {
      const label = (button.textContent || "").replace(/\s+/g, " ").trim();
      if (!label) return;

      const isAddProfessionalNavButton =
        button.id === "add-professional-btn" ||
        label.includes("Add Professional") ||
        label.includes("Adicionar Profissional");

      if (isAddProfessionalNavButton) {
        button.addEventListener("click", () => {
          window.location.href = "cadastro.html";
        });
      }

      if (label.includes("View Profile") || label.includes("Ver Perfil")) {
        button.addEventListener("click", () => {
          window.location.href = "funcionario.html";
        });
      }

      if (label.includes("Download Full Report") || label.includes("Baixar Relatorio Completo")) {
        button.addEventListener("click", () => {
          actionAlert("Relatorio completo sera disponibilizado na proxima etapa.");
        });
      }

      if (label.includes("Export PDF") || label.includes("Excel Report") || label.includes("Exportar PDF") || label.includes("Relatorio Excel")) {
        button.addEventListener("click", () => {
          actionAlert("Exportacao preparada: conecte com backend no proximo passo.");
        });
      }

      if (
        label.includes("Investigate") ||
        label.includes("Review Clip") ||
        label.includes("Dismiss") ||
        label.includes("Investigar") ||
        label.includes("Revisar Clipe") ||
        label.includes("Descartar")
      ) {
        button.addEventListener("click", () => {
          actionAlert(`Acao registrada: ${label}`);
        });
      }
    });
  }

  async function setupCadastroPage() {
    if (pageName() !== "cadastro.html") return;

    const form = document.getElementById("employee-form");
    if (!form) return;
    form.setAttribute("novalidate", "novalidate");

    const status = document.getElementById("form-status");
    const debugPanel = ensureDebugPanel();
    const photoButton = document.getElementById("photo-select-btn");
    const fileInput = document.getElementById("photo-input");
    const refreshFingerprintsButton = document.getElementById("refresh-fingerprint-btn");
    const fingerprintSelect = document.getElementById("fingerprintId");
    const registerFingerprintButton = document.getElementById("register-fingerprint-btn");
    const submitEmployeeButton = document.getElementById("submit-employee-btn");
    const cancelButton = document.getElementById("cancel-btn");
    let enrolledFingerprintId = "";
    let enrollFirebaseBusy = false;

    const setStatus = (message, tone = "neutral") => {
      if (!status) return;
      const toneClass = {
        neutral: "text-on-surface-variant",
        success: "text-secondary",
        error: "text-error",
      }[tone] || "text-on-surface-variant";
      status.textContent = message;
      status.className = `text-xs mt-3 ${toneClass}`;
    };

    const debugLines = [];
    const pushDebug = (message) => {
      const timestamp = new Date().toLocaleTimeString("pt-BR");
      const line = `[${timestamp}] ${message}`;
      debugLines.push(line);
      if (debugLines.length > 80) debugLines.shift();
      if (debugPanel) {
        debugPanel.textContent = debugLines.join("\n");
      }
      console.info(`[argus-debug] ${message}`);
    };

    const requiredFieldIds = ["fullName", "professionalId", "department", "fingerprintId"];
    const getMissingRequiredFields = () =>
      requiredFieldIds.filter((fieldId) => {
        const el = document.getElementById(fieldId);
        return !el || !el.value || !el.value.toString().trim();
      });

    const setEmployeeSubmitEnabled = (enabled) => {
      if (!submitEmployeeButton) return;
      submitEmployeeButton.disabled = !enabled;
    };

    const setRegisterFingerprintEnabled = (enabled) => {
      if (!registerFingerprintButton) return;
      registerFingerprintButton.disabled = !enabled;
      registerFingerprintButton.classList.toggle("opacity-40", !enabled);
      registerFingerprintButton.classList.toggle("cursor-not-allowed", !enabled);
    };

    const refreshRegisterFingerprintAvailability = (quiet = false) => {
      const missing = getMissingRequiredFields();
      const enabled = missing.length === 0;
      setRegisterFingerprintEnabled(enabled);
      if (!enabled && !quiet) {
        setStatus(`Preencha os campos obrigatorios para cadastrar digital: ${missing.join(", ")}`, "error");
      }
      return enabled;
    };

    const showRuntimeHint = () => {
      const originText = window.location.origin || "file://";
      const dbOn = !!getFirestoreDb();
      pushDebug(`Runtime: origem=${originText} firebase=${dbOn ? "on" : "off"} enroll=${resolveFingerprintEnrollUrl()}`);
    };

    const formatDbError = (errorText) => {
      const value = (errorText || "").toString();
      if (value.includes("permission-denied")) {
        return "Sem permissao no Firestore (rules).";
      }
      if (value.includes("unavailable")) {
        return "Firestore indisponivel no momento.";
      }
      if (value.includes("network-request-failed")) {
        return "Falha de rede ao salvar no Firestore.";
      }
      if (value.includes("FIRESTORE_UNAVAILABLE")) {
        return "Firebase nao inicializado na pagina.";
      }
      return value || "Falha ao salvar no Firestore.";
    };

    async function enrollFingerprintOnModule(payload) {
      const desiredFp = (payload?.fingerprintId || "").toString().trim().toLowerCase();
      try {
        const sent = await sendFirebaseCommand("R503_ENROLL", { fingerprintId: desiredFp });
        const ack = await waitFirebaseAck({
          dbUrl: sent.dbUrl,
          deviceId: sent.deviceId,
          commandId: sent.commandId,
          commandName: "R503_ENROLL",
          alternateCommandNames: ["R307_ENROLL"],
          timeoutMs: 360000,
        });
        if (!ack) {
          return {
            ok: false,
            message:
              "Timeout aguardando R503_ENROLL. Coloque o dedo no sensor quando solicitado (6 leituras) e tente de novo.",
          };
        }
        if (ack.ok && (ack.message === "ENROLL_OK" || ack.r503Enroll === "OK" || ack.r307Enroll === "OK")) {
          const ackFp = (ack.fingerprintId || desiredFp || "").toString().trim().toLowerCase();
          return { ok: true, message: `Digital ${ackFp || desiredFp} cadastrada no modulo R503.` };
        }
        if (ack.message === "SENSOR_NOT_FOUND") {
          return { ok: false, message: "Sensor R503 nao encontrado. Verifique cabo UART e alimentacao do ESP32." };
        }
        if (ack.message === "INVALID_FINGERPRINT_ID") {
          return { ok: false, message: "ID de digital invalido (use fingerid1, fingerid2, …)." };
        }
        if (ack.message === "ENROLL_FAILED") {
          return {
            ok: false,
            message: `Falha no R503 ao gravar digital (${ack.detail || "erro desconhecido"}). Limpe o dedo e tente de novo.`,
          };
        }
        if (ack.message === "COMANDO_NAO_SUPORTADO") {
          return { ok: false, message: "Firmware do ESP nao suporta R503_ENROLL. Grave wifi.ino atualizado." };
        }
        return { ok: false, message: `Resposta inesperada do ESP: ${ack.message || "desconhecida"}.` };
      } catch (firebaseError) {
        const message = firebaseError && firebaseError.message ? firebaseError.message : String(firebaseError);
        if (isHostedSite() || !localStorage.getItem(API_BASE_STORAGE_KEY)) {
          return {
            ok: false,
            message: `${message} Recarregue a pagina com Ctrl+F5.`,
          };
        }
      }

      if (typeof window.ARGUS_ENROLL_FINGERPRINT === "function") {
        const response = await window.ARGUS_ENROLL_FINGERPRINT(payload);
        if (response && response.ok) {
          return { ok: true, message: response.message || "Digital cadastrada no modulo com sucesso." };
        }
        return { ok: false, message: response?.message || "Falha ao cadastrar digital no modulo." };
      }

      if (window.location.protocol === "file:") {
        return {
          ok: false,
          message:
            "Pagina aberta como arquivo local (file://). Use o start-local-server.bat para subir front+API local, ou configure window.ARGUS_ENROLL_FINGERPRINT.",
        };
      }

      try {
        const response = await fetch(resolveFingerprintEnrollUrl(), {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify(payload),
        });

        if (!response.ok) {
          return {
            ok: false,
            message: `Modulo nao respondeu ao cadastro da digital (HTTP ${response.status}).`,
          };
        }

        const result = await response.json().catch(() => ({}));
        return {
          ok: !!result.ok,
          message: result.message || (result.ok ? "Digital cadastrada no modulo com sucesso." : "Falha no cadastro da digital."),
        };
      } catch (_error) {
        const endpoint = resolveFingerprintEnrollUrl();
        return { ok: false, message: `Falha na comunicacao com o modulo biometrico em ${endpoint}.` };
      }
    }

    const renderFingerprintOptions = async () => {
      if (!fingerprintSelect) return;
      const availableIds = await readAvailableFingerprintIds();
      if (!availableIds.length) {
        fingerprintSelect.innerHTML = '<option value="">Nenhum ID de digital disponivel</option>';
        setStatus("Todos os IDs de digital ja estao em uso.", "error");
        setEmployeeSubmitEnabled(false);
        return;
      }

      fingerprintSelect.innerHTML = [
        '<option value="">Selecione o ID da digital...</option>',
        ...availableIds.map((fingerprintId) => `<option value="${fingerprintId}">${fingerprintId}</option>`),
      ].join("");
    };

    await renderFingerprintOptions();
    try {
      assertRtdConfigured();
      pushDebug("RTDB OK: token e deviceId carregados de firebase-config.js.");
    } catch (rtdError) {
      const msg = rtdError && rtdError.message ? rtdError.message : String(rtdError);
      setStatus(msg, "error");
      pushDebug(msg);
    }
    showRuntimeHint();

    setEmployeeSubmitEnabled(false);
    setRegisterFingerprintEnabled(false);
    refreshRegisterFingerprintAvailability(true);

    if (photoButton && fileInput) {
      photoButton.addEventListener("click", () => fileInput.click());
      fileInput.addEventListener("change", () => {
        const fileName = fileInput.files && fileInput.files[0] ? fileInput.files[0].name : "";
        setStatus(fileName ? `Foto selecionada: ${fileName}` : "Nenhuma foto selecionada.", "neutral");
      });
    }

    if (refreshFingerprintsButton) {
      refreshFingerprintsButton.addEventListener("click", async () => {
        pushDebug("Atualizando lista de IDs de digital...");
        await renderFingerprintOptions();
        enrolledFingerprintId = "";
        setEmployeeSubmitEnabled(false);
        refreshRegisterFingerprintAvailability(true);
        setStatus("Lista de digitais atualizada. Cadastre a digital novamente.", "neutral");
      });
    }

    if (fingerprintSelect) {
      fingerprintSelect.addEventListener("change", () => {
        enrolledFingerprintId = "";
        setEmployeeSubmitEnabled(false);
        refreshRegisterFingerprintAvailability(true);
        if (fingerprintSelect.value) {
          setStatus("Clique em Cadastrar Digital para gravar no modulo.", "neutral");
        }
      });
    }

    requiredFieldIds.forEach((fieldId) => {
      const element = document.getElementById(fieldId);
      if (!element) return;
      const onFieldChange = () => {
        enrolledFingerprintId = "";
        setEmployeeSubmitEnabled(false);
        refreshRegisterFingerprintAvailability(true);
      };
      element.addEventListener("input", onFieldChange);
      element.addEventListener("change", onFieldChange);
    });

    if (registerFingerprintButton) {
      registerFingerprintButton.addEventListener("click", async () => {
        if (enrollFirebaseBusy) {
          pushDebug("Aguarde: cadastro pela Firebase (R503_ENROLL) ainda em andamento.");
          return;
        }
        if (!refreshRegisterFingerprintAvailability()) {
          pushDebug("Cadastro de digital bloqueado por campos obrigatorios faltando.");
          return;
        }
        const fullName = document.getElementById("fullName")?.value.trim();
        const selectedFingerprintId = document.getElementById("fingerprintId")?.value.trim().toLowerCase();
        pushDebug(`Solicitado cadastro de digital: nome="${fullName || "-"}" id="${selectedFingerprintId || "-"}"`);

        if (!fullName || !selectedFingerprintId) {
          setStatus("Informe nome e selecione o ID da digital antes de cadastrar no modulo.", "error");
          setEmployeeSubmitEnabled(false);
          return;
        }

        enrollFirebaseBusy = true;
        let stopEnrollWatch = null;
        try {
          const availableIds = await readAvailableFingerprintIds();
          pushDebug(`IDs disponiveis encontrados: ${availableIds.length}`);
          if (!availableIds.map((id) => id.toLowerCase()).includes(selectedFingerprintId)) {
            setStatus("Esse ID de digital ja esta em uso. Atualize a lista e escolha outro.", "error");
            await renderFingerprintOptions();
            setEmployeeSubmitEnabled(false);
            return;
          }

          registerFingerprintButton.disabled = true;
          updateEnrollVisualOverlay({
            step: "START",
            message: "Conectando ao modulo R503… Serao 6 leituras do mesmo dedo (retire entre cada uma).",
          });
          stopEnrollWatch = watchEnrollProgress((data) => {
            updateEnrollVisualOverlay(data);
            if (data.step === "LIFT") {
              pushDebug("Enroll UI: RETIRE O DEDO");
            } else if (data.step === "PLACE") {
              pushDebug(`Enroll UI: coloque dedo (slot ${data.slot || "-"}) tentativa ${data.attempt || "-"}`);
            }
          });
          setStatus(
            "Cadastro no R503 — siga o painel grande na tela (coloque / retire o dedo conforme indicado).",
            "neutral"
          );
          pushDebug(`Enviando R503_ENROLL fingerprintId=${selectedFingerprintId} via Firebase RTDB…`);
          const result = await enrollFingerprintOnModule({
            fullName,
            fingerprintId: selectedFingerprintId,
          });

          if (!result.ok) {
            updateEnrollVisualOverlay({ step: "ERROR", message: result.message || "Falha no cadastro." });
            enrolledFingerprintId = "";
            setEmployeeSubmitEnabled(false);
            setStatus(`Falha: ${result.message}`, "error");
            pushDebug(`Falha no cadastro da digital: ${result.message}`);
            return;
          }

          updateEnrollVisualOverlay({
            step: "DONE",
            message: result.message || "Digital cadastrada no modulo.",
          });
          enrolledFingerprintId = selectedFingerprintId;
          setEmployeeSubmitEnabled(true);
          setStatus(`Sucesso: ${result.message} Agora clique em Cadastrar Funcionario para gravar no Firestore.`, "success");
          pushDebug(`Digital cadastrada com sucesso para ${selectedFingerprintId}. Botao de funcionario habilitado.`);
          setTimeout(hideEnrollVisualOverlay, 2500);
        } finally {
          if (stopEnrollWatch) stopEnrollWatch();
          enrollFirebaseBusy = false;
          registerFingerprintButton.disabled = false;
          refreshRegisterFingerprintAvailability(true);
        }
      });
    }

    if (submitEmployeeButton) {
      submitEmployeeButton.addEventListener("click", () => {
        const missing = getMissingRequiredFields();
        if (missing.length) {
          pushDebug(`Clique em cadastrar funcionario bloqueado. Campos faltando: ${missing.join(", ")}`);
          setStatus(`Preencha os campos obrigatorios: ${missing.join(", ")}`, "error");
        } else {
          pushDebug("Clique em cadastrar funcionario com campos obrigatorios preenchidos.");
        }
      });
    }

    if (cancelButton) {
      cancelButton.addEventListener("click", () => {
        form.reset();
        enrolledFingerprintId = "";
        setEmployeeSubmitEnabled(false);
        refreshRegisterFingerprintAvailability(true);
        setStatus("Formulario limpo.", "neutral");
      });
    }

    form.addEventListener("submit", async (event) => {
      event.preventDefault();
      pushDebug("Inicio do submit do funcionario.");
      const fullName = document.getElementById("fullName")?.value.trim();
      const professionalId = document.getElementById("professionalId")?.value.trim();
      const department = document.getElementById("department")?.value.trim();
      const fingerprintId = document.getElementById("fingerprintId")?.value.trim().toLowerCase();
      const notes = document.getElementById("notes")?.value.trim();

      if (!fullName || !professionalId || !department || !fingerprintId) {
        pushDebug("Submit abortado: campos obrigatorios ausentes.");
        setStatus("Preencha os campos obrigatorios para cadastrar.", "error");
        return;
      }

      if (!enrolledFingerprintId || enrolledFingerprintId !== fingerprintId) {
        pushDebug(`Submit abortado: digital nao validada. enrolled=${enrolledFingerprintId || "-"} form=${fingerprintId}`);
        setStatus("Cadastre a digital no modulo com sucesso antes de cadastrar o funcionario.", "error");
        setEmployeeSubmitEnabled(false);
        return;
      }

      const availableIds = await readAvailableFingerprintIds();
      pushDebug(`Revalidacao de ID antes de salvar: ${fingerprintId}. IDs livres atuais=${availableIds.length}`);
      if (!availableIds.map((id) => id.toLowerCase()).includes(fingerprintId)) {
        setStatus("Esse ID de digital ja esta em uso. Atualize a lista e escolha outro.", "error");
        await renderFingerprintOptions();
        setEmployeeSubmitEnabled(false);
        return;
      }

      const newEmployee = {
        id: `ARG-${Date.now().toString().slice(-6)}`,
        fullName,
        professionalId,
        department,
        fingerprintId,
        notes: notes || "",
        createdAt: new Date().toISOString(),
      };
      pushDebug(`Tentando salvar funcionario id=${newEmployee.id} nome="${newEmployee.fullName}" fingerprint=${newEmployee.fingerprintId}`);

      const saveResult = await saveEmployee(newEmployee);
      pushDebug(`Resultado saveEmployee: storage=${saveResult.storage} ok=${saveResult.ok} erro=${saveResult.error || "-"}`);

      if (saveResult.storage !== "firestore" || !saveResult.ok) {
        const reason = formatDbError(saveResult.error);
        const originText = window.location.origin || "file://";
        setStatus(`Cadastro nao concluido no banco (${originText}). Motivo: ${reason}`, "error");
        pushDebug(`Cadastro bloqueado: sem confirmacao no Firestore. Motivo: ${reason}`);
        return;
      }

      const employeesAfterSave = await readEmployees();
      const found = employeesAfterSave.find(
        (item) =>
          item &&
          item.id === newEmployee.id &&
          (item.fingerprintId || "").toLowerCase() === newEmployee.fingerprintId.toLowerCase()
      );
      pushDebug(`Pos-save check: total_lidos=${employeesAfterSave.length} encontrado=${found ? "sim" : "nao"}`);

      if (!found) {
        setStatus("Cadastro salvo no banco, mas nao apareceu na leitura imediata. Tente atualizar a tela.", "error");
        pushDebug("Alerta: escrita remota ok, mas leitura imediata nao encontrou o registro.");
        return;
      }

      setStatus(`Cadastro completo: ${fullName} gravado no Firestore com digital ${fingerprintId} (R503 + BD).`, "success");
      pushDebug("Confirmado no fluxo remoto (Firestore) e encontrado na lista.");

      form.reset();
      enrolledFingerprintId = "";
      setEmployeeSubmitEnabled(false);
      await renderFingerprintOptions();
      setTimeout(() => {
        window.location.href = "funcionario.html";
      }, 700);
    });
  }

  async function setupFuncionarioPage() {
    if (pageName() !== "funcionario.html") return;
    const employees = await readEmployees();
    const listContainer = document.getElementById("employees-list");
    const countLabel = document.getElementById("employees-count-label");

    if (!listContainer) return;

    if (!employees.length) {
      listContainer.innerHTML =
        `<p class="text-sm text-on-surface-variant">Nenhum funcionario cadastrado ainda. Origem atual: ${window.location.origin || "file://"}. Use a mesma origem do cadastro.</p>`;
      if (countLabel) countLabel.textContent = "0 registros";
      return;
    }

    if (countLabel) {
      countLabel.textContent = `${employees.length} registros`;
    }

    listContainer.innerHTML = employees
      .slice(0, 20)
      .map((employee) => {
        const fingerprintTag = employee.fingerprintId || "sem digital";
        return `
          <div class="p-4 rounded-xl border border-slate-200 bg-slate-50/40">
            <div class="flex items-start justify-between gap-3">
              <div>
                <p class="text-sm font-bold text-on-surface">${employee.fullName || "-"}</p>
                <p class="text-xs text-on-surface-variant">${employee.department || "-"} · ${employee.professionalId || "-"}</p>
              </div>
              <span class="text-[11px] bg-white border border-slate-200 px-2 py-1 rounded-md font-data-mono text-on-surface-variant">${fingerprintTag}</span>
            </div>
          </div>
        `;
      })
      .join("");
  }

  async function setupDashPage() {
    if (pageName() !== "dash.html") return;
    renderDashAsepsiaEvents(await readAsepsiaEvents());
    if (window._argusUnsubAsepsia) {
      window._argusUnsubAsepsia();
    }
    window._argusUnsubAsepsia = subscribeAsepsiaEvents(renderDashAsepsiaEvents);
  }

  async function setupEventosPage() {
    if (pageName() !== "eventos.html") return;
    renderEventosAsepsiaTable(await readAsepsiaEvents());
    if (window._argusUnsubAsepsia) {
      window._argusUnsubAsepsia();
    }
    window._argusUnsubAsepsia = subscribeAsepsiaEvents(renderEventosAsepsiaTable);
  }

  function isHostedSite() {
    const host = (window.location.hostname || "").toLowerCase();
    return host.endsWith(".web.app") || host.endsWith(".firebaseapp.com");
  }

  window.ArgusData = {
    getRtdConnection,
    assertRtdConfigured,
    sendFirebaseCommand,
    waitFirebaseAck,
    fetchLastFinger,
    fetchEnrollProgress,
    watchEnrollProgress,
    updateEnrollVisualOverlay,
    hideEnrollVisualOverlay,
    startLiveFingerprintMonitor,
    readEmployees,
    readAsepsiaEvents,
    subscribeAsepsiaEvents,
    recordAssepsiaFromFingerprint,
    findEmployeeByFingerprintId,
    readRegisteredFingerprintIds,
    clearAllData,
    clearAllAsepsiaEvents,
    clearUsersAndIdsKeepHeaders,
    clearModuleFingerprintsViaFirebase,
    clearUsersAndModuleFingerprints,
    classifyFpFingerAck,
    classifyR307FingerAck: classifyFpFingerAck,
    summarizeFingerprintReadForUi,
    runRemoteFpFinger,
    runRemoteR503Finger: runRemoteFpFinger,
    runRemoteR307Finger: runRemoteFpFinger,
  };

  async function init() {
    normalizeNavLinks();
    setupCommonButtons();
    await syncAllEmployeesFingerMap();
    await setupCadastroPage();
    await setupFuncionarioPage();
    await setupDashPage();
    await setupEventosPage();
    window.addEventListener("beforeunload", () => {
      if (typeof window._argusUnsubAsepsia === "function") {
        window._argusUnsubAsepsia();
      }
    });
  }

  init();
})();
