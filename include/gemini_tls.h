#pragma once

#include <time.h>
#include <WiFiClientSecure.h>

extern const uint8_t espTrustBundle[] asm("_binary_x509_crt_bundle_start");

class GeminiTlsClient : public WiFiClientSecure {
public:
    static void begin() {
        // Arduino 2.0.14 uses a process-wide certificate index. Set it
        // once in setup(), before the REST and Live tasks can connect.
        WiFiClientSecure bundleInitializer;
        bundleInitializer.setCACertBundle(espTrustBundle);
    }

    static bool clockReady() {
        constexpr time_t earliestProvisioningTime = 1735689600; // 2025-01-01 UTC
        return time(nullptr) >= earliestProvisioningTime;
    }

    GeminiTlsClient() {
        // Selecting the already initialized bundle avoids rebuilding its
        // shared index during another client's handshake.
        _use_ca_bundle = true;
    }
};
