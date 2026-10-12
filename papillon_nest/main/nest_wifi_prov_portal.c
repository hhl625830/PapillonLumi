#include "nest_wifi_prov_portal.h"

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_log.h"
#include "lwip/err.h"
#include "lwip/ip_addr.h"
#include "lwip/pbuf.h"
#include "lwip/tcpip.h"
#include "lwip/udp.h"
#include "nest_radio_coex.h"
#include "nest_wifi.h"

#define PORTAL_FORM_BODY_MAX 320U
#define PORTAL_HTTPD_HANDLERS 16U
#define PORTAL_DNS_PORT 53U
#define PORTAL_DNS_PACKET_MAX 512U

static const char *TAG = "nest_wifi_portal";

static httpd_handle_t s_httpd;
static struct udp_pcb *s_dns_pcb;
static atomic_bool s_active = ATOMIC_VAR_INIT(false);
static atomic_bool s_web_attempt = ATOMIC_VAR_INIT(false);
static atomic_bool s_success_page_sent = ATOMIC_VAR_INIT(false);

static const char FORM_PAGE[] =
    "<!doctype html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>连接家里的 Wi-Fi</title><style>"
    "body{margin:0;background:#f5f3ee;color:#25221e;font:16px system-ui,sans-serif}"
    "main{max-width:28rem;margin:auto;padding:2rem 1.25rem}h1{font-size:1.55rem}"
    "label{display:block;margin:1rem 0 .35rem}input,button{box-sizing:border-box;width:100%;"
    "font:inherit;padding:.8rem;border:1px solid #aaa;border-radius:.65rem}"
    "button{margin-top:1.3rem;border:0;background:#25221e;color:white}"
    "small{display:block;margin-top:.45rem;color:#68635c;line-height:1.45}</style></head>"
    "<body><main><h1>连接家里的 Wi-Fi</h1><p>填写家中网络的信息。</p>"
    "<form method=\"post\" action=\"/\">"
    "<label for=\"ssid\">Wi-Fi 名称</label><input id=\"ssid\" name=\"ssid\" required "
    "autocomplete=\"off\"><small>最多 32 个 UTF-8 字节；中文通常占 3 个字节。</small>"
    "<label for=\"password\">密码</label><input id=\"password\" name=\"password\" "
    "type=\"password\" autocomplete=\"current-password\"><small>最多 64 个 UTF-8 字节；"
    "开放网络可留空。</small><button type=\"submit\">开始连接</button></form></main></body></html>";

static const char PAGE_HEAD[] =
    "<!doctype html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<style>body{margin:0;background:#f5f3ee;color:#25221e;font:16px system-ui,sans-serif}"
    "main{max-width:28rem;margin:auto;padding:2rem 1.25rem}h1{font-size:1.55rem}"
    "p{line-height:1.65}a{color:#25221e;font-weight:600}</style></head><body><main><h1>";
static const char PAGE_MID[] = "</h1><p>";
static const char PAGE_TAIL[] = "</p></main></body></html>";

static bool portal_accepting_posts(void)
{
    return atomic_load_explicit(&s_active, memory_order_acquire) &&
           nest_radio_coex_state() == NEST_COEX_PROVISIONING;
}

static esp_err_t send_html(httpd_req_t *req, const char *html)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, html, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t send_message_page(httpd_req_t *req, const char *title, const char *message,
                                   const char *refresh)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (refresh) {
        httpd_resp_set_hdr(req, "Refresh", refresh);
    }
    esp_err_t ret = httpd_resp_sendstr_chunk(req, PAGE_HEAD);
    if (ret == ESP_OK) {
        ret = httpd_resp_sendstr_chunk(req, title);
    }
    if (ret == ESP_OK) {
        ret = httpd_resp_sendstr_chunk(req, PAGE_MID);
    }
    if (ret == ESP_OK) {
        ret = httpd_resp_sendstr_chunk(req, message);
    }
    if (ret == ESP_OK) {
        ret = httpd_resp_sendstr_chunk(req, PAGE_TAIL);
    }
    if (ret == ESP_OK) {
        ret = httpd_resp_sendstr_chunk(req, NULL);
    }
    return ret;
}

static esp_err_t form_get_handler(httpd_req_t *req)
{
    if (!portal_accepting_posts()) {
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "配网页面已关闭");
    }
    return send_html(req, FORM_PAGE);
}

