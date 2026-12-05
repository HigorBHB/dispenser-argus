import json
import os
from http.server import ThreadingHTTPServer, SimpleHTTPRequestHandler
from urllib.parse import urlparse


PORT = 5500
STATE_FILE = "local-module-state.json"


def load_state():
    if not os.path.exists(STATE_FILE):
        return {"enrolledFingerprints": {}, "asepsiaEvents": []}
    try:
        with open(STATE_FILE, "r", encoding="utf-8") as f:
            data = json.load(f)
            if isinstance(data, dict) and isinstance(data.get("enrolledFingerprints"), dict):
                if not isinstance(data.get("asepsiaEvents"), list):
                    data["asepsiaEvents"] = []
                return data
    except Exception:
        pass
    return {"enrolledFingerprints": {}, "asepsiaEvents": []}


def save_state(state):
    with open(STATE_FILE, "w", encoding="utf-8") as f:
        json.dump(state, f, ensure_ascii=True, indent=2)


class ArgusHandler(SimpleHTTPRequestHandler):
    state = load_state()

    def end_headers(self):
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "Content-Type")
        super().end_headers()

    def do_OPTIONS(self):
        self.send_response(204)
        self.end_headers()

    def do_GET(self):
        parsed = urlparse(self.path)
        if parsed.path == "/api/health":
            self._send_json(200, {"ok": True, "service": "argus-local-api"})
            return
        if parsed.path == "/api/fingerprint/count":
            enrolled = self.state["enrolledFingerprints"]
            self._send_json(200, {"ok": True, "count": len(enrolled)})
            return
        super().do_GET()

    def do_POST(self):
        parsed = urlparse(self.path)
        path = parsed.path

        if path not in (
            "/api/fingerprint/enroll",
            "/api/fingerprint/identify",
            "/api/fingerprint/clear-all",
            "/api/fingerprint/delete",
        ):
            self._send_json(404, {"ok": False, "message": "Rota nao encontrada."})
            return

        length = int(self.headers.get("Content-Length", "0"))
        raw_body = self.rfile.read(length).decode("utf-8", errors="ignore")
        try:
            payload = json.loads(raw_body or "{}")
        except json.JSONDecodeError:
            self._send_json(400, {"ok": False, "message": "JSON invalido."})
            return

        if path == "/api/fingerprint/identify":
            self._handle_identify(payload)
            return
        if path == "/api/fingerprint/clear-all":
            self._handle_clear_all()
            return
        if path == "/api/fingerprint/delete":
            self._handle_delete(payload)
            return

        full_name = str(payload.get("fullName", "")).strip()
        fingerprint_id = str(payload.get("fingerprintId", "")).strip().lower()

        if not full_name or not fingerprint_id:
            self._send_json(400, {"ok": False, "message": "Informe fullName e fingerprintId."})
            return

        enrolled = self.state["enrolledFingerprints"]
        if fingerprint_id in enrolled:
            owner = enrolled[fingerprint_id]
            self._send_json(
                409,
                {"ok": False, "message": f"Digital {fingerprint_id} ja cadastrada no modulo para {owner}."},
            )
            return

        enrolled[fingerprint_id] = full_name
        save_state(self.state)
        self._send_json(
            200,
            {"ok": True, "message": f"Digital {fingerprint_id} cadastrada com sucesso no modulo local."},
        )

    def _handle_identify(self, payload):
        """Simula 1:N local: envie fingerprintId apos testar dedo, ou use o ID devolvido pelo ESP32."""
        fingerprint_id = str(payload.get("fingerprintId", "")).strip().lower()
        if not fingerprint_id:
            self._send_json(
                400,
                {
                    "ok": False,
                    "message": "Envie fingerprintId no JSON (simulacao) ou use o firmware que preenche apos captura.",
                },
            )
            return

        enrolled = self.state["enrolledFingerprints"]
        if fingerprint_id not in enrolled:
            self._send_json(
                404,
                {"ok": False, "message": f"Digital {fingerprint_id} nao encontrada no modulo local (enroll)."},
            )
            return

        display_name = enrolled.get(fingerprint_id, "")
        self._send_json(
            200,
            {
                "ok": True,
                "fingerprintId": fingerprint_id,
                "displayName": display_name,
                "message": "Digital reconhecida no modulo local.",
            },
        )

    def _handle_clear_all(self):
        self.state["enrolledFingerprints"] = {}
        save_state(self.state)
        self._send_json(
            200,
            {"ok": True, "message": "Todas as digitais foram removidas no modulo local."},
        )

    def _handle_delete(self, payload):
        fingerprint_id = str(payload.get("fingerprintId", "")).strip().lower()
        if not fingerprint_id:
            self._send_json(400, {"ok": False, "message": "Informe fingerprintId."})
            return

        enrolled = self.state["enrolledFingerprints"]
        if fingerprint_id not in enrolled:
            self._send_json(
                404,
                {"ok": False, "message": f"Digital {fingerprint_id} nao encontrada para exclusao."},
            )
            return

        del enrolled[fingerprint_id]
        save_state(self.state)
        self._send_json(
            200,
            {"ok": True, "message": f"Digital {fingerprint_id} removida com sucesso no modulo local."},
        )

    def _send_json(self, status, payload):
        body = json.dumps(payload, ensure_ascii=True).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


if __name__ == "__main__":
    os.chdir(os.path.dirname(os.path.abspath(__file__)))
    server = ThreadingHTTPServer(("127.0.0.1", PORT), ArgusHandler)
    print(f"Argus local server rodando em http://127.0.0.1:{PORT}")
    print("Front-end e API biometrica disponiveis no mesmo servidor.")
    server.serve_forever()
