#include "setup_button.h"

#include <stdbool.h>

#include <driver/gpio.h>
#include <esp_err.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>

#include "settings.h"

#define POLL_PERIOD_US 100000
#define HOLD_POLLS 50

static int32_t button;
static uint32_t held_polls;
static bool was_released;

static void poll(void *context);

/* ---------- public ---------- */

void SetupButton_Watch(int32_t gpio)
{
    esp_timer_create_args_t polling = { .callback = poll, .name = "setup_button" };
    gpio_config_t input = {
        .pin_bit_mask = 1ULL << gpio,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    esp_timer_handle_t timer;

    button = gpio;
    ESP_ERROR_CHECK(gpio_config(&input));
    ESP_ERROR_CHECK(esp_timer_create(&polling, &timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(timer, POLL_PERIOD_US));
}

/* ---------- private ---------- */

/*
 * It acts on release: restarting with BOOT down could land in the bootloader.
 * A pin that was never seen up is not a button being held.
 */
static void poll(void *context)
{
    (void)context;

    if (gpio_get_level(button) == 0) {
        held_polls += was_released ? 1 : 0;
        if (held_polls == HOLD_POLLS) {
            ESP_LOGI("setup", "release the button to open the setup page");
        }
        return;
    }

    if (held_polls >= HOLD_POLLS && Settings_RequestSetup()) {
        esp_restart();
    }
    was_released = true;
    held_polls = 0;
}
