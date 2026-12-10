#include "lan_https_server.h"
#include "config.h"
#include <esp_https_server.h>
#include <lwip/sockets.h>
#include <freertos/semphr.h>

struct LanHttpsServer::Request {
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
};

struct LanHttpsEspAdapter {
    static esp_err_t receive(httpd_req_t* request) {
        return LanHttpsServer::receive(request);
    }
};

namespace {
const char* statusLine(int code) {
    switch (code) {
        case 200: return "200 OK";
        case 202: return "202 Accepted";
        case 204: return "204 No Content";
        case 400: return "400 Bad Request";
        case 401: return "401 Unauthorized";
        case 403: return "403 Forbidden";
        case 404: return "404 Not Found";
        case 413: return "413 Payload Too Large";
        case 429: return "429 Too Many Requests";
        case 503: return "503 Service Unavailable";
        default: return "500 Internal Server Error";
    }
}
}

bool LanHttpsServer::begin(LanTlsIdentity& identity, IPAddress stationAddress) {
    stationIp.store(static_cast<uint32_t>(stationAddress));
    if (handle) return true;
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
    return true;
}

int LanHttpsServer::receive(void* rawRequest) {
    auto* request = static_cast<httpd_req_t*>(rawRequest);
    auto& server = *static_cast<LanHttpsServer*>(request->user_ctx);
    const int fd = httpd_req_to_sockfd(request);
    sockaddr_in local{};
    socklen_t addrLen = sizeof(local);
    const uint32_t station = server.stationIp.load();
    if (!station || getsockname(fd, reinterpret_cast<sockaddr*>(&local), &addrLen) != 0 ||
        local.sin_family != AF_INET || local.sin_addr.s_addr != station) {
        httpd_resp_set_status(request, statusLine(403));
        return httpd_resp_sendstr(request, "Interface indisponivel");
    }
    if (request->content_len > HTTP_MAX_BODY_BYTES) {
        httpd_resp_set_status(request, statusLine(413));
        return httpd_resp_sendstr(request, "Payload muito grande");
    }

    Request incoming;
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
    sockaddr_in peer{};
    addrLen = sizeof(peer);
    if (getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &addrLen) == 0) {
        incoming.remote = peer.sin_addr.s_addr;
    }
    if (!incoming.body.reserve(request->content_len)) return ESP_FAIL;
    char chunk[256];
    size_t remaining = request->content_len;
    while (remaining > 0) {
        const int got = httpd_req_recv(request, chunk, min(remaining, sizeof(chunk)));
        if (got <= 0 || !incoming.body.concat(chunk, got)) return ESP_FAIL;
        remaining -= got;
    }

    // The Arduino loop remains the owner of device state and API handlers.
    // This semaphore also prevents returning while a queued pointer is live.
    incoming.done = xSemaphoreCreateBinary();
    if (!incoming.done) return ESP_FAIL;
    Request* pending = &incoming;
    if (xQueueSend(server.queue, &pending, 0) != pdTRUE) {
        vSemaphoreDelete(incoming.done);
        httpd_resp_set_status(request, statusLine(503));
        return httpd_resp_sendstr(request, "Fila ocupada");
    }
    xSemaphoreTake(incoming.done, portMAX_DELAY);
    vSemaphoreDelete(incoming.done);

    httpd_resp_set_status(request, statusLine(incoming.status));
    httpd_resp_set_type(request, incoming.type);
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, incoming.response.c_str(), incoming.response.length());
}

void LanHttpsServer::on(const char* path, Method method, std::function<void()> callback) {
    routes.push_back({path, method, std::move(callback)});
}

void LanHttpsServer::poll() {
    if (!queue || xQueueReceive(queue, &current, 0) != pdTRUE) return;
    bool found = false;
    for (const auto& route : routes) {
        if (route.method == current->method && current->path == route.path) {
            found = true;
            route.callback();
            break;
        }
    }
    if (!found) send(404, "application/json", "{\"ok\":false,\"error\":\"Endpoint nao encontrado\"}");
    auto done = current->done;
    current = nullptr;
    xSemaphoreGive(done);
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
