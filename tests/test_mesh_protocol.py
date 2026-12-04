import hashlib
import hmac

from app.mesh_manager import (
    MAX_DIALOG_TURNS,
    MeshNetworkManager,
    compute_mesh_sig,
    sign_mesh_packet,
    verify_mesh_packet,
)


def test_mesh_hmac_signature_and_rejection():
    pkt = {"v": 1, "type": "INTERCOM", "msg_id": "m1", "from": "bot-a", "to": "*", "message": "Oi"}
    expected_canonical = hmac.new(b"chave-lan-01", b"INTERCOM|m1|bot-a|*|Oi", hashlib.sha256).hexdigest()[:16]
    assert compute_mesh_sig(pkt, "chave-lan-01") == expected_canonical

    signed = sign_mesh_packet(pkt, "chave-lan-01")
    assert signed["sig"] == expected_canonical
    assert verify_mesh_packet(signed, "chave-lan-01") is True
    assert verify_mesh_packet(signed, "chave-errada") is False

    tampered = dict(signed)
    tampered["message"] = "Alterado"
    assert verify_mesh_packet(tampered, "chave-lan-01") is False


def test_mesh_dedup_virtual_peer_and_dialog_limits():
    intercoms = []
    logs = []
    mgr = MeshNetworkManager(
        local_id="bancada-pc",
        mesh_key="segredo-mesh",
        on_intercom=lambda payload: intercoms.append(payload),
        on_event_log=lambda txt: logs.append(txt),
    )

    pkt = sign_mesh_packet(
        {
            "v": 1,
            "type": "INTERCOM",
            "msg_id": "dup-100",
            "from": "esp-sala",
            "from_name": "Sala",
            "to": "*",
            "message": "Cafe pronto!",
        },
        "segredo-mesh",
    )
    mgr.handle_incoming_packet(pkt, sender_ip="192.168.1.48")
    mgr.handle_incoming_packet(pkt, sender_ip="192.168.1.48")  # duplicado deve ser ignorado
    assert len(intercoms) == 1
    assert intercoms[0]["message"] == "Cafe pronto!"

    # Pacote com chave invalida e descartado
    bad = dict(pkt)
    bad["msg_id"] = "bad-200"
    bad["sig"] = "0000000000000000"
    mgr.handle_incoming_packet(bad, sender_ip="192.168.1.99")
    assert len(intercoms) == 1

    # No Virtual + teto de 4 turnos + cooldown
    mgr.enable_virtual_peer(True, "Ciborgue-Teste")
    peers = mgr.get_peers()
    assert any(p["id"] == "virtual-peer-01" for p in peers)

    mgr.send_emotion_pulse("HAPPY", "virtual-peer-01")
    mgr.send_intercom("Oi virtual", "virtual-peer-01")
    mgr.send_squad_sync("pomo_start", {"focus": 25}, "virtual-peer-01")
    mgr.send_choreo("wave_rgb", "virtual-peer-01")

    ok1, msg1 = mgr.start_dialog("clima", "virtual-peer-01", max_turns=99)
    assert ok1 is True
    assert f"{MAX_DIALOG_TURNS} turnos" in msg1

    ok2, _msg2 = mgr.start_dialog("clima novamente", "virtual-peer-01")
    assert ok2 is False


def test_mesh_forwards_msg_id_to_esp_api():
    forwarded = []
    mgr = MeshNetworkManager(
        local_id="bancada-pc",
        mesh_key="",
        on_send_esp_api=lambda path, body: forwarded.append((path, body)),
    )

    mgr.discover_peers()
    mgr.send_emotion_pulse("HAPPY", "*")
    mgr.send_intercom("Cafe pronto", "*")
    mgr.send_squad_sync("pomo_start", {"focus": 25, "break": 5}, "*")
    mgr.send_choreo("eye_pass", "*")
    ok, _ = mgr.start_dialog("clima", "*")
    assert ok is True

    expected_actions = ["discover", "emotion", "intercom", "squad_sync", "choreo", "dialog"]
    assert [body["action"] for _path, body in forwarded] == expected_actions
    for path, body in forwarded:
        assert path == "/api/mesh"
        assert isinstance(body.get("msg_id"), str) and len(body["msg_id"]) > 0