typedef enum {
    FORM_OK = 0,
    FORM_MALFORMED,
    FORM_SSID_MISSING,
    FORM_SSID_TOO_LONG,
    FORM_PASSWORD_TOO_LONG,
} form_result_t;

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static bool decode_form_value(const char *src, size_t src_len, char *dst, size_t dst_size,
                              bool *too_long)
{
    size_t out = 0;
    *too_long = false;
    for (size_t i = 0; i < src_len; ++i) {
        unsigned char value = (unsigned char)src[i];
        if (value == '+') {
            value = ' ';
        } else if (value == '%') {
            if (i + 2U >= src_len) {
                return false;
            }
            const int hi = hex_value(src[i + 1U]);
            const int lo = hex_value(src[i + 2U]);
            if (hi < 0 || lo < 0) {
                return false;
            }
            value = (unsigned char)((hi << 4) | lo);
            i += 2U;
        }
        if (value == '\0') {
            return false;
        }
        if (out + 1U >= dst_size) {
            *too_long = true;
            return false;
        }
        dst[out++] = (char)value;
    }
    dst[out] = '\0';
    return true;
}

static form_result_t parse_form(char *body, size_t body_len, char *ssid, char *password)
{
    bool have_ssid = false;
    bool have_password = false;
    size_t offset = 0;

    while (offset < body_len) {
        char *field = body + offset;
        char *amp = memchr(field, '&', body_len - offset);
        const size_t field_len = amp ? (size_t)(amp - field) : body_len - offset;
        char *equals = memchr(field, '=', field_len);
        if (!equals) {
            return FORM_MALFORMED;
        }

        const size_t key_len = (size_t)(equals - field);
        const char *value = equals + 1;
        const size_t value_len = field_len - key_len - 1U;
        bool too_long = false;
        if (key_len == 4U && memcmp(field, "ssid", 4U) == 0) {
            if (have_ssid || !decode_form_value(value, value_len, ssid, NEST_WIFI_SSID_LEN, &too_long)) {
                return too_long ? FORM_SSID_TOO_LONG : FORM_MALFORMED;
            }
            have_ssid = true;
        } else if (key_len == 8U && memcmp(field, "password", 8U) == 0) {
            if (have_password ||
                !decode_form_value(value, value_len, password, NEST_WIFI_PASS_LEN, &too_long)) {
                return too_long ? FORM_PASSWORD_TOO_LONG : FORM_MALFORMED;
            }
            have_password = true;
        }

        offset += field_len + (amp ? 1U : 0U);
    }

    if (!have_ssid || ssid[0] == '\0') {
        return FORM_SSID_MISSING;
    }
    return have_password ? FORM_OK : FORM_MALFORMED;
}

static bool form_content_type_ok(httpd_req_t *req)
{
    const size_t len = httpd_req_get_hdr_value_len(req, "Content-Type");
    if (len == 0U || len >= 64U) {
        return false;
    }
    char value[64];
    if (httpd_req_get_hdr_value_str(req, "Content-Type", value, sizeof(value)) != ESP_OK) {
        return false;
    }
    static const char expected[] = "application/x-www-form-urlencoded";
    const size_t expected_len = sizeof(expected) - 1U;
    return strncmp(value, expected, expected_len) == 0 &&
           (value[expected_len] == '\0' || value[expected_len] == ';');
}

/* Product ruling: there is deliberately no PIN or second confirmation. During
 * the user-opened 180 s window, anybody in near-field RF range who joins the
 * open hotspot can overwrite the saved home-Wi-Fi credential once. The only
 * containment is the coex-owned wall-clock window; outside PROVISIONING this
 * handler refuses the write even if an already accepted TCP request arrives. */
