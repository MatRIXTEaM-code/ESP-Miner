#include <stdlib.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_psram.h"
#include "esp_heap_caps.h"
#include "cJSON.h"

#include "asic_result_task.h"
#include "create_jobs_task.h"
#include "hashrate_monitor_task.h"
#include "fan_controller_task.h"
#include "statistics_task.h"
#include "global_state.h"
#include "system.h"
#include "http_server.h"
#include "protocol_coordinator.h"
#include "i2c_bitaxe.h"
#include "adc.h"
#include "nvs_config.h"
#include "self_test.h"
#include "asic.h"
#include "bap/bap.h"
#include "device_config.h"
#include "connect.h"
#include "asic_reset.h"
#include "asic_init.h"
#include "task_monitor.h"
#include "filesystem.h"
#include "log_buffer.h"
#include "setup_ble.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "safe_mode.h"
#include "events/reboot_log.h"
#include "otp/otp.h"
#include "mqtt/mqtt_pub.h"
#include "events/event_monitor.h"
#include "alerts/alerts.h"
#include "automation/automation.h"
#include "automation/share_history.h"

static GlobalState GLOBAL_STATE;

static const char * TAG = "bitaxe";

#define DEFAULT_GPIO_I2C_SDA CONFIG_GPIO_I2C_SDA
#define DEFAULT_GPIO_I2C_SCL CONFIG_GPIO_I2C_SCL

static void heap_alloc_failed_hook(size_t requested_size, uint32_t caps, const char *function_name)
{
    if (caps & MALLOC_CAP_SPIRAM) {
        ESP_EARLY_LOGE(TAG, "%s failed to allocate %zu bytes from PSRAM", function_name, requested_size);
        abort();
    }
}

static void *cjson_malloc_psram(size_t size)
{
    if (esp_psram_is_initialized()) {
        return heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    }
    return malloc(size);
}

static void cjson_free_psram(void *ptr)
{
    free(ptr);
}

bool g_safe_mode = false;

// The streak survives a software or panic reset, but not a power cycle (then the magic is wrong).
static RTC_NOINIT_ATTR uint32_t s_crash_magic;
static RTC_NOINIT_ATTR uint32_t s_crash_streak;
#define CRASH_MAGIC 0xC0FFEE11u

static void crash_streak_clear(void * arg)
{
    (void) arg;
    if (!g_safe_mode) {
        s_crash_streak = 0;
    }
}

