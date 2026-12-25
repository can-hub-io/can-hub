#include "wifi.h"

#include <string.h>

#include <esp_event.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>

#include "dns_server.h"

#define GOT_ADDRESS BIT0
#define RETRY_DELAY_US 1000000
#define SETUP_STATIONS_MAX 4
#define SETUP_URI "http://192.168.4.1/"

static const char *const tag = "wifi";

static EventGroupHandle_t events;
static esp_timer_handle_t retry_timer;

static void initDriver(void);
static void onWifiEvent(void *context, esp_event_base_t base, int32_t id, void *data);
static void onAddress(void *context, esp_event_base_t base, int32_t id, void *data);
static void connect(void *context);
static uint8_t listNetworks(char networks[][SETTINGS_SSID_SIZE]);
static bool isListed(char networks[][SETTINGS_SSID_SIZE], uint8_t count, const char *ssid);
static void announcePortal(esp_netif_t *access_point);

/* ---------- public ---------- */

void Wifi_Join(const char *ssid, const char *password)
{
    esp_timer_create_args_t retry = { .callback = connect, .name = "wifi_retry" };
    wifi_config_t station = { 0 };

    events = xEventGroupCreate();
    ESP_ERROR_CHECK(events != NULL ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(esp_timer_create(&retry, &retry_timer));
    esp_netif_create_default_wifi_sta();
    initDriver();
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, onWifiEvent, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, onAddress, NULL));

    memcpy(station.sta.ssid, ssid, strnlen(ssid, sizeof(station.sta.ssid)));
    memcpy(station.sta.password, password, strnlen(password, sizeof(station.sta.password)));
    station.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &station));
    ESP_ERROR_CHECK(esp_wifi_start());
    /* Power saving holds incoming packets until the next beacon, 100 ms and more. */
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    xEventGroupWaitBits(events, GOT_ADDRESS, pdFALSE, pdTRUE, portMAX_DELAY);
}

uint8_t Wifi_OpenSetupNetwork(const char *ssid, const char *password, char networks[][SETTINGS_SSID_SIZE])
{
    esp_netif_t *access_point = esp_netif_create_default_wifi_ap();
    dns_server_config_t names = DNS_SERVER_CONFIG_SINGLE("*", "WIFI_AP_DEF");
    wifi_config_t setup = { 0 };
    uint8_t count;

    esp_netif_create_default_wifi_sta();
    initDriver();
    setup.ap.ssid_len = strnlen(ssid, sizeof(setup.ap.ssid));
    memcpy(setup.ap.ssid, ssid, setup.ap.ssid_len);
    memcpy(setup.ap.password, password, strnlen(password, sizeof(setup.ap.password)));
    setup.ap.authmode = password[0] == '\0' ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
    setup.ap.max_connection = SETUP_STATIONS_MAX;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    count = listNetworks(networks);
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &setup));
    announcePortal(access_point);
    start_dns_server(&names);

    return count;
}

/* ---------- private ---------- */

static void initDriver(void)
{
    wifi_init_config_t driver = WIFI_INIT_CONFIG_DEFAULT();

    ESP_ERROR_CHECK(esp_wifi_init(&driver));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
}

static void onWifiEvent(void *context, esp_event_base_t base, int32_t id, void *data)
{
    const wifi_event_sta_disconnected_t *disconnected = data;

    (void)context;
    (void)base;

    if (id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
        return;
    }
    if (id == WIFI_EVENT_STA_DISCONNECTED) {
        ESP_LOGW(tag, "not connected (reason %u), retrying", disconnected->reason);
        esp_timer_start_once(retry_timer, RETRY_DELAY_US);
    }
}

static void onAddress(void *context, esp_event_base_t base, int32_t id, void *data)
{
    const ip_event_got_ip_t *address = data;

    (void)context;
    (void)base;
    (void)id;

    ESP_LOGI(tag, "connected, address " IPSTR, IP2STR(&address->ip_info.ip));
    xEventGroupSetBits(events, GOT_ADDRESS);
}

static void connect(void *context)
{
    (void)context;

    esp_wifi_connect();
}

static uint8_t listNetworks(char networks[][SETTINGS_SSID_SIZE])
{
    wifi_ap_record_t found;
    uint8_t count = 0;

    if (esp_wifi_scan_start(NULL, true) != ESP_OK) {
        return 0;
    }
    while (count < WIFI_NETWORKS_MAX && esp_wifi_scan_get_ap_record(&found) == ESP_OK) {
        if (found.ssid[0] != '\0' && !isListed(networks, count, (const char *)found.ssid)) {
            strlcpy(networks[count++], (const char *)found.ssid, SETTINGS_SSID_SIZE);
        }
    }
    esp_wifi_clear_ap_list();

    return count;
}

static bool isListed(char networks[][SETTINGS_SSID_SIZE], uint8_t count, const char *ssid)
{
    uint8_t i;

    for(i=0; i<count; i++) {
        if (strcmp(networks[i], ssid) == 0) {
            return true;
        }
    }

    return false;
}

/* Tells phones, in their DHCP lease, that the network has a page to visit. */
static void announcePortal(esp_netif_t *access_point)
{
    static char uri[] = SETUP_URI;

    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_dhcps_stop(access_point));
    ESP_ERROR_CHECK_WITHOUT_ABORT(
        esp_netif_dhcps_option(access_point, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI, uri, sizeof(uri) - 1)
    );
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_dhcps_start(access_point));
}
