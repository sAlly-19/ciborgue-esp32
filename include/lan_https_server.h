#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <atomic>
#include <functional>
#include <vector>
#include "lan_tls_identity.h"

class LanHttpsServer {
public:
    enum class Method { Get, Post, Options };

    bool begin(LanTlsIdentity& identity, IPAddress stationAddress, const String& token);
    bool isStarted() const { return handle != nullptr; }
    void setStationAddress(IPAddress address) { stationIp.store(static_cast<uint32_t>(address)); }
    void poll();
    void on(const char* path, Method method, std::function<void()> callback);
    String arg(const char* name) const;
    String authorization() const;
    uint32_t remoteAddress() const;
    void send(int status, const char* type = "text/plain", const String& body = "");

private:
    struct Route {
        const char* path;
        Method method;
        std::function<void()> callback;
    };
    struct Request;

    static int receive(void* rawRequest);
    friend struct LanHttpsEspAdapter;

    std::vector<Route> routes;
    Request* current = nullptr;
    QueueHandle_t queue = nullptr;
    void* handle = nullptr;
    String expectedAuthorization;
    std::atomic<uint32_t> stationIp{0};
};
