from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def test_persistent_collections_publish_only_after_successful_storage():
    for path, collection in (
        ("memory_manager.h", "memories"),
        ("memory_manager.h", "tasks"),
        ("alarm_manager.h", "alarms"),
    ):
        source = (ROOT / "include" / path).read_text(encoding="utf-8")
        publication = source.split(f"{collection}.swap(updated);", 1)[0]
        assert publication.rstrip().endswith("return false;")
        assert f'"{collection}", doc)' in publication


def test_explicit_alarm_and_task_ids_do_not_fall_back_to_array_positions():
    memory = (ROOT / "include/memory_manager.h").read_text(encoding="utf-8")
    alarms = (ROOT / "include/alarm_manager.h").read_text(encoding="utf-8")
    complete = memory.split("String completeTask(", 1)[1].split("String removeTask(", 1)[0]
    remove = memory.split("String removeTask(", 1)[1].split("String clearTasks(", 1)[0]
    remove_alarm = alarms.split("String removeAlarm(", 1)[1].split("String toggleAlarm(", 1)[0]
    assert "id > 0 ? task.id == id" in complete
    assert "task.id == id" in remove and "id - 1" not in remove
    assert "alarm.id == static_cast<uint32_t>(id)" in remove_alarm
    assert "id - 1" not in remove_alarm
