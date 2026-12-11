#include "lan_https_server.h"
#include <new>
#include <memory>
#include "config.h"
#include <esp_heap_caps.h>
#include <esp_https_server.h>
#include <lwip/sockets.h>
#include <freertos/semphr.h>

struct LanHttpsServer::Request {
    enum class Phase : uint8_t { Queued, Running, Canceled, Finished };
    Method method;
    String path;
    String query;
    String bearer;
    String body;
    uint32_t remote = 0;
    int status = 500;
    const char* type = "application/json";
    String response = "{\"ok\":false,\"error\":\"Erro interno\"}";
    SemaphoreHandle_t done = nullptr;
    std::atomic<Phase> phase{Phase::Queued};
    std::atomic<unsigned> references{1};

    void retain() { references.fetch_add(1); }
    void release() {
        if (references.fetch_sub(1) != 1) return;
        if (done) vSemaphoreDelete(done);
        delete this;
    }
};

struct LanHttpsEspAdapter {
    static esp_err_t receive(httpd_req_t* request) {
        return LanHttpsServer::receive(request);
    }
};

namespace {
std::atomic<uint32_t> missedAllocationCount{0};
std::atomic<uint32_t> missedAllocationBytes{0};
std::atomic<uint32_t> missedAllocationCaps{0};

void recordAllocationFailure(size_t bytes, uint32_t caps, const char*) {
    missedAllocationBytes.store(bytes);
    missedAllocationCaps.store(caps);
    missedAllocationCount.fetch_add(1);
}

void logHttpsHeap(const char* event, uint32_t request = 0, uint32_t caps = 0, uint32_t failures = 0) {
    constexpr uint32_t internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    Serial.printf("EVT:LOG=[HTTPS_HEAP] event=%s request=%lu caps=0x%lx failures=%lu "
                  "internal_free=%u internal_largest=%u psram_free=%u psram_largest=%u\n",
                  event, (unsigned long)request, (unsigned long)caps, (unsigned long)failures,
                  (unsigned)heap_caps_get_free_size(internal),
                  (unsigned)heap_caps_get_largest_free_block(internal),
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}

uint32_t socketIpv4Address(const sockaddr_storage& address) {
    if (address.ss_family == AF_INET) {
        return reinterpret_cast<const sockaddr_in&>(address).sin_addr.s_addr;
    }
#if LWIP_IPV6
    if (address.ss_family == AF_INET6) {
        const auto& mapped = reinterpret_cast<const sockaddr_in6&>(address).sin6_addr;
        constexpr unsigned char ipv4MappedPrefix[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
        if (memcmp(mapped.s6_addr, ipv4MappedPrefix, sizeof(ipv4MappedPrefix)) == 0) {
            uint32_t ipv4;
            memcpy(&ipv4, mapped.s6_addr + sizeof(ipv4MappedPrefix), sizeof(ipv4));
            return ipv4;
        }
    }
#endif
    return 0;
}

const char* statusLine(int code) {
    switch (code) {
        case 200: return "200 OK";
        case 202: return "202 Accepted";
        case 204: return "204 No Content";
        case 400: return "400 Bad Request";
        case 401: return "401 Unauthorized";
        case 403: return "403 Forbidden";
        case 408: return "408 Request Timeout";
        case 404: return "404 Not Found";
        case 413: return "413 Payload Too Large";
        case 429: return "429 Too Many Requests";
        case 503: return "503 Service Unavailable";
        case 504: return "504 Gateway Timeout";
        default: return "500 Internal Server Error";
    }
}
}

bool LanHttpsServer::begin(LanTlsIdentity& identity, IPAddress stationAddress, const String& token) {
    stationIp.store(static_cast<uint32_t>(stationAddress));
    if (handle) return true;
    if (token.isEmpty()) return false;
    expectedAuthorization = token;
    if (!identity.ensure()) return false;
    if (!queue) queue = xQueueCreate(1, sizeof(Request*));
    if (!queue) return false;

    httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
    config.httpd.stack_size = 10240;
    config.httpd.max_open_sockets = 2;
    config.httpd.lru_purge_enable = true;
    config.httpd.recv_wait_timeout = 2;
    config.httpd.send_wait_timeout = 2;
    config.httpd.uri_match_fn = httpd_uri_match_wildcard;
    config.cacert_pem = reinterpret_cast<const uint8_t*>(identity.certificate());
    config.cacert_len = strlen(identity.certificate()) + 1;
    config.prvtkey_pem = reinterpret_cast<const uint8_t*>(identity.privateKey());
    config.prvtkey_len = strlen(identity.privateKey()) + 1;

    static bool diagnosticsRegistered = false;
    if (!diagnosticsRegistered) {
        diagnosticsRegistered = heap_caps_register_failed_alloc_callback(recordAllocationFailure) == ESP_OK;
        if (!diagnosticsRegistered) Serial.println("EVT:LOG=[HTTPS_HEAP] callback_registration_failed");
    }
    httpd_handle_t server = nullptr;
    if (httpd_ssl_start(&server, &config) != ESP_OK) return false;
    for (auto method : {HTTP_GET, HTTP_POST, HTTP_OPTIONS}) {
        httpd_uri_t route{};
        route.uri = "/api/*";
        route.method = method;
        route.handler = LanHttpsEspAdapter::receive;
        route.user_ctx = this;
        if (httpd_register_uri_handler(server, &route) != ESP_OK) {
            httpd_ssl_stop(server);
            return false;
        }
    }
    handle = server;
    logHttpsHeap("server_ready");
    return true;
}

int LanHttpsServer::receive(void* rawRequest) {
    auto* request = static_cast<httpd_req_t*>(rawRequest);
    auto& server = *static_cast<LanHttpsServer*>(request->user_ctx);
    const int fd = httpd_req_to_sockfd(request);
    sockaddr_storage local{};
    socklen_t addrLen = sizeof(local);
    const uint32_t station = server.stationIp.load();
    if (!station || getsockname(fd, reinterpret_cast<sockaddr*>(&local), &addrLen) != 0 ||
        socketIpv4Address(local) != station) {
        httpd_resp_set_status(request, statusLine(403));
        const esp_err_t sent = httpd_resp_sendstr(request, "Interface indisponivel");
        return request->content_len ? ESP_FAIL : sent;
    }
    if (request->content_len > HTTP_MAX_BODY_BYTES) {
        httpd_resp_set_status(request, statusLine(413));
        httpd_resp_sendstr(request, "Payload muito grande");
        return ESP_FAIL;
    }

    const auto releaseRequest = [](Request* incoming) { incoming->release(); };
    std::unique_ptr<Request, decltype(releaseRequest)> owned(
        new (std::nothrow) Request(), releaseRequest);
    if (!owned) {
        httpd_resp_set_status(request, statusLine(503));
        return httpd_resp_sendstr(request, "Memoria indisponivel");
    }
    Request& incoming = *owned;
    incoming.method = request->method == HTTP_GET ? Method::Get :
                      request->method == HTTP_POST ? Method::Post : Method::Options;
    incoming.path = request->uri;
    const int queryStart = incoming.path.indexOf('?');
    if (queryStart >= 0) {
        incoming.query = incoming.path.substring(queryStart + 1);
        incoming.path.remove(queryStart);
    }
    char authorization[128];
    if (httpd_req_get_hdr_value_str(request, "Authorization", authorization,
                                    sizeof(authorization)) == ESP_OK) {
        incoming.bearer = authorization;
    }
    if (incoming.method != Method::Options) {
        const String& expected = server.expectedAuthorization;
        incoming.bearer.trim();
        const bool validScheme = incoming.bearer.substring(0, 7).equalsIgnoreCase("bearer ");
        String provided = incoming.bearer.substring(7);
        provided.trim();
        uint8_t mismatch = !validScheme || provided.length() != expected.length();
        for (size_t i = 0; i < expected.length(); ++i) {
            mismatch |= expected[i] ^ provided.charAt(i);
        }
        if (mismatch) {
            httpd_resp_set_status(request, statusLine(401));
            httpd_resp_set_type(request, "application/json");
            const esp_err_t sent = httpd_resp_sendstr(request, "{\"ok\":false,\"error\":\"Nao autorizado\"}");
            return request->content_len ? ESP_FAIL : sent;
        }
    }
    sockaddr_storage peer{};
    addrLen = sizeof(peer);
    if (getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &addrLen) == 0) {
        incoming.remote = socketIpv4Address(peer);
    }
    if (!incoming.body.reserve(request->content_len)) return ESP_FAIL;
    char chunk[256];
    size_t remaining = request->content_len;
    const auto receiveStartedAt = millis();
    while (remaining > 0) {
        if (millis() - receiveStartedAt >= 3000UL) {
            httpd_resp_set_status(request, statusLine(408));
            httpd_resp_sendstr(request, "Prazo de leitura esgotado");
            return ESP_FAIL;
        }
        const int got = httpd_req_recv(request, chunk, min(remaining, sizeof(chunk)));
        if (got <= 0 || !incoming.body.concat(chunk, got)) return ESP_FAIL;
        remaining -= got;
    }

    // The transport and Arduino loop each retain the request until they finish.
    incoming.done = xSemaphoreCreateBinary();
    if (!incoming.done) return ESP_FAIL;
    Request* pending = &incoming;
    incoming.retain();
    if (xQueueSend(server.queue, &pending, 0) != pdTRUE) {
        incoming.release();
        httpd_resp_set_status(request, statusLine(503));
        return httpd_resp_sendstr(request, "Fila ocupada");
    }
    if (xSemaphoreTake(incoming.done, pdMS_TO_TICKS(5000)) != pdTRUE) {
        Request::Phase phase = Request::Phase::Queued;
        const bool canceled = incoming.phase.compare_exchange_strong(phase, Request::Phase::Canceled);
        httpd_resp_set_status(request, statusLine(504));
        httpd_resp_set_type(request, "application/json");
        return httpd_resp_sendstr(request, canceled
            ? "{\"ok\":false,\"status\":\"canceled\",\"error\":\"Prazo da fila esgotado\"}"
            : "{\"ok\":false,\"status\":\"unknown\",\"error\":\"Prazo da resposta esgotado\"}");
    }

    httpd_resp_set_status(request, statusLine(incoming.status));
    httpd_resp_set_type(request, incoming.type);
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, incoming.response.c_str(), incoming.response.length());
}