static esp_err_t form_post_handler(httpd_req_t *req)
{
    if (!portal_accepting_posts()) {
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "配网页面已关闭");
    }
    if (!form_content_type_ok(req)) {
        httpd_resp_set_status(req, "415 Unsupported Media Type");
        return send_message_page(req, "无法提交", "请使用页面里的表单重试。", NULL);
    }
    if (req->content_len <= 0 || (size_t)req->content_len > PORTAL_FORM_BODY_MAX) {
        return httpd_resp_send_err(req, HTTPD_413_CONTENT_TOO_LARGE, "表单内容过长");
    }

    char body[PORTAL_FORM_BODY_MAX + 1U];
    size_t received = 0;
    while (received < (size_t)req->content_len) {
        const int count = httpd_req_recv(req, body + received, (size_t)req->content_len - received);
        if (count <= 0) {
            return httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "表单接收失败");
        }
        received += (size_t)count;
    }
    body[received] = '\0';

    char ssid[NEST_WIFI_SSID_LEN] = {0};
    char password[NEST_WIFI_PASS_LEN] = {0};
    const form_result_t parsed = parse_form(body, received, ssid, password);
    switch (parsed) {
    case FORM_SSID_MISSING:
        return send_message_page(req, "还差一项", "请填写 Wi-Fi 名称后再提交。<br><a href=\"/\">返回修改</a>", NULL);
    case FORM_SSID_TOO_LONG:
        return send_message_page(req, "Wi-Fi 名称过长", "名称最多 32 个 UTF-8 字节，中文通常占 3 个字节。<br><a href=\"/\">返回修改</a>", NULL);
    case FORM_PASSWORD_TOO_LONG:
        return send_message_page(req, "密码过长", "密码最多 64 个 UTF-8 字节。<br><a href=\"/\">返回修改</a>", NULL);
    case FORM_MALFORMED:
        return send_message_page(req, "表单有误", "请返回页面重新填写。<br><a href=\"/\">返回修改</a>", NULL);
    case FORM_OK:
        break;
    }

    /* Re-check after receiving the body: the one 180 s clock may have expired
     * while a slow phone was uploading, and an expired request must not write. */
    if (!portal_accepting_posts()) {
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "配网页面已关闭");
    }

    const esp_err_t ret = nest_wifi_connect(ssid, password);
    memset(password, 0, sizeof(password));
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "could not store/dial submitted network: %s", esp_err_to_name(ret));
        return send_message_page(req, "没有保存成功", "设备暂时无法保存这次信息，请重新提交。<br><a href=\"/\">返回修改</a>", NULL);
    }

    atomic_store_explicit(&s_success_page_sent, false, memory_order_release);
    atomic_store_explicit(&s_web_attempt, true, memory_order_release);
    ESP_LOGI(TAG, "web credential accepted for \"%s\"", ssid);

    httpd_resp_set_status(req, "303 See Other");
    httpd_resp_set_hdr(req, "Location", "/result");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t result_get_handler(httpd_req_t *req)
{
    if (!portal_accepting_posts()) {
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "配网页面已关闭");
    }
    if (!atomic_load_explicit(&s_web_attempt, memory_order_acquire)) {
        return send_html(req, FORM_PAGE);
    }

    switch (nest_wifi_get_state()) {
    case NEST_WIFI_STATE_CONNECTED: {
        const esp_err_t ret = send_message_page(
            req, "已经连上", "设备正在切换到家里的 Wi-Fi，手机会从这个热点断开。现在可以关闭本页。", NULL);
        if (ret == ESP_OK) {
            atomic_store_explicit(&s_success_page_sent, true, memory_order_release);
        }
        return ret;
    }
    case NEST_WIFI_STATE_FAILED:
        /* This web path never advances the manager's protocomm state machine,
         * so it does not need that machine reset to accept another POST. The
         * official App path still uses reset_wifi_sm_state_on_failure(). */
        return send_message_page(req, "没有连上", "密码可能不对。热点仍会保留到本次操作结束，可以修改后再试。<br><a href=\"/\">返回修改</a>", NULL);
    case NEST_WIFI_STATE_CONNECTING:
        return send_message_page(req, "正在连接", "正在尝试连接家里的 Wi-Fi，请稍候。", "2; url=/result");
    case NEST_WIFI_STATE_DISABLED:
    case NEST_WIFI_STATE_IDLE:
    default:
        return send_html(req, FORM_PAGE);
    }
}

static const char *const PROBE_URIS[] = {
    "/generate_204",
    "/hotspot-detect.html",
    "/connecttest.txt",
    "/ncsi.txt",
    "/fwlink",
};

