#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include <esp_event.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_netif_sntp.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs_flash.h>
#include <protocol_examples_common.h>
#include <sdkconfig.h>

#include "can_hub_agent.h"
#include "settings.h"
#include "setup_button.h"
#include "setup_page.h"
#include "wifi.h"

#define AGENT_TASK_STACK_BYTES (32 * 1024)
#define AGENT_TASK_PRIORITY 5
#define POLL_WAIT_MS 100
#define BOARD_NAME_SIZE 16
#define MAC_SIZE 6
#define SETUP_POLL_MS 500
#define SETUP_ANSWER_MS 2000
#define SETUP_TIMEOUT_US (10 * 60 * 1000000LL)

#ifdef CONFIG_EXAMPLE_CONNECT_ETHERNET
#define USES_WIFI false
#else
#define USES_WIFI true
#endif

#ifndef CONFIG_EXAMPLE_CAN_DATA_BITRATE
#define CONFIG_EXAMPLE_CAN_DATA_BITRATE 0
#endif

#ifndef CONFIG_EXAMPLE_CAN_LISTEN_ONLY
#define CONFIG_EXAMPLE_CAN_LISTEN_ONLY false
#endif

static const char *const tag = "example";

static const CanHubAgentBus buses[] = {
    {
        .name = "can0",
        .tx_gpio = CONFIG_EXAMPLE_CAN_TX_GPIO,
        .rx_gpio = CONFIG_EXAMPLE_CAN_RX_GPIO,
        .bitrate = CONFIG_EXAMPLE_CAN_BITRATE,
        .data_bitrate = CONFIG_EXAMPLE_CAN_DATA_BITRATE,
        .listen_only = CONFIG_EXAMPLE_CAN_LISTEN_ONLY,
    },
};

static Settings firmware;
static Settings settings;
static char networks[WIFI_NETWORKS_MAX][SETTINGS_SSID_SIZE];

static void nameBoard(const char *prefix, char *name, size_t name_size);
static void declareFirmware(void);
static void run(void *argument);
static void runSetup(bool may_time_out);
static uint8_t openSetupNetwork(void);
static bool save(const Settings *changed);
static void joinNetwork(void);
static void startClock(void);
static void runAgent(void);

/* ---------- public ---------- */

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    xTaskCreate(run, "can_hub_agent", AGENT_TASK_STACK_BYTES, NULL, AGENT_TASK_PRIORITY, NULL);
}

/* ---------- private ---------- */

static void run(void *argument)
{
    bool complete;

    (void)argument;

    declareFirmware();
    Settings_Load(&firmware, &settings);
    complete = Settings_AreComplete(&settings, USES_WIFI);
    if (Settings_TakeSetupRequest() || !complete) {
        runSetup(complete);
        esp_restart();
    }

    if (CONFIG_EXAMPLE_SETUP_GPIO >= 0) {
        SetupButton_Watch(CONFIG_EXAMPLE_SETUP_GPIO);
    }
    joinNetwork();
    startClock();
    runAgent();
}

static void declareFirmware(void)
{
    strlcpy(firmware.wifi_ssid, CONFIG_EXAMPLE_AGENT_WIFI_SSID, sizeof(firmware.wifi_ssid));
    strlcpy(firmware.wifi_password, CONFIG_EXAMPLE_AGENT_WIFI_PASSWORD, sizeof(firmware.wifi_password));
    strlcpy(firmware.hub_host, CONFIG_EXAMPLE_HUB_HOST, sizeof(firmware.hub_host));
    strlcpy(firmware.hub_port, CONFIG_EXAMPLE_HUB_PORT, sizeof(firmware.hub_port));
    strlcpy(firmware.hub_fingerprint, CONFIG_EXAMPLE_HUB_FINGERPRINT, sizeof(firmware.hub_fingerprint));
    strlcpy(firmware.agent_name, CONFIG_EXAMPLE_AGENT_NAME, sizeof(firmware.agent_name));
    if (firmware.agent_name[0] == '\0') {
        nameBoard("esp32", firmware.agent_name, sizeof(firmware.agent_name));
    }
}

static void nameBoard(const char *prefix, char *name, size_t name_size)
{
    uint8_t mac[MAC_SIZE];

    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_BASE));
    snprintf(name, name_size, "%s-%02x%02x%02x", prefix, mac[3], mac[4], mac[5]);
}

/*
 * Returns when there is something new to start with or, if the board already
 * worked, when nobody touched it for long enough.
 */
static void runSetup(bool may_time_out)
{
    int64_t deadline_us = esp_timer_get_time() + SETUP_TIMEOUT_US;
    SetupPageConfig page = {
        .settings = &settings,
        .networks = (const char (*)[SETTINGS_SSID_SIZE])networks,
        .network_count = openSetupNetwork(),
        .agent_fingerprint = CanHubAgent_Fingerprint(),
        .asks_for_wifi = USES_WIFI,
        .save = save,
    };

    if (!SetupPage_Serve(&page)) {
        ESP_LOGE(tag, "could not serve the setup page");
        return;
    }

    while (!SetupPage_IsDone() && (!may_time_out || esp_timer_get_time() < deadline_us)) {
        vTaskDelay(pdMS_TO_TICKS(SETUP_POLL_MS));
    }
    vTaskDelay(pdMS_TO_TICKS(SETUP_ANSWER_MS));
}

static uint8_t openSetupNetwork(void)
{
    char name[BOARD_NAME_SIZE];
    uint8_t count;

    if (!USES_WIFI) {
        joinNetwork();
        ESP_LOGI(tag, "setup: open the address above in a browser");
        return 0;
    }

    nameBoard("can-hub", name, sizeof(name));
    count = Wifi_OpenSetupNetwork(name, CONFIG_EXAMPLE_SETUP_PASSWORD, networks);
    ESP_LOGI(tag, "setup: join the Wi-Fi network %s and open http://192.168.4.1", name);

    return count;
}

/* Whoever sets the board up chooses its hub, so the one trusted so far no longer counts. */
static bool save(const Settings *changed)
{
    return Settings_Save(&firmware, changed) && CanHubAgent_ForgetHub();
}

static void joinNetwork(void)
{
#ifdef CONFIG_EXAMPLE_CONNECT_ETHERNET
    ESP_ERROR_CHECK(example_connect());
#else
    Wifi_Join(settings.wifi_ssid, settings.wifi_password);
#endif
}

static void startClock(void)
{
    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_EXAMPLE_NTP_SERVER);

    ESP_ERROR_CHECK(esp_netif_sntp_init(&sntp));
}

static void runAgent(void)
{
    CanHubAgentConfig config = {
        .hub_host = settings.hub_host,
        .hub_port = settings.hub_port,
        .hub_fingerprint = settings.hub_fingerprint,
        .agent_name = settings.agent_name,
        .buses = buses,
        .bus_count = sizeof(buses) / sizeof(buses[0]),
    };

    if (!CanHubAgent_Start(&config)) {
        ESP_LOGE(tag, "could not start the agent");
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(tag, "agent %s, version %s, fingerprint: %s", config.agent_name, CanHubAgent_Version(), CanHubAgent_Fingerprint());
    for (;;) {
        CanHubAgent_Poll(POLL_WAIT_MS);
    }
}
