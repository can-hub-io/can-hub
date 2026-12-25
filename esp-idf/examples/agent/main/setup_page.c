#include "setup_page.h"

#include <stdatomic.h>
#include <string.h>

#include <esp_http_server.h>
#include <esp_log.h>

#include "can_hub_agent.h"
#include "form.h"

#define FORM_SIZE 1536
#define DATA_SIZE 3072

extern const char page_start[] asm("_binary_setup_html_start");
extern const char page_end[] asm("_binary_setup_html_end");

static const char *const tag = "setup";

static SetupPageConfig page;
static atomic_bool done;

static esp_err_t sendPage(httpd_req_t *request);
static esp_err_t sendData(httpd_req_t *request);
static esp_err_t takeForm(httpd_req_t *request);
static esp_err_t redirectToPage(httpd_req_t *request, httpd_err_code_t error);
static bool readBody(httpd_req_t *request, char *body, size_t body_size);
static esp_err_t refuse(httpd_req_t *request, const char *problem);

/* ---------- public ---------- */

bool SetupPage_Serve(const SetupPageConfig *config)
{
    static const httpd_uri_t handlers[] = {
        { .uri = "/", .method = HTTP_GET, .handler = sendPage },
        { .uri = "/settings", .method = HTTP_GET, .handler = sendData },
        { .uri = "/settings", .method = HTTP_POST, .handler = takeForm },
    };
    httpd_config_t options = HTTPD_DEFAULT_CONFIG();
    httpd_handle_t server;
    uint8_t i;

    page = *config;
    options.lru_purge_enable = true;
    if (httpd_start(&server, &options) != ESP_OK) {
        return false;
    }
    for(i=0; i<sizeof(handlers)/sizeof(handlers[0]); i++) {
        ESP_ERROR_CHECK(httpd_register_uri_handler(server, &handlers[i]));
    }
    ESP_ERROR_CHECK(httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, redirectToPage));

    return true;
}

bool SetupPage_IsDone(void)
{
    return atomic_load(&done);
}

/* ---------- private ---------- */

static esp_err_t sendPage(httpd_req_t *request)
{
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");

    return httpd_resp_send(request, page_start, page_end - page_start);
}

static esp_err_t sendData(httpd_req_t *request)
{
    static char data[DATA_SIZE];
    uint8_t i;

    data[0] = '\0';
    Form_Append(data, sizeof(data), "wifi", page.asks_for_wifi ? "1" : "0");
    Form_Append(data, sizeof(data), "ssid", page.settings->wifi_ssid);
    Form_Append(data, sizeof(data), "hub", page.settings->hub_host);
    Form_Append(data, sizeof(data), "port", page.settings->hub_port);
    Form_Append(data, sizeof(data), "fingerprint", page.settings->hub_fingerprint);
    Form_Append(data, sizeof(data), "name", page.settings->agent_name);
    Form_Append(data, sizeof(data), "agent", page.agent_fingerprint);
    Form_Append(data, sizeof(data), "version", CanHubAgent_Version());
    for(i=0; i<page.network_count; i++) {
        Form_Append(data, sizeof(data), "network", page.networks[i]);
    }
    httpd_resp_set_type(request, "application/x-www-form-urlencoded");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");

    return httpd_resp_sendstr(request, data);
}

static esp_err_t takeForm(httpd_req_t *request)
{
    static char form[FORM_SIZE];
    Settings settings = *page.settings;
    const char *problem;

    if (!readBody(request, form, sizeof(form))) {
        return refuse(request, "The form could not be read.");
    }
    problem = Settings_ApplyForm(&settings, form, page.asks_for_wifi);
    if (problem != NULL) {
        return refuse(request, problem);
    }
    if (!page.save(&settings)) {
        return refuse(request, "The settings could not be saved.");
    }

    ESP_LOGI(tag, "settings saved");
    httpd_resp_sendstr(request, "saved");
    atomic_store(&done, true);

    return ESP_OK;
}

/* iPhones only take the network for a captive portal if the redirect has a body. */
static esp_err_t redirectToPage(httpd_req_t *request, httpd_err_code_t error)
{
    (void)error;

    httpd_resp_set_status(request, "303 See Other");
    httpd_resp_set_hdr(request, "Location", "/");

    return httpd_resp_sendstr(request, "can-hub agent setup");
}

static bool readBody(httpd_req_t *request, char *body, size_t body_size)
{
    size_t length = 0;
    int32_t received;

    if (request->content_len >= body_size) {
        return false;
    }

    while (length < request->content_len) {
        received = httpd_req_recv(request, body + length, request->content_len - length);
        if (received <= 0) {
            return false;
        }
        length += (size_t)received;
    }
    body[length] = '\0';

    return true;
}

static esp_err_t refuse(httpd_req_t *request, const char *problem)
{
    httpd_resp_set_status(request, "400 Bad Request");

    return httpd_resp_sendstr(request, problem);
}