static esp_err_t register_http_handlers(void)
{
    const httpd_uri_t root_get = {
        .uri = "/",
        .method = HTTP_GET,
        .handler = form_get_handler,
    };
    const httpd_uri_t root_post = {
        .uri = "/",
        .method = HTTP_POST,
        .handler = form_post_handler,
    };
    const httpd_uri_t result_get = {
        .uri = "/result",
        .method = HTTP_GET,
        .handler = result_get_handler,
    };

    esp_err_t ret = httpd_register_uri_handler(s_httpd, &root_get);
    if (ret == ESP_OK) {
        ret = httpd_register_uri_handler(s_httpd, &root_post);
    }
    if (ret == ESP_OK) {
        ret = httpd_register_uri_handler(s_httpd, &result_get);
    }
    for (size_t i = 0; ret == ESP_OK && i < sizeof(PROBE_URIS) / sizeof(PROBE_URIS[0]); ++i) {
        const httpd_uri_t probe = {
            .uri = PROBE_URIS[i],
            .method = HTTP_GET,
            .handler = form_get_handler,
        };
        ret = httpd_register_uri_handler(s_httpd, &probe);
    }
    return ret;
}

static uint16_t dns_read_u16(const uint8_t *bytes)
{
    return (uint16_t)(((uint16_t)bytes[0] << 8) | bytes[1]);
}

static void dns_write_u16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)(value >> 8);
    bytes[1] = (uint8_t)value;
}

static void dns_recv(void *arg, struct udp_pcb *pcb, struct pbuf *request,
                     const ip_addr_t *source, u16_t source_port)
{
    (void)arg;
    if (!request) {
        return;
    }

    uint8_t response[PORTAL_DNS_PACKET_MAX];
    const size_t request_len = request->tot_len;
    if (request_len < 17U || request_len > sizeof(response) ||
        pbuf_copy_partial(request, response, (u16_t)request_len, 0) != request_len) {
        pbuf_free(request);
        return;
    }

    if ((response[2] & 0x80U) != 0U || (response[2] & 0x78U) != 0U ||
        dns_read_u16(&response[4]) != 1U) {
        pbuf_free(request);
        return;
    }

    size_t offset = 12U;
    bool name_complete = false;
    while (offset < request_len) {
        const uint8_t label_len = response[offset++];
        if (label_len == 0U) {
            name_complete = true;
            break;
        }
        if (label_len > 63U || offset + label_len > request_len) {
            break;
        }
        offset += label_len;
    }
    if (!name_complete || offset + 4U > request_len) {
        pbuf_free(request);
        return;
    }

    const uint16_t query_type = dns_read_u16(&response[offset]);
    const uint16_t query_class = dns_read_u16(&response[offset + 2U]);
    const bool answer_a = query_type == 1U && query_class == 1U;
    const size_t question_end = offset + 4U;
    const size_t response_len = question_end + (answer_a ? 16U : 0U);
    if (response_len > sizeof(response)) {
        pbuf_free(request);
        return;
    }

    /* QR + authoritative answer, preserving only the client's recursion-desired
     * bit. No recursion is offered; every A name maps to the SoftAP gateway. */
    response[2] = (uint8_t)(0x84U | (response[2] & 0x01U));
    response[3] = 0U;
    dns_write_u16(&response[4], 1U);
    dns_write_u16(&response[6], answer_a ? 1U : 0U);
    dns_write_u16(&response[8], 0U);
    dns_write_u16(&response[10], 0U);

    if (answer_a) {
        uint8_t *answer = &response[question_end];
        answer[0] = 0xC0U;
        answer[1] = 0x0CU;
        dns_write_u16(&answer[2], 1U);
        dns_write_u16(&answer[4], 1U);
        answer[6] = 0U;
        answer[7] = 0U;
        answer[8] = 0U;
        answer[9] = 0U;
        dns_write_u16(&answer[10], 4U);
        answer[12] = 192U;
        answer[13] = 168U;
        answer[14] = 4U;
        answer[15] = 1U;
    }

    struct pbuf *reply = pbuf_alloc(PBUF_TRANSPORT, (u16_t)response_len, PBUF_RAM);
    if (reply) {
        if (pbuf_take(reply, response, (u16_t)response_len) == ERR_OK) {
            (void)udp_sendto(pcb, reply, source, source_port);
        }
        pbuf_free(reply);
    }
    pbuf_free(request);
}

typedef struct {
    struct udp_pcb *pcb;
    err_t error;
} dns_start_context_t;

