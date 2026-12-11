from pathlib import Path


def test_scheduling_routes_validate_an_object_before_mutating():
    source = (Path(__file__).resolve().parents[1] / "include/wifi_api_server.h").read_text(encoding="utf-8")
    for route, operation in (
        ("timer", "tools.toolDefinirTimer"),
        ("pomodoro", "tools.toolIniciarPomodoro"),
        ("alarms", "alarms.addAlarm"),
    ):
        body = source.split(f'onApi("/api/{route}", HTTP_POST', 1)[1].split("\n        });", 1)[0]
        assert body.index("readRequestObject(req)") < body.index("power.registerActivity()")
        assert body.index("rejectRequest(") < body.index(operation)


def test_mesh_authenticates_the_payload_before_dispatching_v2_commands():
    source = (Path(__file__).resolve().parents[1] / "include/mesh_manager.h").read_text(encoding="utf-8")
    assert source.index("if (!verifyPacket(payload, signature)) continue;") < source.index(
        "handleIncomingPacket(packet.as<JsonObjectConst>(), sender, true)"
    )
    ingress = source.split("void handleIncomingPacket(", 1)[1].split("public:", 1)[0]
    assert 'if (ptype == "HELLO") upsertPeer(pkt, senderIp, false);' in ingress
    assert ingress.index("if (!authenticated)") < ingress.index("executeEmotionChain")


def test_mesh_dialog_worker_enqueues_udp_and_readers_use_a_snapshot():
    source = (Path(__file__).resolve().parents[1] / "include/mesh_manager.h").read_text(encoding="utf-8")
    worker = source.split("void runAsyncDialogTurn(", 1)[1]
    assert "queueWork(WorkKind::Reply" in worker
    assert "sendUdpPacket(" not in worker
    assert "const String snapshot = publishedPeers;" in source
    assert "void update() {\n        drainWork();" in source


def test_voice_turn_ends_by_server_activity_and_session_has_absolute_limit():
    root = Path(__file__).resolve().parents[1]
    voice = (root / "include/voice_manager.h").read_text(encoding="utf-8")
    config = (root / "include/config.h").read_text(encoding="utf-8")
    assert "300000UL" in config.split("LIVE_SESSION_MAX_MS", 1)[1].splitlines()[0]
    assert "30000UL" in config.split("LIVE_PROCESSING_MAX_MS", 1)[1].splitlines()[0]
    assert "now - sessionStartMs >= LIVE_SESSION_MAX_MS" in voice
    assert "now - processingStartedMs >= LIVE_PROCESSING_MAX_MS" in voice
    assert 'sessionFailure = "turn_timeout"' in voice
    assert 'strcmp(voiceActivity, "ACTIVITY_END") == 0' in voice
    assert "sendAudioStreamEnd()" not in voice


def test_camera_alerts_use_the_registered_profile_and_follow_no_redirects():
    source = (Path(__file__).resolve().parents[1] / "include/camera_manager.h").read_text(encoding="utf-8")
    assert "HTTPC_DISABLE_FOLLOW_REDIRECTS" in source
    assert "isAllowedSnapshotUrl(url)" in source
    event = source.split("bool handleAlertEvent(", 1)[1].split("\n    void ", 1)[0]
    assert "sentinelEnabled" in event and "profile.sentinel" in event
    assert "startViewByIdOrName(profile.id" in event


def test_gemini_frame_length_is_bounded_before_narrowing_to_size_t():
    source = (Path(__file__).resolve().parents[1] / "include/gemini_live_client.h").read_text(encoding="utf-8")
    receive = source.split("int pollMessage(", 1)[1]
    assert receive.index("payloadLen > MaxRxBytes - 1U - rxPos") < receive.index(
        "ensureRxCapacity(rxPos + (size_t)payloadLen)"
    )


def test_live_cannot_start_from_a_passive_rms_trigger():
    source = (Path(__file__).resolve().parents[1] / "include/voice_manager.h").read_text(encoding="utf-8")
    assert "vadTriggerRequested" not in source
    assert "runLiveSession(true);" in source
    assert "!wakeWordTriggered && initialTextPrompt.isEmpty()" in source


def test_voice_readiness_and_wake_only_admission():
    root = Path(__file__).resolve().parents[1]
    voice = (root / "include/voice_manager.h").read_text(encoding="utf-8")
    startup = voice.split("    void begin() {", 1)[1].split("bool enqueueSpeak", 1)[0]
    assert "!audio.isRxReady() || !audio.isTxReady()" in startup
    assert startup.rindex("xTaskCreatePinnedToCore") < startup.index("voiceReady.store(true)")
    assert "manualListenRequested" not in voice
    assert "bool isWakeReady() const" in voice
    api = (root / "include/wifi_api_server.h").read_text(encoding="utf-8")
    assert 'onApi("/api/listen"' not in api
    assert 'doc["wake_ready"] = voice.isWakeReady()' in api
    main = (root / "src/main.cpp").read_text(encoding="utf-8")
    manual = main.split('if (cmd == "CMD:LISTEN")', 1)[1].split("return;", 1)[0]
    assert "ERR:MANUAL_LISTEN_DISABLED" in manual
    button = (root / "include/power_manager.h").read_text(encoding="utf-8")
    assert "triggerPhysicalVoiceListen" not in button


def test_portal_is_marked_active_only_after_successful_start():
    source = (Path(__file__).resolve().parents[1] / "include/captive_portal.h").read_text(encoding="utf-8")
    startup = source.split("bool startPortal(", 1)[1].split("void stopPortal()", 1)[0]
    assert startup.index("if (!dnsOk)") < startup.index("active = true;")


def test_dated_reminders_persist_the_due_batch_before_reporting_success():
    source = (Path(__file__).resolve().parents[1] / "include/dated_reminders.h").read_text(encoding="utf-8")
    due = source.split("bool collectDue(", 1)[1].split("private:", 1)[0]
    assert "now < EarliestUtc" in due
    assert due.index("!save(remaining, lastId)") < due.index("entries.swap(remaining)")
    assert "Capacity = 16" in source


def test_timer_schedule_has_eight_slots_and_preserves_other_ids_on_cancel():
    source = (Path(__file__).resolve().parents[1] / "include/timer_schedule.h").read_text(encoding="utf-8")
    cancel = source.split("bool cancel(", 1)[1].split("RobotTimer takeDue", 1)[0]
    assert "Capacity = 8" in source
    assert "id ? findId(id) : findNext(now)" in cancel
    assert "timers[slot] = RobotTimer{}" in cancel
