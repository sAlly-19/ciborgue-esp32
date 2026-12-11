#pragma once

#include <atomic>
#include <WiFi.h>
#include <esp_bt.h>
#include <BLEDevice.h>
#include <BLESecurity.h>
#include "nvs_config.h"
#include "power_manager.h"

class BleSettings final : private BLECharacteristicCallbacks,
                          private BLEServerCallbacks,
                          private BLESecurityCallbacks {
    struct Packet {
        uint8_t version;
        uint8_t brightness;
        uint8_t volume;
        uint8_t muted;
        uint8_t idleChirps;
    };
    static_assert(sizeof(Packet) == 5, "BLE settings packet must be five bytes");

    static constexpr uint16_t disconnected = UINT16_MAX;
    NvsConfigManager& nvs;
    PowerManager& power;
    BLESecurity security;
    BLEServer* server = nullptr;
    QueueHandle_t pending = nullptr;
    std::atomic<uint16_t> connection{disconnected};
    std::atomic<bool> advertiseAgain{false};
    std::atomic<bool> acceptWrites{false};
    std::atomic<bool> portalSuspended{false};
    std::atomic<uint32_t> cached{0};
    bool btMemReleased = false;
    bool serviceReady = false;
    uint32_t pin = 0;
    Packet staged{};
    bool hasStagedSettings = false;
    uint32_t lastWriteAt = 0;

    void refresh() {
        cached.store(uint32_t(nvs.getTftBrightness()) |
                     (uint32_t(nvs.getSfxVolume()) << 8) |
                     (uint32_t(nvs.isSfxMuted()) << 16) |
                     (uint32_t(nvs.isSfxIdleEnabled()) << 24));
    }

    void onRead(BLECharacteristic* characteristic, esp_ble_gatts_cb_param_t*) override {
        const uint32_t value = cached.load();
        Packet packet{1, uint8_t(value), uint8_t(value >> 8), uint8_t(value >> 16), uint8_t(value >> 24)};
        characteristic->setValue(reinterpret_cast<uint8_t*>(&packet), sizeof(packet));
    }

    void onWrite(BLECharacteristic* characteristic, esp_ble_gatts_cb_param_t*) override {
        if (!acceptWrites.load()) return;
        const auto bytes = characteristic->getValue();
        if (bytes.size() != sizeof(Packet)) return;
        Packet packet;
        memcpy(&packet, bytes.data(), sizeof(packet));
        if (packet.version != 1 || packet.volume > 100 || packet.muted > 1 || packet.idleChirps > 1) return;
        xQueueOverwrite(pending, &packet);
    }

    void onConnect(BLEServer*, esp_ble_gatts_cb_param_t* info) override {
        connection.store(info->connect.conn_id);
    }

    void onDisconnect(BLEServer*, esp_ble_gatts_cb_param_t*) override {
        connection.store(disconnected);
        advertiseAgain.store(true);
    }

    uint32_t onPassKeyRequest() override { return pin; }
    void onPassKeyNotify(uint32_t) override {}
    bool onSecurityRequest() override { return true; }
    bool onConfirmPIN(uint32_t) override { return false; }
    void onAuthenticationComplete(esp_ble_auth_cmpl_t) override {}

public:
    BleSettings(NvsConfigManager& config, PowerManager& powerManager)
        : nvs(config), power(powerManager) {}

    void releaseBtMemoryIfDisabled() {
        if (nvs.isBleEnabled() || server || btMemReleased) return;
        esp_err_t rc = esp_bt_controller_mem_release(ESP_BT_MODE_BTDM);
        if (rc == ESP_OK) {
            btMemReleased = true;
            Serial.println("EVT:LOG=BLE desativado no boot: memoria Bluetooth liberada para audio/TLS.");
        }
        WiFi.setSleep(WIFI_PS_NONE);
    }

    void begin() {
        if (!nvs.isBleEnabled() || portalSuspended.load() || server) return;
        if (btMemReleased) {
            Serial.println("EVT:LOG=BLE salvo na NVS; reinicie o Ciborgue para iniciar o Bluetooth.");
            return;
        }
        if (!pending) pending = xQueueCreate(1, sizeof(Packet));
        if (!pending) {
            Serial.println("ERR:BLE_QUEUE");
            return;
        }

        // Coexistencia Wi-Fi + BLE no ESP-IDF exige Wi-Fi modem sleep ativo
        WiFi.setSleep(WIFI_PS_MIN_MODEM);

        pin = 100000 + esp_random() % 900000;
        BLEDevice::init("Ciborgue");
        BLEDevice::setEncryptionLevel(ESP_BLE_SEC_ENCRYPT_MITM);
        BLEDevice::setSecurityCallbacks(this);
        security.setStaticPIN(pin);
        security.setAuthenticationMode(ESP_LE_AUTH_REQ_SC_MITM_BOND);
        security.setRespEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);

        server = BLEDevice::createServer();
        if (!server) {
            Serial.println("ERR:BLE_SERVER");
            return;
        }
        server->setCallbacks(this);
        auto* service = server->createService("6c730001-18af-4d4f-9bdc-c034e99e1400");
        if (!service) {
            Serial.println("ERR:BLE_SERVICE");
            return;
        }
        auto* characteristic = service->createCharacteristic(
            "6c730002-18af-4d4f-9bdc-c034e99e1400",
            BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_WRITE);
        if (!characteristic) {
            Serial.println("ERR:BLE_CHARACTERISTIC");
            return;
        }
        characteristic->setAccessPermissions(ESP_GATT_PERM_READ_ENC_MITM | ESP_GATT_PERM_WRITE_ENC_MITM);
        characteristic->setCallbacks(this);
        refresh();
        service->start();

        auto* advertising = BLEDevice::getAdvertising();
        if (!advertising) {
            Serial.println("ERR:BLE_ADVERTISING");
            return;
        }
        advertising->addServiceUUID(service->getUUID());
        advertising->setScanResponse(true);
        serviceReady = true;
        acceptWrites.store(true);
        advertising->start();
        Serial.println("EVT:LOG=BLE GATT iniciado e anunciando (Ciborgue).");
    }

    void setPortalSuspended(bool suspended) {
        const bool wasSuspended = portalSuspended.exchange(suspended);
        if (suspended) {
            acceptWrites.store(false);
            hasStagedSettings = false;
            if (server) {
                BLEDevice::stopAdvertising();
                xQueueReset(pending);
                const uint16_t id = connection.load();
                if (id != disconnected) server->disconnect(id);
                if (!wasSuspended) {
                    Serial.println("EVT:LOG=BLE pausado temporariamente enquanto o Portal Cativo esta aberto.");
                }
            }
            return;
        }

        if (!nvs.isBleEnabled()) return;
        acceptWrites.store(serviceReady);
        if (!server) {
            begin();
        } else if (wasSuspended && !isConnected()) {
            BLEDevice::startAdvertising();
            Serial.println("EVT:LOG=BLE retomado apos encerramento do Portal Cativo.");
        }
    }

    void setEnabled(bool enabled) {
        const bool alreadyEnabled = nvs.isBleEnabled();
        nvs.saveBleEnabled(enabled);
        const bool suspended = portalSuspended.load();
        acceptWrites.store(enabled && !suspended && serviceReady);
        if (enabled) {
            if (btMemReleased) {
                Serial.println("EVT:LOG=BLE salvo na NVS; reinicie o Ciborgue para iniciar o Bluetooth.");
                return;
            }
            if (suspended) return;
            if (!server) begin();
            else if (!alreadyEnabled && !isConnected()) BLEDevice::startAdvertising();
        } else if (server) {
            hasStagedSettings = false;
            BLEDevice::stopAdvertising();
            xQueueReset(pending);
            const uint16_t id = connection.load();
            if (id != disconnected) server->disconnect(id);
        }
    }

    void update() {
        if (!serviceReady) return;
        const bool shouldAdvertise = advertiseAgain.exchange(false);
        if (!nvs.isBleEnabled() || portalSuspended.load()) {
            hasStagedSettings = false;
            xQueueReset(pending);
            return;
        }
        if (shouldAdvertise && !isConnected()) BLEDevice::startAdvertising();
        if (xQueueReceive(pending, &staged, 0) == pdTRUE) {
            hasStagedSettings = true;
            lastWriteAt = millis();
        }
        if (hasStagedSettings && millis() - lastWriteAt >= 500UL) {
            hasStagedSettings = false;
            power.setDisplayBrightness(staged.brightness);
            if (staged.volume != nvs.getSfxVolume()) nvs.saveSfxVolume(staged.volume);
            if (bool(staged.muted) != nvs.isSfxMuted()) nvs.saveSfxMuted(staged.muted);
            if (bool(staged.idleChirps) != nvs.isSfxIdleEnabled()) nvs.saveSfxIdleEnabled(staged.idleChirps);
        }
        refresh();
    }

    bool isConnected() const { return connection.load() != disconnected; }
    bool isReady() const { return serviceReady && acceptWrites.load(); }
    uint32_t getPin() const { return pin; }
};
