from __future__ import annotations

import json
import logging
import os
import queue
import re
import threading
import uuid
from datetime import datetime, timezone
from logging.handlers import QueueHandler, QueueListener, RotatingFileHandler
from pathlib import Path
from typing import Any

from app.config import APP_BRAND, APP_VERSION, PROJECT_ROOT

LOGS_DIR = PROJECT_ROOT / "logs"
LOG_FILE = LOGS_DIR / "ciborgue_bancada.jsonl"

_URL_CREDS_RE = re.compile(r"([a-zA-Z][a-zA-Z0-9+.-]*://)([^/\s:@]+):([^@\s/]+)@")
_GEMINI_KEY_RE = re.compile(r"AIza[0-9A-Za-z_-]{12,}")
_PARAM_SECRET_RE = re.compile(
    r"(?i)\b(api[_-]?key|key|token|password|passwd|pwd|mesh_key|secret|authorization)"
    r"(\s*[=:]\s*)([^\s&,\"';]+)"
)
_BEARER_RE = re.compile(r"(?i)(Bearer\s+)([A-Za-z0-9._~+/-]+=*)")
_WIN_USER_RE = re.compile(r"(?i)([A-Z]:\\Users\\)([^\\/\s\"']+)")

_SENSITIVE_KEY_TOKENS = ("pass", "pwd", "secret", "token", "key", "auth", "credential")


def sanitize_text(value: str) -> str:
    """Mascara credenciais, tokens, chaves de API e caminhos de usuario em textos de log."""
    if not isinstance(value, str) or not value:
        return ""
    masked = _URL_CREDS_RE.sub(r"\1***:***@", value)
    masked = _GEMINI_KEY_RE.sub("***REDACTED_API_KEY***", masked)
    masked = _BEARER_RE.sub(r"\1***REDACTED***", masked)
    masked = _PARAM_SECRET_RE.sub(r"\1\2***REDACTED***", masked)
    masked = _WIN_USER_RE.sub(r"\1<redacted>", masked)
    return masked


def sanitize_payload(obj: Any, _depth: int = 0) -> Any:
    """Aplica sanitizacao recursiva a dicionarios, listas e strings antes de registrar ou exportar."""
    if _depth > 8:
        return "<max_depth>"
    if isinstance(obj, dict):
        cleaned = {}
        for k, v in obj.items():
            key_str = str(k)
            low = key_str.lower()
            if any(tok in low for tok in _SENSITIVE_KEY_TOKENS) and v not in ("", None, False):
                cleaned[key_str] = "***REDACTED***"
            else:
                cleaned[key_str] = sanitize_payload(v, _depth + 1)
        return cleaned
    if isinstance(obj, (list, tuple)):
        return [sanitize_payload(item, _depth + 1) for item in obj[:120]]
    if isinstance(obj, Path):
        return sanitize_text(str(obj))
    if isinstance(obj, str):
        return sanitize_text(obj)
    return obj


class _JsonLineFormatter(logging.Formatter):
    def format(self, record: logging.LogRecord) -> str:
        payload = getattr(record, "structured_payload", None)
        if isinstance(payload, dict):
            return json.dumps(payload, ensure_ascii=False)
        fallback = {
            "ts": datetime.now(timezone.utc).isoformat(timespec="milliseconds"),
            "level": record.levelname,
            "app_version": APP_VERSION,
            "module": record.module,
            "op": "log",
            "event": sanitize_text(record.getMessage()),
            "status": "ok",
            "duration_ms": None,
            "corr_id": None,
            "meta": {},
        }
        return json.dumps(fallback, ensure_ascii=False)


