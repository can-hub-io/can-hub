#include <esp_event.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_netif_sntp.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs_flash.h>
#include <protocol_examples_common.h>
#include <sdkconfig.h>

#include "can_hub_agent.h"

#define AGENT_TASK_STACK_BYTES (32 * 1024)
#define AGENT_TASK_PRIORITY 5
#define POLL_WAIT_MS 100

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

static const CanHubAgentConfig config = {
    .hub_host = CONFIG_EXAMPLE_HUB_HOST,
    .hub_port = CONFIG_EXAMPLE_HUB_PORT,
    .hub_fingerprint = CONFIG_EXAMPLE_HUB_FINGERPRINT,
    .agent_name = CONFIG_EXAMPLE_AGENT_NAME,
    .buses = buses,
    .bus_count = sizeof(buses) / sizeof(buses[0]),
};

static void startClock(void);
static void runAgent(void *argument);

/* ---------- public ---------- */

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(example_connect());
    startClock();

    xTaskCreate(runAgent, "can_hub_agent", AGENT_TASK_STACK_BYTES, NULL, AGENT_TASK_PRIORITY, NULL);
}

/* ---------- private ---------- */

static void startClock(void)
{
    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_EXAMPLE_NTP_SERVER);

    ESP_ERROR_CHECK(esp_netif_sntp_init(&sntp));
}

static void runAgent(void *argument)
{
    (void)argument;

    if (!CanHubAgent_Start(&config)) {
        ESP_LOGE(tag, "could not start the agent");
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(tag, "agent fingerprint: %s", CanHubAgent_Fingerprint());
    for (;;) {
        CanHubAgent_Poll(POLL_WAIT_MS);
    }
}