void LanHttpsServer::on(const char* path, Method method, std::function<void()> callback) {
    routes.push_back({path, method, std::move(callback)});
}

void LanHttpsServer::poll() {
    const uint32_t failures = missedAllocationCount.exchange(0);
    if (failures) {
        logHttpsHeap("allocation_failed", missedAllocationBytes.load(), missedAllocationCaps.load(), failures);
    }
    if (!queue || xQueueReceive(queue, &current, 0) != pdTRUE) return;
    Request::Phase phase = Request::Phase::Queued;
    if (!current->phase.compare_exchange_strong(phase, Request::Phase::Running)) {
        Request* canceled = current;
        current = nullptr;
        canceled->release();
        return;
    }
    bool found = false;
    for (const auto& route : routes) {
        if (route.method == current->method && current->path == route.path) {
            found = true;
            route.callback();
            break;
        }
    }
    if (!found) send(404, "application/json", "{\"ok\":false,\"error\":\"Endpoint nao encontrado\"}");
    Request* finished = current;
    current = nullptr;
    finished->phase.store(Request::Phase::Finished);
    xSemaphoreGive(finished->done);
    finished->release();
}

String LanHttpsServer::arg(const char* name) const {
    if (strcmp(name, "plain") == 0) return current->body;
    char value[96];
    if (httpd_query_key_value(current->query.c_str(), name, value, sizeof(value)) == ESP_OK) {
        return value;
    }
    return "";
}

String LanHttpsServer::authorization() const { return current->bearer; }
uint32_t LanHttpsServer::remoteAddress() const { return current->remote; }

void LanHttpsServer::send(int status, const char* type, const String& body) {
    current->status = status;
    current->type = type;
    current->response = body;
}