static void dns_start_on_tcpip(void *arg)
{
    dns_start_context_t *context = (dns_start_context_t *)arg;
    context->pcb = udp_new_ip_type(IPADDR_TYPE_V4);
    if (!context->pcb) {
        context->error = ERR_MEM;
        return;
    }
    context->error = udp_bind(context->pcb, IP_ANY_TYPE, PORTAL_DNS_PORT);
    if (context->error != ERR_OK) {
        udp_remove(context->pcb);
        context->pcb = NULL;
        return;
    }
    udp_recv(context->pcb, dns_recv, NULL);
}

static void dns_stop_on_tcpip(void *arg)
{
    udp_remove((struct udp_pcb *)arg);
}

static esp_err_t dns_start(void)
{
    if (s_dns_pcb) {
        return ESP_OK;
    }
    dns_start_context_t context = {
        .pcb = NULL,
        .error = ERR_OK,
    };
    const err_t callback_error = tcpip_callback_wait(dns_start_on_tcpip, &context);
    if (callback_error != ERR_OK || context.error != ERR_OK || !context.pcb) {
        ESP_LOGE(TAG, "DNS responder start failed (callback=%d bind=%d)", callback_error, context.error);
        return ESP_FAIL;
    }
    s_dns_pcb = context.pcb;
    return ESP_OK;
}

static void dns_stop(void)
{
    if (!s_dns_pcb) {
        return;
    }
    struct udp_pcb *pcb = s_dns_pcb;
    if (tcpip_callback_wait(dns_stop_on_tcpip, pcb) == ERR_OK) {
        s_dns_pcb = NULL;
    } else {
        ESP_LOGW(TAG, "DNS responder stop callback failed");
    }
}

esp_err_t nest_wifi_prov_portal_start(void)
{
    if (s_httpd) {
        return ESP_OK;
    }

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = PORTAL_HTTPD_HANDLERS;
    config.max_open_sockets = 3;
    config.lru_purge_enable = true;
    /* Exact matching is deliberate. In particular, GET / is not a wildcard and
     * cannot intercept the POST /proto-* handlers registered afterwards by
     * protocomm on this same server. */
    config.uri_match_fn = NULL;

    esp_err_t ret = httpd_start(&s_httpd, &config);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "HTTP server start failed: %s", esp_err_to_name(ret));
        return ret;
    }
    ret = register_http_handlers();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "HTTP handler registration failed: %s", esp_err_to_name(ret));
        httpd_stop(s_httpd);
        s_httpd = NULL;
        return ret;
    }
    ret = dns_start();
    if (ret != ESP_OK) {
        httpd_stop(s_httpd);
        s_httpd = NULL;
        return ret;
    }

    atomic_store_explicit(&s_active, false, memory_order_release);
    atomic_store_explicit(&s_web_attempt, false, memory_order_release);
    atomic_store_explicit(&s_success_page_sent, false, memory_order_release);
    ESP_LOGI(TAG, "portal HTTP and wildcard-A DNS ready");
    return ESP_OK;
}

void nest_wifi_prov_portal_stop(void)
{
    atomic_store_explicit(&s_active, false, memory_order_release);
    dns_stop();
    if (s_httpd) {
        const esp_err_t ret = httpd_stop(s_httpd);
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "HTTP server stop failed: %s", esp_err_to_name(ret));
        }
        s_httpd = NULL;
    }
    atomic_store_explicit(&s_web_attempt, false, memory_order_release);
    atomic_store_explicit(&s_success_page_sent, false, memory_order_release);
}

void nest_wifi_prov_portal_set_active(bool active)
{
    atomic_store_explicit(&s_active, active, memory_order_release);
}

void *nest_wifi_prov_portal_httpd_handle_ref(void)
{
    return &s_httpd;
}

bool nest_wifi_prov_portal_finish_ready(void)
{
    return !atomic_load_explicit(&s_web_attempt, memory_order_acquire) ||
           atomic_load_explicit(&s_success_page_sent, memory_order_acquire);
}

void nest_wifi_prov_portal_note_protocomm_submission(void)
{
    atomic_store_explicit(&s_web_attempt, false, memory_order_release);
    atomic_store_explicit(&s_success_page_sent, false, memory_order_release);
}
