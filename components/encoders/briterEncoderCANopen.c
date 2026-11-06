// Briter BRT27-C2M17bitd50-RT1 - initial CANopen bring-up, SDO reads only
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "driver/twai.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "encoders.h"
#include "briter_canopen_protocol.h"
#include "me_slot_config.h"
#include "stateConfig.h"
#include "stdreport.h"
#include <generated_files/gen_briterEncoderCANopen.h>

extern uint8_t SLOTS_PIN_MAP[10][4];
extern configuration me_config;
extern stateStruct me_state;

static const char *TAG = "BRITER_CANOPEN";
static const char *bitrate_names[] = {"500k", "1M", "250k", "125k", "100k"};

typedef struct {
    int node;
    int turns;
    int bitrate;
    int refresh_ms;
    int response_ms;
    int timeout_ms;
    int monitor;
    int value_report;
    int connected_report;
} briter_config_t;

/* Абсолютный энкодер Briter 17 bit по CANopen - тест связи и чтение сырой позиции
   slots: 0-5
*/
static void configure_briterEncoderCANopen(briter_config_t *c, int slot_num)
{
    /* Адрес энкодера CANopen - по умолчанию 1 */
    c->node = get_option_int_val(slot_num, "nodeId", "", 1, 1, 127);
    /* Ожидаемое число оборотов - По умолчанию 50 */
    c->turns = get_option_int_val(slot_num, "turns", "turns", 50, 1, 32768);
    /* Скорость CAN - По умолчанию 500k */
    c->bitrate = get_option_enum_val(slot_num, "bitrate", "500k", "1M", "250k", "125k", "100k", NULL);
    if (c->bitrate < 0) c->bitrate = 0;
    /* Частота чтения сырой позиции - по умолчанию 10 Гц */
    c->refresh_ms = 1000 / get_option_int_val(slot_num, "refreshRate", "Hz", 10, 1, 100);
    /* Время ожидания ответа SDO - по умолчанию 200 мс */
    c->response_ms = get_option_int_val(slot_num, "responseTimeout", "ms", 200, 10, 5000);
    /* Таймаут отсутствия данных позиции - по умолчанию 1500 мс */
    c->timeout_ms = get_option_int_val(slot_num, "connectionTimeout", "ms", 1500, 100, 60000);
    if (c->timeout_ms < c->response_ms + c->refresh_ms) {
        c->timeout_ms = c->response_ms + c->refresh_ms;
    }
    /* Выводить все CAN кадры в лог - По умолчанию выключен */
    c->monitor = get_option_flag_val(slot_num, "canMonitor");

    char default_topic[96];
    snprintf(default_topic, sizeof(default_topic), "%s/briterEncoderCANopen_%d", me_config.deviceName, slot_num);
    /* Базовый топик событий - пустое значение использует стандартный топик */
    char *topic = get_option_string_val(slot_num, "topic", "");
    me_state.trigger_topic_list[slot_num] = *topic ? topic : strdup(default_topic);

    /* Сырая позиция Unsigned32 из 6004:00 без фильтрации и пересчета */
    c->value_report = stdreport_register(RPTT_int, slot_num, "counts", "event/val");
    /* Свежие данные позиции получены - 1 / нет данных или потеря связи - 0 */
    c->connected_report = stdreport_register(RPTT_int, slot_num, "", "event/connected");
}

static esp_err_t init_can(int slot_num, int bitrate)
{
    // Same slot pin assignment as retractor: pin 0 = RX, pin 1 = TX.
    twai_general_config_t general = TWAI_GENERAL_CONFIG_DEFAULT(
        SLOTS_PIN_MAP[slot_num][1], SLOTS_PIN_MAP[slot_num][0], TWAI_MODE_NORMAL);
    general.rx_queue_len = 32;
    general.tx_queue_len = 4;
    // A disconnected encoder must not leave a frame retrying indefinitely.
    twai_timing_config_t timing;
    switch (bitrate) {
        case 1: timing = (twai_timing_config_t)TWAI_TIMING_CONFIG_1MBITS(); break;
        case 2: timing = (twai_timing_config_t)TWAI_TIMING_CONFIG_250KBITS(); break;
        case 3: timing = (twai_timing_config_t)TWAI_TIMING_CONFIG_125KBITS(); break;
        case 4: timing = (twai_timing_config_t)TWAI_TIMING_CONFIG_100KBITS(); break;
        default: timing = (twai_timing_config_t)TWAI_TIMING_CONFIG_500KBITS(); break;
    }
    twai_filter_config_t filter = TWAI_FILTER_CONFIG_ACCEPT_ALL();
    esp_err_t err = twai_driver_install(&general, &timing, &filter);
    if (err != ESP_OK) return err;
    err = twai_start();
    if (err != ESP_OK) twai_driver_uninstall();
    return err;
}