// Three crashes in a row (panic or watchdog) switch the optional features off, so the core mining
// and the web page keep working while the cause is found. A power cycle, restart or firmware update clears it.
static void crash_guard_init(void)
{
    esp_reset_reason_t r = esp_reset_reason();
    if (s_crash_magic != CRASH_MAGIC) {
        s_crash_magic = CRASH_MAGIC;
        s_crash_streak = 0;
    }
    bool crashed = (r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT);
    // a power cycle or a deliberate restart (restart button, firmware update) starts a fresh count
    s_crash_streak = crashed ? s_crash_streak + 1 : ((r == ESP_RST_POWERON || r == ESP_RST_SW) ? 0 : s_crash_streak);
    g_safe_mode = s_crash_streak >= 3;
    if (g_safe_mode) {
        ESP_LOGE(TAG, "SAFE MODE: %u crashes in a row, optional features are off until a power cycle", (unsigned) s_crash_streak);
    }
    // a boot that stays up for 3 minutes counts as healthy
    static esp_timer_handle_t t;
    const esp_timer_create_args_t a = {.callback = crash_streak_clear, .name = "crash_clear"};
    if (esp_timer_create(&a, &t) == ESP_OK) {
        esp_timer_start_once(t, 180ULL * 1000000ULL);
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(heap_caps_register_failed_alloc_callback(heap_alloc_failed_hook));

    cJSON_Hooks hooks = {
        .malloc_fn = cjson_malloc_psram,
        .free_fn = cjson_free_psram
    };
    cJSON_InitHooks(&hooks);
    if (esp_psram_is_initialized()) {
        GLOBAL_STATE.psram_is_available = true;
        log_buffer_init();
    } else {
        ESP_LOGE(TAG, "No PSRAM available on ESP32 device!");
    }

    ESP_LOGI(TAG, "Welcome to the bitaxe - FOSS || GTFO!");

    if (xTaskCreateWithCaps(cpu_monitor_task, "cpu_monitor", 4096, (void *)&GLOBAL_STATE, 1, NULL, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "Error creating cpu monitor task");
    }
#ifdef CONFIG_ENABLE_TASK_MONITOR
    if (xTaskCreateWithCaps(task_monitor_task, "task_monitor", 8192, NULL, 1, NULL, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "Error creating task monitor task");
    }
#endif
  
    // Initialize RST pin to low early to minimize ASIC power consumption
    ESP_ERROR_CHECK(asic_hold_reset_low());
    ESP_LOGI(TAG, "RST pin initialized to low");

    // Allow the ASIC reset line to settle before continuing startup.
    vTaskDelay(100 / portTICK_PERIOD_MS);
    // Init ADC
    ADC_init();

    // initialize the ESP32 NVS
    if (nvs_config_init() != ESP_OK) {
        ESP_LOGE(TAG, "Failed to init NVS");
        return;
    }

    crash_guard_init();
    // one small record per start, kept across restarts (shown on the Events page)
    reboot_log_record_boot();

    // Check firmware version migration (resets useCustomWWW on update/downgrade)
    SYSTEM_check_firmware_migration();

    // Confirm app validity for OTA rollback
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t ota_state;
    if (esp_ota_get_state_partition(running, &ota_state) == ESP_OK) {
        if (ota_state == ESP_OTA_IMG_PENDING_VERIFY) {
            ESP_LOGI(TAG, "First boot after OTA update, confirming app validity");
            esp_ota_mark_app_valid_cancel_rollback();
        }
    }

    // Ensure SSID is initialized before any screen/self-test uses it.
    GLOBAL_STATE.SYSTEM_MODULE.ssid = nvs_config_get_string(NVS_CONFIG_WIFI_SSID);
    if (GLOBAL_STATE.SYSTEM_MODULE.ssid == NULL) {
        ESP_LOGW(TAG, "No SSID configured in NVS, using empty string");
        GLOBAL_STATE.SYSTEM_MODULE.ssid = strdup("");
        if (GLOBAL_STATE.SYSTEM_MODULE.ssid == NULL) {
            ESP_LOGE(TAG, "Failed to allocate memory for SSID");
            return;
        }
    }

    if (device_config_init(&GLOBAL_STATE) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to init device config");
        return;
    }

    // Init I2C
    if (GLOBAL_STATE.DEVICE_CONFIG.pins.i2c != NULL) {
        ESP_ERROR_CHECK(i2c_bitaxe_init(GLOBAL_STATE.DEVICE_CONFIG.pins.i2c->sda, GLOBAL_STATE.DEVICE_CONFIG.pins.i2c->scl));
        ESP_LOGI(TAG, "I2C initialized successfully");
    } else {
        ESP_LOGI(TAG, "I2C pins not configured for board; skipping I2C initialization");
    }

    // wait for I2C to init
    vTaskDelay(100 / portTICK_PERIOD_MS);

    if (self_test_init(&GLOBAL_STATE) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to init self test");
        return;
    }

    SYSTEM_init_system(&GLOBAL_STATE);
    if (scoreboard_init(&GLOBAL_STATE.SYSTEM_MODULE.scoreboard) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to init scoreboard");
    }

    if (!GLOBAL_STATE.SELF_TEST_MODULE.is_active) {
        wifi_init(&GLOBAL_STATE);
    }

    esp_err_t system_init_ret = SYSTEM_init_peripherals(&GLOBAL_STATE);
    
    if (system_init_ret == ESP_OK) {
        if (xTaskCreate(POWER_MANAGEMENT_task, "power management", 8192, (void *) &GLOBAL_STATE, 10, NULL) != pdPASS) {
            ESP_LOGE(TAG, "Error creating power management task");
        }
        if (!GLOBAL_STATE.SELF_TEST_MODULE.is_active) {
            if (xTaskCreate(FAN_CONTROLLER_task, "fan_controller", 8192, (void *) &GLOBAL_STATE, 5, NULL) != pdPASS) {
                ESP_LOGE(TAG, "Error creating fan controller task");
            }
        }
    } else {
        ESP_LOGE(TAG, "Critical peripheral initialization failure (%s). Entering degraded mode.",
                 esp_err_to_name(system_init_ret));
    }
    
    // Read version info (from SPIFFS if custom WWW is active)
    SYSTEM_init_versions(&GLOBAL_STATE);

    if (!GLOBAL_STATE.SELF_TEST_MODULE.is_active) {
        // load the TOTP login state before the API accepts requests
        otp_init();

        // event log + watchers (RAM only); skipped in safe mode
        if (!g_safe_mode) {
            event_monitor_start(&GLOBAL_STATE);
        }

        // start the API for AxeOS
        start_rest_server(&GLOBAL_STATE);

        if (!g_safe_mode) {
            // optional MQTT publisher (off unless enabled in Settings)
            mqtt_pub_start(&GLOBAL_STATE);

            // optional alerts to a web address (off unless enabled in Settings)
            alerts_start(&GLOBAL_STATE);
            // optional automation (hang recovery, eco window, thermal governor); all off unless enabled in Settings
            automation_start(&GLOBAL_STATE);
            // short in-memory history of accepted/rejected shares for the Scoreboard chart
            share_history_start(&GLOBAL_STATE);
        }
    }

    // Pre-cache partition descriptions and space usage percentage
    SYSTEM_init_partitions(&GLOBAL_STATE);

    // Initialize BAP interface
    esp_err_t bap_ret = BAP_init(&GLOBAL_STATE);
    if (bap_ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize BAP interface: %d", bap_ret);
        // Continue anyway, as BAP is not critical for core functionality
    }

    // While the device is still in setup mode (config AP up but no WiFi
    // connection), expose the BLE provisioning service so the miner can be
    // configured over Bluetooth. A short grace period avoids spinning up BLE on
    // a normal boot that connects within a few seconds (20 s: Wi-Fi normally connects after
    // about 5 s, and starting NimBLE right as it connects can crash the host). setup_ble_start() is
    // idempotent and only takes effect once the AP is actually enabled.
    int setup_ble_grace_ms = 0;
    // A miner that already has a Wi-Fi network saved only needs Bluetooth if it stays offline for
    // two minutes; an unconfigured miner offers it after 5 s as before. Starting NimBLE on a normal
    // boot crashed twice (asserts in ble_hs_event_start_stage2 and ble_store_config_init).
    int setup_ble_start_after_ms = 5000;
    {
        char *saved_ssid = nvs_config_get_string(NVS_CONFIG_WIFI_SSID);
        if (saved_ssid && saved_ssid[0]) {
            setup_ble_start_after_ms = 120000;
        }
        free(saved_ssid);
    }
    while (!GLOBAL_STATE.SYSTEM_MODULE.is_connected) {
        if (GLOBAL_STATE.SYSTEM_MODULE.ap_enabled && setup_ble_grace_ms >= setup_ble_start_after_ms) {
            setup_ble_start(&GLOBAL_STATE);
        }
        setup_ble_grace_ms += 100;
        vTaskDelay(100 / portTICK_PERIOD_MS);
    }

    // Connected to WiFi: tear down the setup BLE service to free the radio.
    setup_ble_stop();

    queue_init(&GLOBAL_STATE.stratum_queue);

    // The self-test feeds create_jobs_task a hardcoded stratum V1 mock job.
    // SYSTEM_init_system() picked the protocol from the configured pool, so pin
    // V1 here — before create_jobs_task latches it — or an SV2-configured device
    // would cast the mock mining_notify to sv2_job_t.
    if (GLOBAL_STATE.SELF_TEST_MODULE.is_active) {
        GLOBAL_STATE.stratum_protocol = STRATUM_PROTOCOL_V1;
    }

    if (system_init_ret == ESP_OK) {
        if (asic_initialize(&GLOBAL_STATE, ASIC_INIT_COLD_BOOT, 0) == 0) {
            if (!GLOBAL_STATE.SELF_TEST_MODULE.is_active) {
                return;
            }

            self_test_show_message(&GLOBAL_STATE, GLOBAL_STATE.SYSTEM_MODULE.asic_status);
            system_init_ret = ESP_FAIL;
        } else {
            if (xTaskCreate(create_jobs_task, "stratum miner", 8192, (void *) &GLOBAL_STATE, 20, NULL) != pdPASS) {
                ESP_LOGE(TAG, "Error creating stratum miner task");
            }
            if (xTaskCreate(ASIC_result_task, "asic result", 8192, (void *) &GLOBAL_STATE, 15, NULL) != pdPASS) {
                ESP_LOGE(TAG, "Error creating asic result task");
            }

            if (xTaskCreateWithCaps(hashrate_monitor_task, "hashrate monitor", 8192, (void *) &GLOBAL_STATE, 5, NULL, MALLOC_CAP_SPIRAM) != pdPASS) {
                ESP_LOGE(TAG, "Error creating hashrate monitor task");
            }
            if (xTaskCreateWithCaps(statistics_task, "statistics", 8192, (void *) &GLOBAL_STATE, 3, NULL, MALLOC_CAP_SPIRAM) != pdPASS) {
                ESP_LOGE(TAG, "Error creating statistics task");
            }
        }
    }

    if (!GLOBAL_STATE.SELF_TEST_MODULE.is_active) {
        protocol_coordinator_init(&GLOBAL_STATE);
        if (xTaskCreateWithCaps(protocol_coordinator_task, "protocol coord", 8192, (void *) &GLOBAL_STATE, 5, NULL, MALLOC_CAP_SPIRAM) != pdPASS) {
            ESP_LOGE(TAG, "Error creating protocol coordinator task");
        }
    }

    if (GLOBAL_STATE.SELF_TEST_MODULE.is_active) {
        GLOBAL_STATE.SELF_TEST_MODULE.system_init_ret = system_init_ret;
        if (xTaskCreateWithCaps(self_test_task, "self_test", 8192, (void *) &GLOBAL_STATE, 10, NULL, MALLOC_CAP_SPIRAM) != pdPASS) {
            ESP_LOGE(TAG, "Error creating self test task");
        }
    }
}