class StructuredLogger:
    """Logger JSONL rotativo nao bloqueante com fila em segundo plano e sanitizacao automatica."""

    def __init__(self, log_file: Path | None = None, max_bytes: int = 2 * 1024 * 1024, backup_count: int = 5):
        self.log_file = Path(log_file) if log_file else LOG_FILE
        self.log_file.parent.mkdir(parents=True, exist_ok=True)
        self._queue: queue.Queue = queue.Queue(maxsize=4096)
        self._lock = threading.Lock()
        self._level = logging.INFO
        self._recent_lock = threading.Lock()
        self._recent: list[dict] = []

        self._file_handler = RotatingFileHandler(
            str(self.log_file),
            maxBytes=max_bytes,
            backupCount=backup_count,
            encoding="utf-8",
        )
        self._file_handler.setFormatter(_JsonLineFormatter())

        self._listener = QueueListener(self._queue, self._file_handler, respect_handler_level=False)
        self._listener.start()

        self._py_logger = logging.getLogger(f"ciborgue.bancada.{id(self)}")
        self._py_logger.setLevel(logging.DEBUG)
        self._py_logger.propagate = False
        self._py_logger.addHandler(QueueHandler(self._queue))
        self._closed = False

    def set_level(self, level_name: str):
        """Altera o nivel de detalhamento em tempo real (INFO ou DEBUG)."""
        lvl = logging.DEBUG if str(level_name).strip().upper() in ("DEBUG", "TRACE") else logging.INFO
        self._level = lvl

    def get_level_name(self) -> str:
        return "DEBUG" if self._level <= logging.DEBUG else "INFO"

    @staticmethod
    def new_corr_id() -> str:
        return uuid.uuid4().hex[:12]

    def log(
        self,
        level: str,
        module: str,
        op: str,
        event: str,
        status: str = "ok",
        duration_ms: float | None = None,
        corr_id: str | None = None,
        meta: dict[str, Any] | None = None,
    ) -> dict:
        lvl_upper = str(level or "INFO").upper()
        num_level = getattr(logging, lvl_upper, logging.INFO)
        entry = {
            "ts": datetime.now(timezone.utc).isoformat(timespec="milliseconds"),
            "level": lvl_upper,
            "app_version": APP_VERSION,
            "module": str(module),
            "op": str(op),
            "event": sanitize_text(str(event)),
            "status": str(status),
            "duration_ms": round(float(duration_ms), 2) if duration_ms is not None else None,
            "corr_id": str(corr_id) if corr_id else None,
            "meta": sanitize_payload(meta or {}),
        }

        if num_level < self._level:
            return entry

        with self._recent_lock:
            self._recent.append(entry)
            if len(self._recent) > 400:
                self._recent = self._recent[-400:]

        if not self._closed:
            record = self._py_logger.makeRecord(
                self._py_logger.name,
                num_level,
                fn=str(module),
                lno=0,
                msg=entry["event"],
                args=(),
                exc_info=None,
            )
            record.structured_payload = entry
            try:
                self._py_logger.handle(record)
            except Exception:
                pass
        return entry

    def debug(self, module: str, op: str, event: str, **kwargs) -> dict:
        return self.log("DEBUG", module, op, event, **kwargs)

    def info(self, module: str, op: str, event: str, **kwargs) -> dict:
        return self.log("INFO", module, op, event, **kwargs)

    def warning(self, module: str, op: str, event: str, **kwargs) -> dict:
        return self.log("WARNING", module, op, event, **kwargs)

    def error(self, module: str, op: str, event: str, **kwargs) -> dict:
        return self.log("ERROR", module, op, event, **kwargs)

    def read_recent(self, limit: int = 250) -> list[dict]:
        """Le os eventos recentes da memoria ou do arquivo JSONL ja sanitizados."""
        with self._recent_lock:
            if self._recent:
                return list(self._recent[-limit:])
        items: list[dict] = []
        try:
            if self.log_file.exists():
                lines = self.log_file.read_text(encoding="utf-8", errors="ignore").splitlines()
                for line in lines[-limit:]:
                    try:
                        items.append(json.loads(line))
                    except Exception:
                        continue
        except Exception:
            pass
        return items

    def flush(self):
        """Aguarda a drenagem da fila para garantir persistencia imediata em disco."""
        if self._closed:
            return
        try:
            self._queue.join()
        except Exception:
            pass
        try:
            self._file_handler.flush()
        except Exception:
            pass

    def shutdown(self):
        if self._closed:
            return
        self._closed = True
        try:
            self._listener.stop()
        except Exception:
            pass
        try:
            self._file_handler.close()
        except Exception:
            pass


_GLOBAL_LOGGER: StructuredLogger | None = None
_GLOBAL_LOCK = threading.Lock()


def get_logger() -> StructuredLogger:
    global _GLOBAL_LOGGER
    with _GLOBAL_LOCK:
        if _GLOBAL_LOGGER is None:
            _GLOBAL_LOGGER = StructuredLogger()
        return _GLOBAL_LOGGER
