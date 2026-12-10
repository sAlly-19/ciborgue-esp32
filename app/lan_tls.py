import re
from urllib.parse import urlsplit

import requests
from requests.adapters import HTTPAdapter


def is_sha256_fingerprint(value: str) -> bool:
    return re.fullmatch(r"[0-9a-f]{64}", value) is not None


class FingerprintAdapter(HTTPAdapter):
    def __init__(self, fingerprint: str):
        if not is_sha256_fingerprint(fingerprint):
            raise ValueError("Impressão digital TLS inválida")
        self.fingerprint = fingerprint
        super().__init__()

    def init_poolmanager(self, connections, maxsize, block=False, **kwargs):
        kwargs["assert_fingerprint"] = self.fingerprint
        return super().init_poolmanager(connections, maxsize, block=block, **kwargs)


class PinnedLanSession(requests.Session):
    def __init__(self, fingerprint: str, token: str):
        super().__init__()
        self.trust_env = False
        self.verify = False  # urllib3 verifies the USB-paired certificate fingerprint.
        self.mount("https://", FingerprintAdapter(fingerprint))
        self.headers["Authorization"] = f"Bearer {token}"

    def request(self, method, url, **kwargs):
        if urlsplit(url).scheme != "https":
            raise requests.exceptions.SSLError("O Ciborgue pareado exige HTTPS")
        kwargs["allow_redirects"] = False
        return super().request(method, url, **kwargs)
