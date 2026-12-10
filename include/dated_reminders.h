#pragma once

#include <ArduinoJson.h>
#include <Preferences.h>
#include <time.h>
#include <vector>

// Owned by the Arduino loop, including calls made by the HTTPS request queue.
class DatedReminders {
public:
    static constexpr int64_t EarliestUtc = 1735689600;

    bool begin() {
        Preferences prefs;
        if (!prefs.begin("reminders", true)) {
            // A missing namespace is expected before the first save.
            ready = prefs.begin("reminders", false);
            if (ready) prefs.end();
            return ready;
        }
        const String raw = prefs.getString("schedule", "");
        prefs.end();
        if (raw.isEmpty()) return ready = true;

        JsonDocument data;
        if (deserializeJson(data, raw) || !data["items"].is<JsonArray>() ||
            !data["last_id"].is<uint32_t>()) return false;
        const uint32_t storedId = data["last_id"].as<uint32_t>();
        std::vector<Entry> restored;
        for (JsonObjectConst item : data["items"].as<JsonArrayConst>()) {
            const uint32_t id = item["id"] | uint32_t(0);
            const int64_t due = item["due_utc"].as<int64_t>();
            const String label = item["label"] | "";
            if (!id || id > storedId || !validDate(due) || !validLabel(label) ||
                restored.size() >= Capacity) return false;
            for (const auto& entry : restored) if (entry.id == id) return false;
            restored.push_back({id, due, label});
        }
        entries.swap(restored);
        lastId = storedId;
        return ready = true;
    }

    static bool validDate(int64_t due) {
        return due >= EarliestUtc && int64_t(static_cast<time_t>(due)) == due;
    }

    static bool validLabel(const String& label) {
        if (label.isEmpty() || label.length() > 96) return false;
        for (size_t i = 0; i < label.length(); ++i) {
            if (static_cast<unsigned char>(label[i]) < 0x20) return false;
        }
        return true;
    }

    uint32_t add(int64_t due, const String& label) {
        if (!ready || entries.size() >= Capacity || lastId == UINT32_MAX ||
            !validDate(due) || !validLabel(label)) return 0;
        const uint32_t id = lastId + 1;
        auto updated = entries;
        updated.push_back({id, due, label});
        if (!save(updated, id)) return 0;
        entries.swap(updated);
        lastId = id;
        return id;
    }

    enum class CancelResult { Removed, Missing, StorageError };

    CancelResult cancel(uint32_t id) {
        if (!ready) return CancelResult::StorageError;
        auto updated = entries;
        for (auto it = updated.begin(); it != updated.end(); ++it) {
            if (it->id != id) continue;
            updated.erase(it);
            if (!save(updated, lastId)) return CancelResult::StorageError;
            entries.swap(updated);
            return CancelResult::Removed;
        }
        return CancelResult::Missing;
    }

    void writeList(JsonArray list) const {
        for (const auto& entry : entries) {
            auto item = list.add<JsonObject>();
            writeEntry(item, entry);
            const time_t due = static_cast<time_t>(entry.due);
            tm local{};
            char formatted[24];
            if (localtime_r(&due, &local) &&
                strftime(formatted, sizeof(formatted), "%Y-%m-%d %H:%M:%S", &local)) {
                item["local_time"] = formatted;
            }
        }
    }

    bool collectDue(time_t now, JsonDocument& report, String& labels) {
        if (!ready || now < EarliestUtc) return false;
        std::vector<Entry> remaining;
        auto due = report["occurrences"].to<JsonArray>();
        for (const auto& entry : entries) {
            if (entry.due > now) {
                remaining.push_back(entry);
                continue;
            }
            writeEntry(due.add<JsonObject>(), entry);
            if (!labels.isEmpty()) labels += ", ";
            labels += entry.label;
        }
        if (due.size() == 0 || report.overflowed() || !save(remaining, lastId)) return false;
        entries.swap(remaining);
        return true;
    }

private:
    static constexpr size_t Capacity = 16;
    struct Entry { uint32_t id; int64_t due; String label; };
    std::vector<Entry> entries;
    uint32_t lastId = 0;
    bool ready = false;

    static void writeEntry(JsonObject item, const Entry& entry) {
        item["id"] = entry.id;
        item["due_utc"] = entry.due;
        item["label"] = entry.label;
    }

    static bool save(const std::vector<Entry>& records, uint32_t id) {
        JsonDocument data;
        data["last_id"] = id;
        auto list = data["items"].to<JsonArray>();
        for (const auto& record : records) writeEntry(list.add<JsonObject>(), record);
        if (data.overflowed()) return false;
        String payload;
        serializeJson(data, payload);
        if (payload.isEmpty()) return false;
        Preferences prefs;
        if (!prefs.begin("reminders", false)) return false;
        const bool ok = prefs.putString("schedule", payload) == payload.length();
        prefs.end();
        return ok;
    }
};
