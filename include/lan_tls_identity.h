#pragma once

#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_system.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/sha256.h>
#include <mbedtls/x509_crt.h>

class LanTlsIdentity {
public:
    bool ensure() {
        if (fingerprint[0]) return true;

        Preferences storage;
        if (!storage.begin("lan-tls", false)) return false;
        bool loaded = false;
        if (storage.isKey("identity-v1")) {
            loaded = storage.getBytesLength("identity-v1") == sizeof(identity) &&
                     storage.getBytes("identity-v1", &identity, sizeof(identity)) == sizeof(identity);
        } else if (WiFi.status() == WL_CONNECTED && generate()) {
            loaded = storage.putBytes("identity-v1", &identity, sizeof(identity)) == sizeof(identity);
        }
        storage.end();
        return loaded && validate();
    }

    const char* certificate() const { return identity.certificate; }
    const char* privateKey() const { return identity.privateKey; }
    const char* sha256Fingerprint() const { return fingerprint; }

private:
    struct {
        char certificate[768]{};
        char privateKey[256]{};
    } identity;
    char fingerprint[65]{};

    static int entropy(void*, unsigned char* out, size_t len) {
        // Wi-Fi enables the ESP32 hardware RNG entropy source.
        if (WiFi.status() != WL_CONNECTED) return MBEDTLS_ERR_CTR_DRBG_ENTROPY_SOURCE_FAILED;
        esp_fill_random(out, len);
        return 0;
    }

    bool generate() {
        mbedtls_ctr_drbg_context rng;
        mbedtls_pk_context key;
        mbedtls_x509write_cert cert;
        mbedtls_mpi serial;
        mbedtls_ctr_drbg_init(&rng);
        mbedtls_pk_init(&key);
        mbedtls_x509write_crt_init(&cert);
        mbedtls_mpi_init(&serial);

        mbedtls_x509write_crt_set_version(&cert, MBEDTLS_X509_CRT_VERSION_3);
        mbedtls_x509write_crt_set_md_alg(&cert, MBEDTLS_MD_SHA256);
        mbedtls_x509write_crt_set_subject_key(&cert, &key);
        mbedtls_x509write_crt_set_issuer_key(&cert, &key);
        unsigned char serialBytes[16];
        bool ok =
            mbedtls_ctr_drbg_seed(&rng, entropy, nullptr, nullptr, 0) == 0 &&
            mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) == 0 &&
            mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key),
                                mbedtls_ctr_drbg_random, &rng) == 0 &&
            mbedtls_ctr_drbg_random(&rng, serialBytes, sizeof(serialBytes)) == 0;
        if (ok) {
            serialBytes[0] = (serialBytes[0] & 0x7f) | 1;
            ok = mbedtls_mpi_read_binary(&serial, serialBytes, sizeof(serialBytes)) == 0 &&
                 mbedtls_x509write_crt_set_serial(&cert, &serial) == 0 &&
                 mbedtls_x509write_crt_set_subject_name(&cert, "CN=Ciborgue LAN") == 0 &&
                 mbedtls_x509write_crt_set_issuer_name(&cert, "CN=Ciborgue LAN") == 0 &&
                 mbedtls_x509write_crt_set_validity(&cert, "20250101000000", "20450101000000") == 0 &&
                 mbedtls_x509write_crt_set_key_usage(&cert, MBEDTLS_X509_KU_DIGITAL_SIGNATURE) == 0 &&
                 mbedtls_x509write_crt_pem(&cert, reinterpret_cast<unsigned char*>(identity.certificate),
                                          sizeof(identity.certificate), mbedtls_ctr_drbg_random, &rng) == 0 &&
                 mbedtls_pk_write_key_pem(&key, reinterpret_cast<unsigned char*>(identity.privateKey),
                                          sizeof(identity.privateKey)) == 0;
        }

        mbedtls_mpi_free(&serial);
        mbedtls_x509write_crt_free(&cert);
        mbedtls_pk_free(&key);
        mbedtls_ctr_drbg_free(&rng);
        return ok;
    }

    bool validate() {
        const size_t certLength = strnlen(identity.certificate, sizeof(identity.certificate));
        const size_t keyLength = strnlen(identity.privateKey, sizeof(identity.privateKey));
        if (certLength == sizeof(identity.certificate) || keyLength == sizeof(identity.privateKey)) {
            return false;
        }
        mbedtls_x509_crt cert;
        mbedtls_pk_context key;
        mbedtls_x509_crt_init(&cert);
        mbedtls_pk_init(&key);
        unsigned char hash[32];
        const bool ok =
            mbedtls_x509_crt_parse(&cert, reinterpret_cast<const unsigned char*>(identity.certificate),
                                  certLength + 1) == 0 &&
            mbedtls_pk_parse_key(&key, reinterpret_cast<const unsigned char*>(identity.privateKey),
                                 keyLength + 1, nullptr, 0) == 0 &&
            mbedtls_pk_check_pair(&cert.pk, &key) == 0 &&
            mbedtls_sha256_ret(cert.raw.p, cert.raw.len, hash, 0) == 0;
        if (ok) {
            for (size_t i = 0; i < sizeof(hash); ++i) {
                snprintf(fingerprint + 2 * i, 3, "%02x", static_cast<unsigned>(hash[i]));
            }
        }
        mbedtls_pk_free(&key);
        mbedtls_x509_crt_free(&cert);
        return ok;
    }
};
