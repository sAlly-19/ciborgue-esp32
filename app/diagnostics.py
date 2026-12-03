from __future__ import annotations

import json
import platform
import sys
from collections import Counter
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

from app.config import PROJECT_ROOT
from app.logging_service import (
    APP_BRAND,
    APP_VERSION,
    StructuredLogger,
    get_logger,
    sanitize_payload,
    sanitize_text,
)

DIAGNOSTICS_DIR = PROJECT_ROOT / "diagnostics"


def _summarize_errors(events: list[dict]) -> dict[str, Any]:
    error_events = [e for e in events if str(e.get("level", "")).upper() in ("ERROR", "CRITICAL")]
    first_error_idx = None
    for idx, ev in enumerate(events):
        if str(ev.get("level", "")).upper() in ("ERROR", "CRITICAL"):
            first_error_idx = idx
            break

    context_before_first_error: list[dict] = []
    if first_error_idx is not None:
        start = max(0, first_error_idx - 5)
        context_before_first_error = events[start:first_error_idx + 1]

    by_module = Counter(f"{e.get('module', 'unknown')}.{e.get('op', 'unknown')}" for e in error_events)
    recurring = [{"target": target, "count": count} for target, count in by_module.most_common(10)]

    slow_ops = [
        {
            "ts": e.get("ts"),
            "target": f"{e.get('module')}.{e.get('op')}",
            "duration_ms": e.get("duration_ms"),
        }
        for e in events
        if isinstance(e.get("duration_ms"), (int, float)) and float(e["duration_ms"]) >= 1200.0
    ]

    return {
        "total_events_analyzed": len(events),
        "error_count": len(error_events),
        "first_error": error_events[0] if error_events else None,
        "context_before_first_error": context_before_first_error,
        "recurring_errors": recurring,
        "slow_operations": slow_ops[-15:],
    }


def _format_txt_report(payload: dict[str, Any]) -> str:
    lines: list[str] = [
        "RELATORIO DE DIAGNOSTICO - CIBORGUE BANCADA",
        f"Assinatura: {payload['brand']}",
        f"Versao do Aplicativo: {payload['app_version']}",
        f"Gerado em (UTC): {payload['generated_at']}",
        f"Sistema / Python: {payload['environment']['os']} | Python {payload['environment']['python']}",
        "",
        "=== FATOS OBSERVADOS DO ESTADO ATUAL (SANITIZADOS) ===",
        json.dumps(payload["state_snapshot"], ensure_ascii=False, indent=2),
        "",
        "=== RESUMO AUTOMATICO DE ERROS E GARGALOS ===",
        f"Eventos analisados: {payload['summary']['total_events_analyzed']}",
        f"Total de erros/criticos: {payload['summary']['error_count']}",
    ]

    first_err = payload["summary"].get("first_error")
    if first_err:
        lines.append(
            f"Primeiro erro relevante: [{first_err.get('ts')}] {first_err.get('module')}.{first_err.get('op')} -> {first_err.get('event')}"
        )
        lines.append("Eventos que antecederam o primeiro erro:")
        for ctx in payload["summary"].get("context_before_first_error", []):
            lines.append(
                f"  - [{ctx.get('ts')}] {ctx.get('level')} {ctx.get('module')}.{ctx.get('op')}: {ctx.get('event')}"
            )
    else:
        lines.append("Nenhum erro ou falha critica registrada na janela analisada.")

    if payload["summary"]["recurring_errors"]:
        lines.append("")
        lines.append("Erros recorrentes por modulo:")
        for item in payload["summary"]["recurring_errors"]:
            lines.append(f"  - {item['target']}: {item['count']} ocorrencia(s)")

    if payload["summary"]["slow_operations"]:
        lines.append("")
        lines.append("Operacoes lentas (>= 1200 ms):")
        for item in payload["summary"]["slow_operations"]:
            lines.append(f"  - [{item['ts']}] {item['target']} ({item['duration_ms']} ms)")

    lines.extend(["", "=== LINHA DO TEMPO RECENTE ==="])
    for ev in payload["timeline"]:
        corr = f" corr={ev['corr_id']}" if ev.get("corr_id") else ""
        dur = f" ({ev['duration_ms']}ms)" if ev.get("duration_ms") is not None else ""
        lines.append(
            f"[{ev.get('ts')}] {ev.get('level')} {ev.get('module')}.{ev.get('op')} [{ev.get('status')}]{dur}{corr}: {ev.get('event')}"
        )

    return sanitize_text("\n".join(lines)) + "\n"


def generate_diagnostic_report(
    state_snapshot: dict[str, Any],
    logger: StructuredLogger | None = None,
    out_dir: Path | None = None,
    event_limit: int = 250,
) -> tuple[Path, Path]:
    """Gera relatorio portatil sanitizado (JSON e TXT) com linha do tempo e resumo de causa raiz."""
    active_logger = logger or get_logger()
    active_logger.flush()

    target_dir = Path(out_dir) if out_dir else DIAGNOSTICS_DIR
    target_dir.mkdir(parents=True, exist_ok=True)

    raw_events = active_logger.read_recent(limit=event_limit)
    timeline = [sanitize_payload(ev) for ev in raw_events]
    clean_snapshot = sanitize_payload(state_snapshot or {})
    summary = _summarize_errors(timeline)

    now = datetime.now(timezone.utc)
    stamp = now.strftime("%Y%m%d_%H%M%S")
    payload = {
        "brand": APP_BRAND,
        "app_version": APP_VERSION,
        "generated_at": now.isoformat(timespec="seconds"),
        "environment": {
            "os": f"{platform.system()} {platform.release()}",
            "python": sys.version.split()[0],
        },
        "state_snapshot": clean_snapshot,
        "summary": summary,
        "timeline": timeline,
    }

    json_path = target_dir / f"diag_{stamp}.json"
    txt_path = target_dir / f"diag_{stamp}.txt"

    json_text = sanitize_text(json.dumps(payload, ensure_ascii=False, indent=2))
    json_path.write_text(json_text, encoding="utf-8")
    txt_path.write_text(_format_txt_report(payload), encoding="utf-8")

    active_logger.info(
        "diagnostics",
        "generate_report",
        "Relatorio de diagnostico salvo localmente",
        meta={"json_file": json_path.name, "txt_file": txt_path.name, "events": len(timeline)},
    )
    return json_path, txt_path