static void log_frame(const char *direction, const twai_message_t *msg)
{
    char bytes[25] = {0};
    if (!msg->rtr) {
        for (unsigned i = 0; i < msg->data_length_code && i < 8; ++i) {
            snprintf(bytes + i * 3, sizeof(bytes) - i * 3, "%02X ", msg->data[i]);
        }
    }
    ESP_LOGI(TAG, "%s id:0x%03" PRIX32 " ext:%u rtr:%u dlc:%u data:%s",
             direction, msg->identifier, (unsigned)msg->extd, (unsigned)msg->rtr,
             msg->data_length_code, bytes);
}

static esp_err_t send_frame(uint32_t id, const uint8_t *data, uint8_t length, int monitor)
{
    twai_message_t msg = {0};
    msg.identifier = id;
    msg.data_length_code = length;
    msg.ss = 1;
    memcpy(msg.data, data, length);
    esp_err_t err = twai_transmit(&msg, 0);
    if (monitor) {
        log_frame("TX", &msg);
        if (err != ESP_OK) ESP_LOGW(TAG, "TX queue failed: %s", esp_err_to_name(err));
    }
    return err;
}

static void start_node(const briter_config_t *c)
{
    // Address this node only; no reset, dictionary write or parameter save.
    const uint8_t nmt[2] = {0x01, (uint8_t)c->node};
    send_frame(0, nmt, sizeof(nmt), c->monitor);
}

