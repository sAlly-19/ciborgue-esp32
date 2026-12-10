import hashlib
import shutil
import ssl
import subprocess
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from unittest.mock import Mock

import pytest
from requests.exceptions import SSLError

from app.lan_tls import PinnedLanSession
from app.serial_bridge import SerialBridgeManager
from app.signals import BridgeSignals


def test_discovery_tries_the_next_candidate_when_the_tls_pin_does_not_match():
    bridge = SerialBridgeManager(BridgeSignals())
    bridge.lan_fingerprint = "a" * 64
    response = Mock(status_code=200)
    response.json.return_value = {"ok": True}
    bridge.http_session.get = Mock(side_effect=[SSLError("pin mismatch"), response])

    assert bridge._find_authenticated_peer([
        {"ip": "192.0.2.1", "scheme": "https"},
        {"ip": "192.0.2.2", "scheme": "http"},
        {"ip": "192.0.2.3", "scheme": "https"},
    ]) == ("192.0.2.3", {"ok": True})
    assert bridge.http_session.get.call_count == 2


def test_usb_paired_pin_is_checked_before_sending_bearer(tmp_path):
    openssl = shutil.which("openssl")
    if not openssl:
        pytest.skip("OpenSSL unavailable for generating a local test certificate")
    cert = tmp_path / "cert.pem"
    key = tmp_path / "key.pem"
    subprocess.run(
        [openssl, "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256",
         "-nodes", "-subj", "/CN=Ciborgue LAN", "-days", "1", "-keyout", str(key),
         "-out", str(cert)],
        check=True,
        capture_output=True,
    )
    fingerprint = hashlib.sha256(ssl.PEM_cert_to_DER_cert(cert.read_text())).hexdigest()
    received = []

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            received.append(self.headers["Authorization"])
            self.send_response(200)
            self.end_headers()

    with ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
        tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls.load_cert_chain(cert, key)
        server.socket = tls.wrap_socket(server.socket, server_side=True)
        worker = threading.Thread(target=server.serve_forever, daemon=True)
        worker.start()
        try:
            with PinnedLanSession("0" * 64, "test-token") as mismatched:
                with pytest.raises(SSLError):
                    mismatched.get(f"https://127.0.0.1:{server.server_port}/api/status", timeout=3)
            assert received == []
            with PinnedLanSession(fingerprint, "test-token") as matched:
                with pytest.raises(SSLError):
                    matched.get(f"http://127.0.0.1:{server.server_port}/api/status", timeout=3)
                response = matched.get(f"https://127.0.0.1:{server.server_port}/api/status", timeout=3)
            assert response.status_code == 200
            assert received == ["Bearer test-token"]
        finally:
            server.shutdown()
            worker.join(timeout=3)