static void briterEncoderCANopen_task(void *arg)
{
    const int slot_num = (int)(intptr_t)arg;
    briter_config_t c = {0};
    configure_briterEncoderCANopen(&c, slot_num);
    waitForWorkPermit(slot_num);
    if (!me_state.trigger_topic_list[slot_num]) {
        ESP_LOGE(TAG, "slot:%d topic allocation failed", slot_num);
        vTaskDelete(NULL);
        return;
    }
    stdreport_i(c.connected_report, 0);
    esp_err_t err = init_can(slot_num, c.bitrate);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "slot:%d CAN init failed: %s - TWAI may be owned by another CAN module",
                 slot_num, esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "slot:%d BRT27 CANopen node:%d RX:%u TX:%u bitrate:%s turns:%d counts/turn:%" PRIu32 " range:0..%" PRIu64,
             slot_num, c.node, SLOTS_PIN_MAP[slot_num][0], SLOTS_PIN_MAP[slot_num][1],
             bitrate_names[c.bitrate], c.turns, BRITER_COUNTS_PER_TURN,
             (uint64_t)c.turns * BRITER_COUNTS_PER_TURN - 1);

    const TickType_t poll_ticks = pdMS_TO_TICKS(c.refresh_ms);
    const TickType_t response_ticks = pdMS_TO_TICKS(c.response_ms);
    const TickType_t timeout_ticks = pdMS_TO_TICKS(c.timeout_ms);
    TickType_t now = xTaskGetTickCount();
    TickType_t last_request = now - poll_ticks;
    TickType_t last_position = now;
    TickType_t last_log = now - pdMS_TO_TICKS(1000);
    TickType_t last_status = now;
    TickType_t last_nmt = now;
    bool pending = false, connected = false, range_warned = false;
    bool node_seen = false;
    start_node(&c);

    while (1) {
        // Bound the receive batch so other nodes cannot starve timers and the task.
        twai_message_t msg;
        for (int batch = 0; batch < 32 && twai_receive(&msg, 0) == ESP_OK; ++batch) {
            now = xTaskGetTickCount();
            if (c.monitor) log_frame("RX", &msg);
            if (!msg.extd && !msg.rtr && msg.identifier == 0x700U + c.node &&
                msg.data_length_code == 1 &&
                (msg.data[0] == 0 || msg.data[0] == 4 || msg.data[0] == 5 || msg.data[0] == 127)) {
                if (!node_seen || msg.data[0] == 0 || msg.data[0] == 4) {
                    ESP_LOGI(TAG, "slot:%d node:%d heartbeat/boot-up state:0x%02X", slot_num, c.node, msg.data[0]);
                }
                node_seen = true;
                if (msg.data[0] == 0 || msg.data[0] == 4) start_node(&c);
            }
            uint32_t value;
            briter_sdo_result_t result = briter_decode_position(c.node, msg.identifier,
                msg.extd, msg.rtr, msg.data, msg.data_length_code, &value);
            if (result == BRITER_SDO_IGNORE) continue;
            node_seen = true;
            // Only responses to our outstanding 6004:00 upload count as samples.
            if (!pending) continue;
            pending = false;
            if (result == BRITER_SDO_ABORT) {
                ESP_LOGW(TAG, "slot:%d node:%d SDO abort 6004:00 code:0x%08" PRIX32, slot_num, c.node, value);
                continue;
            }
            if (!connected) {
                connected = true;
                stdreport_i(c.connected_report, 1);
                ESP_LOGI(TAG, "slot:%d encoder found node:%d - position data received", slot_num, c.node);
            }
            last_position = now;
            // Preserve the complete unsigned 32-bit value, even above INT32_MAX.
            char raw[11];
            snprintf(raw, sizeof(raw), "%" PRIu32, value);
            stdreport_s(c.value_report, raw);
            if (!range_warned && (uint64_t)value >= (uint64_t)c.turns * BRITER_COUNTS_PER_TURN) {
                ESP_LOGW(TAG, "slot:%d raw:%" PRIu32 " outside configured %d-turn range - check turns and encoder scaling",
                         slot_num, value, c.turns);
                range_warned = true;
            }
            if (now - last_log >= pdMS_TO_TICKS(1000)) {
                ESP_LOGI(TAG, "slot:%d raw:%" PRIu32 " (0x%08" PRIX32 ") turn:%" PRIu32 " singleTurn:%" PRIu32,
                         slot_num, value, value, value / BRITER_COUNTS_PER_TURN, value % BRITER_COUNTS_PER_TURN);
                last_log = now;
            }
        }

        now = xTaskGetTickCount();
        twai_status_info_t status;
        bool running = false;
        if (twai_get_status_info(&status) == ESP_OK) {
            running = status.state == TWAI_STATE_RUNNING;
            if (status.state == TWAI_STATE_BUS_OFF) {
                pending = false;
                ESP_LOGW(TAG, "slot:%d bus-off - recovering", slot_num);
                twai_initiate_recovery();
            } else if (status.state == TWAI_STATE_STOPPED) {
                if (twai_start() == ESP_OK) start_node(&c);
            }
            if (!connected && now - last_status >= pdMS_TO_TICKS(3000)) {
                ESP_LOGW(TAG, "slot:%d no position node:%d nodeSeen:%d bus:%d TEC:%" PRIu32 " REC:%" PRIu32 " txFailed:%" PRIu32 " busErr:%" PRIu32,
                         slot_num, c.node, node_seen, status.state, status.tx_error_counter,
                         status.rx_error_counter, status.tx_failed_count, status.bus_error_count);
                last_status = now;
            }
        }
        if (connected && now - last_position >= timeout_ticks) {
            connected = false;
            stdreport_i(c.connected_report, 0);
            ESP_LOGW(TAG, "slot:%d position timeout node:%d", slot_num, c.node);
        }
        if (pending && now - last_request >= response_ticks) pending = false;
        // A node powered later may be stopped without heartbeat enabled.
        if (running && !connected && now - last_nmt >= pdMS_TO_TICKS(1000)) {
            start_node(&c);
            last_nmt = now;
        }
        if (running && !pending && now - last_request >= poll_ticks) {
            const uint8_t request[8] = {0x40, 0x04, 0x60, 0, 0, 0, 0, 0};
            pending = send_frame(0x600U + c.node, request, sizeof(request), c.monitor) == ESP_OK;
            last_request = now;
        }
        vTaskDelay(pdMS_TO_TICKS(10) ? pdMS_TO_TICKS(10) : 1);
    }
}

void start_briterEncoderCANopen_task(int slot_num)
{
    char name[40];
    snprintf(name, sizeof(name), "task_briterCAN_%d", slot_num);
    if (xTaskCreate(briterEncoderCANopen_task, name, 4096, (void *)(intptr_t)slot_num,
                    configMAX_PRIORITIES - 10, NULL) != pdPASS) {
        ESP_LOGE(TAG, "slot:%d task creation failed", slot_num);
    }
}

const char *get_manifest_briterEncoderCANopen(void)
{
    return manifesto;
}
