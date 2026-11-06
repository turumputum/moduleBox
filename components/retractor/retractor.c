// ***************************************************************************
// TITLE
//      retractor - мотор Steadywin GIM8108-8 по CAN, управление скоростью
//
// PROJECT
//     moduleBox
// ***************************************************************************

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"

#include "retractor.h"
#include "retractor_motion.h"
#include "reporter.h"
#include "stateConfig.h"
#include "me_slot_config.h"

#include <stdcommand.h>
#include <stdreport.h>

#include <generated_files/gen_retractor.h>

extern uint8_t SLOTS_PIN_MAP[10][4];
extern configuration me_config;
extern stateStruct me_state;

#undef  LOG_LOCAL_LEVEL
#define LOG_LOCAL_LEVEL ESP_LOG_DEBUG
static const char *TAG = "RETRACTOR";

// Проверка шины на bus-off, мс
#define BUS_CHECK_MS            500
// Нет heartbeat от мотора дольше этого - связь потеряна, мс (драйвер шлёт его раз в 100 мс)
#define NO_RESPONSE_MS          1500
// Не чаще одного рапорта скорости за этот интервал, мс - оценка скорости
// приходит раз в 10 мс и дрожит около нуля
#define SPEED_REPORT_MIN_MS     100
// Повтор запроса замкнутого контура, если ось сама ушла в IDLE без ошибки
// (например перезагрузка драйвера), мс
#define CLOSED_LOOP_RETRY_MS    1000
// Пока мотор не отвечает - раз в этот интервал пишем в лог состояние шины, мс
#define LINK_LOG_MS             3000
// Сколько кадров с чужим ID показать в логе - дальше молчим, чтобы не залить
#define UNKNOWN_FRAMES_LOG_MAX  20
#define SPEED_TIMEOUT_MS        500

static const char *bitrate_names[] = { "500k", "1M", "250k", "125k", "100k" };

typedef enum {
    RCMD_setSpeed = 0,
    RCMD_setUpLimit,
    RCMD_setDownLimit,
    RCMD_close,
    RCMD_stop,
} RETRACTOR_CMD;

typedef struct {
    // --- опции ---
    int             active_state;
    int             maxCurrent;         // мА, 0 - не трогать настройку драйвера
    int             maxSpeed;           // об/мин
    int             accel;              // об/мин за секунду, 0 - без рампы
    float           velKp;              // Kp регулятора скорости
    float           velKi;              // Ki регулятора скорости
    uint8_t         node;               // node_id драйвера
    int             bitrate;
    int             refreshPeriod;      // мс
    int             speedReportFlag;
    int             canMonitor;
    int             encoderId;
    int             angleReportFlag;
    int             stopAngle;          // сотые градуса, -1 - не настроен
    int             stopTolerance;      // сотые градуса
    int             closeSpeed;         // об/мин, логическое направление
    int             closeTimeout;       // мс
    int             encoderTimeout;     // мс

    // --- состояние ---
    int             targetSpeed;        // об/мин, логическое направление
    float           cmdSpeed;           // об/мин после рампы
    int             actualSpeed;        // об/мин из оценки энкодера драйвера
    float           actualRpm;
    int             speedValid;
    TickType_t      lastMotorSpeedTick;
    retractor_encoder_sample_t encoder;
    int             encoderValid;
    TickType_t      lastEncoderTick;
    TickType_t      lastAngleReportTick;
    int             prevAngleReported;
    retractor_close_motion_t closeMotion;
    int             closing;
    int             closeRunning;
    int             stopPending;
    TickType_t      lastStopTick;
    const char *    closeFault;
    // Дополнительные концевики: 1 запрещает движение в соответствующую сторону.
    // Угол внешнего энкодера отдельно контролируется алгоритмом close.
    int             upLimit;
    int             downLimit;
    int             axisState;          // из heartbeat, -1 пока неизвестно
    uint32_t        axisErrors;         // активные ошибки из heartbeat
    // Авария защёлкивается до action/enable 1: ошибка у ODrive может погаснуть
    // сама (остыл, вернулось напряжение), но молча возобновлять вращение нельзя
    uint32_t        latchedErrors;
    int             busOk;
    int             linkOk;
    int             everRx;
    TickType_t      lastRxTick;
    TickType_t      lastBusCheckTick;
    TickType_t      lastClosedLoopReqTick;
    TickType_t      lastSpeedReportTick;
    TickType_t      lastLinkLogTick;
    int             unknownFramesLogged;
    int             prevSpeedReported;
    const char *    prevFaultReported;

    STDCOMMANDS     cmds;

    int             speedReport;
    int             faultReport;
    int             angleReport;
    int             closeStateReport;
} retractor_t;

/*
    Мотор Steadywin GIM8108-8 по CAN, протокол ODrive CANSimple - вращение с заданной скоростью в обе стороны
    Нужен внешний CAN-трансивер - ножка 0 RX, ножка 1 TX
    CAN-контроллер на устройстве один - не больше одного CAN-модуля
    slots: 0-5
*/
void configure_retractor(retractor_t *c, int slot_num)
{
    stdcommand_init(&c->cmds, slot_num);

    /* Стартовать выключенным до прихода action/enable 1 - Флаг
    */
    c->active_state = !get_option_flag_val(slot_num, "disableOnStart");
    ESP_LOGD(TAG, "[retractor_%d] active_state:%d", slot_num, c->active_state);

    /* Предельный ток мотора в мА - 0 оставляет настройку драйвера, По умолчанию 0
    */
    c->maxCurrent = get_option_int_val(slot_num, "maxCurrent", "mA", 0, 0, 60000);
    ESP_LOGD(TAG, "[retractor_%d] maxCurrent:%d mA", slot_num, c->maxCurrent);

    /* Предел скорости в об/мин - команда setSpeed ограничивается им, По умолчанию 100
    */
    c->maxSpeed = get_option_int_val(slot_num, "maxSpeed", "rpm", 100, 1, 3000);
    ESP_LOGD(TAG, "[retractor_%d] maxSpeed:%d rpm", slot_num, c->maxSpeed);

    /* Ускорение в об/мин за секунду - 0 выключает плавный разгон, По умолчанию 0
    */
    c->accel = get_option_int_val(slot_num, "accel", "rpm/s", 0, 0, 100000);
    ESP_LOGD(TAG, "[retractor_%d] accel:%d rpm/s", slot_num, c->accel);

    /* Kp регулятора скорости, По умолчанию 0,5
    */
    c->velKp = get_option_float_val(slot_num, "velKp", 0.5f, 0.0f, 1000.0f);
    ESP_LOGD(TAG, "[retractor_%d] velKp:%f", slot_num, c->velKp);

    /* Ki регулятора скорости - минус 1 это два Kp как в ODrive, По умолчанию минус 1
    */
    c->velKi = get_option_float_val(slot_num, "velKi", -1.0f, -1.0f, 1000.0f);
    if (c->velKi < 0.0f) c->velKi = c->velKp * 2.0f;
    ESP_LOGD(TAG, "[retractor_%d] velKi:%f", slot_num, c->velKi);

    // Штатная установка всех ретракторов: положительная логическая скорость
    // задаёт отрицательную скорость мотору, угол внешнего энкодера растёт.
    ESP_LOGD(TAG, "[retractor_%d] fixed direction: positive speed -> negative motor velocity, increasing encoder angle", slot_num);

    /* CAN ID драйвера 0-63, По умолчанию 1
    */
    c->node = get_option_int_val(slot_num, "motorId", "", 1, 0, 63);
    ESP_LOGD(TAG, "[retractor_%d] node:%d", slot_num, c->node);

    /* Скорость CAN шины, По умолчанию 500k
    */
    c->bitrate = get_option_enum_val(slot_num, "bitrate", "500k", "1M", "250k", "125k", "100k", NULL);
    if (c->bitrate < 0) c->bitrate = RCAN_BITRATE_500K;
    ESP_LOGD(TAG, "[retractor_%d] bitrate:%s", slot_num, bitrate_names[c->bitrate]);

    /* Частота обновления в Гц, По умолчанию 50, максимум 100
    */
    c->refreshPeriod = 1000 / get_option_int_val(slot_num, "refreshRate", "Hz", 50, 1, 100);
    ESP_LOGD(TAG, "[retractor_%d] refreshPeriod:%d ms", slot_num, c->refreshPeriod);

    /* Включить рапорты фактической скорости - Флаг
    */
    c->speedReportFlag = get_option_flag_val(slot_num, "speedReport");

    /* Только наблюдать CAN без команд мотору - Флаг
    */
    c->canMonitor = get_option_flag_val(slot_num, "canMonitor");

    /* CAN ID внешнего энкодера WitMotion JY-ME02-CAN, По умолчанию 80
    */
    c->encoderId = get_option_int_val(slot_num, "encoderId", "", 80, 0, 2047);

    /* Рапортовать угол внешнего энкодера в сотых градуса - Флаг
    */
    c->angleReportFlag = get_option_flag_val(slot_num, "angleReport");

    /* Угол остановки close в градусах от 0 до 360 - минус 1 запрещает close, По умолчанию минус 1
    */
    float stopAngle = get_option_float_val(slot_num, "stopAngle", -1.0f, -1.0f, 360.0f);
    c->stopAngle = !isfinite(stopAngle) || stopAngle < 0.0f ? -1 : (int)lroundf(stopAngle * 100.0f) % 36000;

    /* Допуск остановки по углу в сотых градуса, По умолчанию 50
    */
    c->stopTolerance = get_option_int_val(slot_num, "stopTolerance", "cdeg", 50, 1, 1000);

    /* Скорость затяжки со знаком направления в об/мин - ограничена maxSpeed, По умолчанию 30
    */
    c->closeSpeed = get_option_int_val(slot_num, "closeSpeed", "rpm", 30, -3000, 3000);
    if (c->closeSpeed > c->maxSpeed) c->closeSpeed = c->maxSpeed;
    if (c->closeSpeed < -c->maxSpeed) c->closeSpeed = -c->maxSpeed;

    /* Тайм-аут затяжки от команды close до остановки в мс, По умолчанию 30000
    */
    c->closeTimeout = get_option_int_val(slot_num, "closeTimeout", "ms", 30000, 100, 600000);

    /* Допустимый возраст данных положения энкодера при close в мс, По умолчанию 500
    */
    c->encoderTimeout = get_option_int_val(slot_num, "encoderTimeout", "ms", 500, 100, 10000);

    // Топик-база <deviceName>/retractor_<slot>: trigger - для event, action - чтобы executor доставлял команды
    {
        char t_str[strlen(me_config.deviceName) + strlen("/retractor_0") + 3];
        sprintf(t_str, "%s/retractor_%d", me_config.deviceName, slot_num);
        me_state.trigger_topic_list[slot_num] = strdup(t_str);
        me_state.action_topic_list[slot_num] = strdup(t_str);
        ESP_LOGD(TAG, "Standard topic base:%s", me_state.trigger_topic_list[slot_num]);
    }

    /* === REPORTS === */

    /* Фактическая скорость в об/мин со знаком направления
    */
    c->speedReport = stdreport_register(RPTT_int, slot_num, "rpm", "event/speed");

    /* Авария - none, noResponse, canBusOff, currentLimit, motorOverTemp, dcBusUnderVoltage и др, сброс - action/enable 1
    */
    c->faultReport = stdreport_register(RPTT_string, slot_num, "", "event/fault");

    /* Угол внешнего энкодера внутри оборота в сотых градуса от 0 до 35999
    */
    c->angleReport = stdreport_register(RPTT_int, slot_num, "cdeg", "event/angle");

    /* Состояние затяжки - idle, closing, closed, cancelled или причина остановки
    */
    c->closeStateReport = stdreport_register(RPTT_string, slot_num, "", "event/closeState");

    /* === COMMANDS === */

    /* Задать скорость в об/мин - знак задаёт направление, 0 - стоп с удержанием
    */
    stdcommand_register(&c->cmds, RCMD_setSpeed, "action/setSpeed", PARAMT_int);

    /* Крайнее положение в плюс 0-1 - 1 запрещает вращение с положительной скоростью
    */
    stdcommand_register(&c->cmds, RCMD_setUpLimit, "action/setUpLimit", PARAMT_int);

    /* Крайнее положение в минус 0-1 - 1 запрещает вращение с отрицательной скоростью
    */
    stdcommand_register(&c->cmds, RCMD_setDownLimit, "action/setDownLimit", PARAMT_int);

    /* Затянуть кабель до stopAngle с ограничениями тока, скорости и времени
    */
    stdcommand_register(&c->cmds, RCMD_close, "action/close", PARAMT_none);

    /* Прервать затяжку и выключить мотор без удержания
    */
    stdcommand_register(&c->cmds, RCMD_stop, "action/stop", PARAMT_none);

    /* Включить 1 или выключить 0 - выключенный вал свободен, повторная 1 сбрасывает аварию
    */
    stdcommand_register(&c->cmds, STDCMD_ENABLE, "action/enable", PARAMT_int);

    /* === EVENTS === */

    /* Состояние модуля - активен 1 или спит 0
    */
    stdreport_register(RPTT_int, slot_num, "", "event/enable");
}

// ---------------------------------------------------------------------------
// ------------------------------ Работа с мотором ---------------------------
// ---------------------------------------------------------------------------

static const char *axis_state_name(int state)
{
    switch (state) {
        case OD_AXIS_STATE_IDLE:        return "idle";
        case OD_AXIS_STATE_CLOSED_LOOP: return "closedLoop";
        case 0:                         return "undefined";
        case 2:                         return "startupSequence";
        case 3:                         return "fullCalibration";
        case 4:                         return "motorCalibration";
        case 6:                         return "encoderIndexSearch";
        case 7:                         return "encoderOffsetCalibration";
        default:                        return "other";
    }
}

static int retractor_encoder_frame(retractor_t *c, const twai_message_t *msg)
{
    if (msg->extd || msg->rtr || msg->identifier != c->encoderId) return 0;
    retractor_encoder_sample_t sample;
    if (retractor_decode_encoder(msg->data, msg->data_length_code, &sample)) {
        c->encoder = sample;
        c->encoderValid = 1;
        c->lastEncoderTick = xTaskGetTickCount();
        return 1;
    }
    return msg->data_length_code == 8 && msg->data[0] == 0x55 && msg->data[1] == 0x56;
}

static void retractor_report_angle(retractor_t *c)
{
    TickType_t now = xTaskGetTickCount();
    if (c->angleReportFlag && c->encoderValid &&
        now - c->lastEncoderTick < pdMS_TO_TICKS(c->encoderTimeout) &&
        c->encoder.angle != c->prevAngleReported &&
        now - c->lastAngleReportTick >= pdMS_TO_TICKS(100)) {
        c->prevAngleReported = c->encoder.angle;
        c->lastAngleReportTick = now;
        stdreport_i(c->angleReport, c->encoder.angle);
    }
}

static void retractor_stop(retractor_t *c, int slot_num, const char *state, const char *fault)
{
    c->closing = 0;
    c->closeRunning = 0;
    c->closeFault = fault;
    c->targetSpeed = 0;
    c->cmdSpeed = 0;
    c->stopPending = 1;
    c->lastStopTick = xTaskGetTickCount();
    // Удаляем старые команды скорости и запуска перед командой остановки.
    twai_clear_transmit_queue();
    od_set_input_vel(c->node, 0.0f);
    od_set_axis_state(c->node, OD_AXIS_STATE_IDLE);
    if (c->active_state) {
        c->active_state = 0;
        stdreport_enable(slot_num, 0);
    }
    stdreport_s(c->closeStateReport, (char *)state);
    ESP_LOGI(TAG, "[retractor_%d] close state:%s", slot_num, state);
}

/* Перевести ось в режим скорости и замкнутый контур */
static esp_err_t retractor_motor_start(retractor_t *c, int slot_num)
{
    esp_err_t err = od_clear_errors(c->node);
    if (err == ESP_OK) err = od_set_controller_mode(c->node, OD_CONTROL_MODE_VELOCITY, OD_INPUT_MODE_PASSTHROUGH);
    if (err == ESP_OK) err = od_set_input_vel(c->node, 0.0f);
    if (err == ESP_OK) err = od_set_axis_state(c->node, OD_AXIS_STATE_CLOSED_LOOP);
    if (err != ESP_OK) return err;
    c->latchedErrors = 0;
    if (!c->closing) c->targetSpeed = 0;
    c->cmdSpeed = 0;
    c->lastClosedLoopReqTick = xTaskGetTickCount();
    ESP_LOGD(TAG, "[retractor_%d] request closed loop", slot_num);
    return ESP_OK;
}

static void retractor_start_close(retractor_t *c, int slot_num)
{
    if (c->closing) return;  // повтор команды не продлевает тайм-аут
    TickType_t now = xTaskGetTickCount();
    const char *fault = NULL;
    if (c->stopAngle < 0 || c->maxCurrent <= 0 || c->closeSpeed == 0) fault = "closeNotConfigured";
    else if (!c->busOk) fault = "canBusOff";
    else if (!c->linkOk) fault = "noResponse";
    else if (!c->encoderValid || now - c->lastEncoderTick >= pdMS_TO_TICKS(c->encoderTimeout)) fault = "encoderNoResponse";
    else if (!c->speedValid || now - c->lastMotorSpeedTick >= pdMS_TO_TICKS(SPEED_TIMEOUT_MS)) fault = "speedNoResponse";
    else if (c->axisErrors || c->latchedErrors) fault = "motorError";
    else if (c->axisState != OD_AXIS_STATE_IDLE && c->axisState != OD_AXIS_STATE_CLOSED_LOOP) fault = "motorNotReady";
    else if (fabsf(c->actualRpm) > c->maxSpeed) fault = "speedLimit";
    else if ((c->closeSpeed > 0 && c->upLimit) || (c->closeSpeed < 0 && c->downLimit)) fault = "limit";
    if (fault) {
        retractor_stop(c, slot_num, fault, fault);
        return;
    }
    int direction = retractor_close_direction(c->closeSpeed);
    if (retractor_close_begin(&c->closeMotion, c->encoder.angle, c->stopAngle,
                             direction, c->stopTolerance, now * portTICK_PERIOD_MS) == RETRACTOR_CLOSED) {
        retractor_stop(c, slot_num, "closed", NULL);
        return;
    }
    c->closeFault = NULL;
    c->closing = 1;
    c->closeRunning = 0;
    c->stopPending = 0;
    // Для close нужен явный положительный предел тока и предел скорости драйвера.
    esp_err_t err = od_set_limits(c->node, (float)c->maxSpeed / 60.0f, (float)c->maxCurrent / 1000.0f);
    if (err == ESP_OK) err = retractor_motor_start(c, slot_num);
    if (err != ESP_OK) {
        retractor_stop(c, slot_num, "canTxFailed", "canTxFailed");
        return;
    }
    c->targetSpeed = c->closeSpeed;
    if (!c->active_state) {
        c->active_state = 1;
        stdreport_enable(slot_num, 1);
    }
    stdreport_s(c->closeStateReport, "closing");
}

/* Мотор появился на шине: старт системы, подключение или перезагрузка драйвера */
static void retractor_on_online(retractor_t *c, int slot_num)
{
    ESP_LOGI(TAG, "[retractor_%d] motor online, node:%d", slot_num, c->node);
    od_request(c->node, OD_CMD_GET_VERSION);
    od_request(c->node, OD_CMD_BUS_VOLTAGE_CURRENT);
    if (c->maxCurrent > 0) {
        // Предел скорости с запасом: ODrive считает ошибкой превышение
        // vel_limit, а под нагрузкой регулятор может кратко его перескочить.
        // Свой предел скорости держит сам модуль (maxSpeed)
        float velLimit = (float)c->maxSpeed * 1.25f / 60.0f;
        od_set_limits(c->node, velLimit, (float)c->maxCurrent / 1000.0f);
        ESP_LOGI(TAG, "[retractor_%d] limits: current %d mA, speed %d rpm",
                 slot_num, c->maxCurrent, (int)lroundf(velLimit * 60.0f));
    }
    // Коэффициенты драйвер не сохраняет - шлём при каждом появлении мотора
    od_set_vel_gains(c->node, c->velKp, c->velKi);
    ESP_LOGI(TAG, "[retractor_%d] vel gains: Kp %.3f Ki %.3f", slot_num, c->velKp, c->velKi);
    if (c->active_state && c->latchedErrors == 0) {
        retractor_motor_start(c, slot_num);
    }
}

static void retractor_on_motor_frame(retractor_t *c, int cmd, const twai_message_t *msg, int slot_num)
{
    switch (cmd) {
        case OD_CMD_HEARTBEAT: {
            c->lastRxTick = xTaskGetTickCount();
            c->everRx = 1;
            uint32_t errors = od_get_u32(msg, 0);
            int state = msg->data[4];
            if (state == OD_AXIS_STATE_IDLE) c->stopPending = 0;
            if (state != c->axisState) {
                ESP_LOGI(TAG, "[retractor_%d] axis state %s -> %s", slot_num,
                         axis_state_name(c->axisState), axis_state_name(state));
                c->axisState = state;
            }
            if (errors != c->axisErrors) {
                c->axisErrors = errors;
                if (errors) {
                    ESP_LOGW(TAG, "[retractor_%d] axis error 0x%08lx %s", slot_num, errors, od_error_name(errors));
                    // Подробности - активные ошибки и причина отключения
                    od_request(c->node, OD_CMD_GET_ERROR);
                } else {
                    ESP_LOGI(TAG, "[retractor_%d] axis error cleared", slot_num);
                }
            }
            if (errors && c->active_state) {
                c->latchedErrors |= errors;
                c->targetSpeed = 0;
            }
            break;
        }

        case OD_CMD_ENCODER_ESTIMATES: {
            float rpm = od_get_float(msg, 4) * 60.0f;
            if (!isfinite(rpm) || fabsf(rpm) > 100000.0f) {
                c->speedValid = 0;
                break;
            }
            c->actualRpm = rpm;
            c->actualSpeed = -(int)lroundf(rpm);
            c->speedValid = 1;
            c->lastMotorSpeedTick = xTaskGetTickCount();
            break;
        }

        case OD_CMD_GET_ERROR: {
            uint32_t disarm = od_get_u32(msg, 4);
            ESP_LOGW(TAG, "[retractor_%d] active errors 0x%08lx, disarm reason 0x%08lx %s", slot_num,
                     od_get_u32(msg, 0), disarm, od_error_name(disarm));
            break;
        }

        case OD_CMD_GET_VERSION:
            ESP_LOGI(TAG, "[retractor_%d] driver protocol:%d hw:%d.%d.%d fw:%d.%d.%d", slot_num,
                     msg->data[0], msg->data[1], msg->data[2], msg->data[3],
                     msg->data[4], msg->data[5], msg->data[6]);
            break;

        case OD_CMD_BUS_VOLTAGE_CURRENT: {
            int mv = (int)lroundf(od_get_float(msg, 0) * 1000.0f);
            ESP_LOGI(TAG, "[retractor_%d] bus voltage %d mV", slot_num, mv);
            break;
        }

        default:
            break;
    }
}

/* Разбор всего, что пришло по шине за тик */
static void retractor_receive(retractor_t *c, int slot_num)
{
    twai_message_t msg;
    for (int n = 0; n < 64 && twai_receive(&msg, 0) == ESP_OK; n++) {
        if (retractor_encoder_frame(c, &msg)) continue;
        int cmd = od_frame_cmd(c->node, &msg);
        if (cmd >= 0) {
            retractor_on_motor_frame(c, cmd, &msg, slot_num);
            continue;
        }
        if (c->unknownFramesLogged < UNKNOWN_FRAMES_LOG_MAX) {
            c->unknownFramesLogged++;
            ESP_LOGW(TAG, "[retractor_%d] unknown frame id:0x%lx%s%s dlc:%d data:%02x %02x %02x %02x %02x %02x %02x %02x",
                     slot_num, msg.identifier, msg.extd ? "(ext)" : "", msg.rtr ? "(rtr)" : "", msg.data_length_code,
                     msg.data[0], msg.data[1], msg.data[2], msg.data[3],
                     msg.data[4], msg.data[5], msg.data[6], msg.data[7]);
        }
    }
}

static const char *retractor_fault_string(retractor_t *c)
{
    if (!c->busOk)  return "canBusOff";
    if (!c->linkOk) return "noResponse";
    if (c->closeFault) return c->closeFault;
    return od_error_name(c->latchedErrors);
}

static void retractor_check_close(retractor_t *c, int slot_num, TickType_t now)
{
    if (!c->closing) return;
    const char *fault = NULL;
    retractor_close_result_t result = retractor_close_update(&c->closeMotion,
        c->encoder.angle, (now - c->lastEncoderTick) * portTICK_PERIOD_MS,
        now * portTICK_PERIOD_MS, c->closeTimeout, c->encoderTimeout, c->stopTolerance);
    if (result == RETRACTOR_CLOSE_TIMEOUT) fault = "closeTimeout";
    else if (result == RETRACTOR_ENCODER_LOST) fault = "encoderNoResponse";
    else if (result == RETRACTOR_WRONG_DIRECTION) fault = "wrongDirection";
    else if (!c->busOk) fault = "canBusOff";
    else if (!c->linkOk) fault = "noResponse";
    else if (c->axisErrors || c->latchedErrors) fault = od_error_name(c->axisErrors | c->latchedErrors);
    else if (!c->speedValid || now - c->lastMotorSpeedTick >= pdMS_TO_TICKS(SPEED_TIMEOUT_MS)) fault = "speedNoResponse";
    else if (fabsf(c->actualRpm) > c->maxSpeed) fault = "speedLimit";
    else if ((c->closeSpeed > 0 && c->upLimit) || (c->closeSpeed < 0 && c->downLimit)) fault = "limit";
    else if (c->closeRunning && c->axisState != OD_AXIS_STATE_CLOSED_LOOP) fault = "motorNotReady";
    if (fault) retractor_stop(c, slot_num, fault, fault);
    else if (result == RETRACTOR_CLOSED) retractor_stop(c, slot_num, "closed", NULL);
    else {
        if (c->axisState == OD_AXIS_STATE_CLOSED_LOOP) c->closeRunning = 1;
        c->targetSpeed = c->closeSpeed;
    }
}

// ---------------------------------------------------------------------------
// ---------------------------------- Задача ---------------------------------
// ---------------------------------------------------------------------------

/* Ограничиваем вывод отдельно для каждого ID: поток мотора не должен скрыть
   медленный энкодер или заблокировать задачу печатью каждого CAN-кадра. */
static void retractor_monitor(retractor_t *c, int slot_num)
{
    struct {
        twai_message_t msg;
        int kind;
        uint32_t count;
        uint32_t reported;
    } frames[16] = {0};
    int used = 0;
    uint32_t untracked = 0;
    TickType_t lastLog = xTaskGetTickCount();
    ESP_LOGW(TAG, "[retractor_%d] CAN monitor at %s, no motor commands", slot_num,
             bitrate_names[c->bitrate]);
    waitForWorkPermit(slot_num);
    stdreport_enable(slot_num, 0);
    while (1) {
        twai_message_t msg;
        // Бюджет на проход - не зависаем на непрерывно занятой шине.
        for (int n = 0; n < 64 && twai_receive(&msg, 0) == ESP_OK; n++) {
            retractor_encoder_frame(c, &msg);
            // WitMotion передаёт несколько типов пакетов на одном CAN ID.
            int kind = !msg.rtr && msg.data_length_code >= 2 && msg.data[0] == 0x55
                       ? msg.data[1] : -1;
            int i;
            for (i = 0; i < used; i++) {
                if (frames[i].msg.identifier == msg.identifier &&
                    frames[i].msg.extd == msg.extd && frames[i].msg.rtr == msg.rtr &&
                    frames[i].kind == kind) break;
            }
            if (i == used) {
                if (used == 16) { untracked++; continue; }
                used++;
            }
            frames[i].msg = msg;
            frames[i].kind = kind;
            frames[i].count++;
        }
        TickType_t now = xTaskGetTickCount();
        retractor_report_angle(c);
        if (now - lastLog >= pdMS_TO_TICKS(1000)) {
            lastLog = now;
            for (int i = 0; i < used; i++) {
                uint32_t received = frames[i].count - frames[i].reported;
                if (!received) continue;
                frames[i].reported = frames[i].count;
                twai_message_t *m = &frames[i].msg;
                char hex[25] = {0};
                int len = m->rtr ? 0 : m->data_length_code;
                if (len > 8) len = 8;
                for (int b = 0; b < len; b++) snprintf(hex + b * 3, 4, "%02x ", m->data[b]);
                ESP_LOGW(TAG, "[retractor_%d] CAN id:0x%lx%s%s dlc:%d count:%lu delta:%lu data:%s",
                         slot_num, m->identifier, m->extd ? "(ext)" : "", m->rtr ? "(rtr)" : "",
                         m->data_length_code, frames[i].count, received, hex);
                // JY-ME02-CAN manual v24-10-21, section 5-1, page 19.
                if (!m->extd && !m->rtr && m->identifier == c->encoderId &&
                    m->data_length_code == 8 && m->data[0] == 0x55) {
                    uint16_t value = (uint16_t)m->data[2] | ((uint16_t)m->data[3] << 8);
                    if (m->data[1] == 0x55) {
                        int16_t speed = (int16_t)((uint16_t)m->data[4] | ((uint16_t)m->data[5] << 8));
                        int16_t turns = (int16_t)((uint16_t)m->data[6] | ((uint16_t)m->data[7] << 8));
                        // Для перевода speedRaw в градусы/с нужно знать настроенное
                        // время измерения скорости энкодера - не считаем его по умолчанию.
                        ESP_LOGW(TAG, "[retractor_%d] encoder angle:%.5f deg turns:%d speedRaw:%d",
                                 slot_num, (double)value * 360.0 / 32768.0, turns, speed);
                    } else if (m->data[1] == 0x56) {
                        ESP_LOGW(TAG, "[retractor_%d] encoder temperature:%.2f C",
                                 slot_num, (double)(int16_t)value / 100.0);
                    }
                }
                int cmd = od_frame_cmd(c->node, m);
                if (cmd == OD_CMD_HEARTBEAT && m->data_length_code >= 5) {
                    ESP_LOGW(TAG, "[retractor_%d] motor node:%d state:%s errors:0x%08lx %s",
                             slot_num, c->node, axis_state_name(m->data[4]),
                             od_get_u32(m, 0), od_error_name(od_get_u32(m, 0)));
                } else if (cmd == OD_CMD_ENCODER_ESTIMATES && m->data_length_code == 8) {
                    ESP_LOGW(TAG, "[retractor_%d] motor position:%.6f turns speed:%.3f rpm",
                             slot_num, od_get_float(m, 0), od_get_float(m, 4) * 60.0f);
                }
            }
            if (untracked) ESP_LOGW(TAG, "CAN monitor extra-ID frames:%lu", untracked);
            rcan_log_status("monitor,");
            rcan_check_bus();
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void retractor_task(void *arg)
{
    int slot_num = (int)(intptr_t)arg;
    retractor_t *c = calloc(1, sizeof(retractor_t));
    STDCOMMAND_PARAMS params = { 0 };

    configure_retractor(c, slot_num);
    c->busOk = 1;
    c->axisState = -1;
    c->prevSpeedReported = INT32_MIN;
    c->prevAngleReported = INT32_MIN;

    me_state.command_queue[slot_num] = xQueueCreate(15, sizeof(command_message_t));

    int rx_pin = SLOTS_PIN_MAP[slot_num][0];
    int tx_pin = SLOTS_PIN_MAP[slot_num][1];

    /* nSLEEP драйвера выходов слота - без него выход в высоком импедансе */
    enableSlotDriver(slot_num);

    if (rcan_init(tx_pin, rx_pin, (rcan_bitrate_t)c->bitrate) != ESP_OK) {
        // Контроллер TWAI один: занят другим CAN-модулем или ножки не годятся
        ESP_LOGE(TAG, "[retractor_%d] CAN init failed - task terminated", slot_num);
        waitForWorkPermit(slot_num);
        stdreport_s(c->faultReport, "canInitFailed");
        free(c);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "[retractor_%d] CAN started rx:%d tx:%d bitrate:%s, waiting for motor node:%d",
             slot_num, rx_pin, tx_pin, bitrate_names[c->bitrate], c->node);

    if (c->canMonitor) retractor_monitor(c, slot_num);

    // Заданная скорость держится, пока не придёт другая команда. Контроллер мог
    // перезагрузиться при вращающемся моторе - освобождаем вал. Запуск - когда
    // мотор пришлёт heartbeat (motor online)
    od_set_axis_state(c->node, OD_AXIS_STATE_IDLE);

    waitForWorkPermit(slot_num);
    stdreport_enable(slot_num, c->active_state);
    stdreport_s(c->closeStateReport, "idle");

    TickType_t lastWakeTime = xTaskGetTickCount();
    while (1) {
        // Чтение до команды close - проверяем свежие данные того же прохода.
        retractor_receive(c, slot_num);
        TickType_t now = xTaskGetTickCount();

        // --- команды ---
        int cmd = stdcommand_receive(&c->cmds, &params, 0);
        switch (cmd) {
            case -1:
                break;

            case STDCMD_ENABLE:
                if (params.count > 0) {
                    if (c->closing) {
                        retractor_stop(c, slot_num, "cancelled", NULL);
                        break;
                    }
                    int new_state = params.p[0].i ? 1 : 0;
                    if (new_state) {
                        // Повторная 1 тоже проходит - так сбрасывается авария
                        c->closeFault = NULL;
                        c->stopPending = 0;
                        if (retractor_motor_start(c, slot_num) != ESP_OK) {
                            retractor_stop(c, slot_num, "canTxFailed", "canTxFailed");
                            break;
                        }
                    } else {
                        od_set_axis_state(c->node, OD_AXIS_STATE_IDLE);
                        c->targetSpeed = 0;
                        c->cmdSpeed = 0;
                    }
                    if (new_state != c->active_state) {
                        c->active_state = new_state;
                        ESP_LOGD(TAG, "[retractor_%d] enable:%d", slot_num, c->active_state);
                        stdreport_enable(slot_num, c->active_state);
                    }
                }
                break;

            case RCMD_setSpeed:
                if (c->closing) {
                    retractor_stop(c, slot_num, "cancelled", NULL);
                    break;
                }
                if (!c->active_state) {
                    ESP_LOGD(TAG, "[retractor_%d] disabled, setSpeed ignored", slot_num);
                    break;
                }
                c->targetSpeed = params.p[0].i;
                if (c->targetSpeed > c->maxSpeed)  c->targetSpeed = c->maxSpeed;
                if (c->targetSpeed < -c->maxSpeed) c->targetSpeed = -c->maxSpeed;
                ESP_LOGD(TAG, "[retractor_%d] setSpeed:%d", slot_num, c->targetSpeed);
                break;

            case RCMD_setUpLimit:
                c->upLimit = params.p[0].i ? 1 : 0;
                ESP_LOGD(TAG, "[retractor_%d] upLimit:%d", slot_num, c->upLimit);
                break;

            case RCMD_setDownLimit:
                c->downLimit = params.p[0].i ? 1 : 0;
                ESP_LOGD(TAG, "[retractor_%d] downLimit:%d", slot_num, c->downLimit);
                break;

            case RCMD_close:
                retractor_start_close(c, slot_num);
                break;

            case RCMD_stop:
                retractor_stop(c, slot_num, "cancelled", NULL);
                break;
        }

        // --- шина и связь с мотором ---
        now = xTaskGetTickCount();
        if ((now - c->lastBusCheckTick) >= pdMS_TO_TICKS(BUS_CHECK_MS)) {
            c->lastBusCheckTick = now;
            c->busOk = !rcan_check_bus();
        }

        int linkNow = c->everRx && ((now - c->lastRxTick) < pdMS_TO_TICKS(NO_RESPONSE_MS));
        if (linkNow && !c->linkOk) {
            c->linkOk = 1;
            retractor_on_online(c, slot_num);
        } else if (!linkNow && c->linkOk) {
            ESP_LOGW(TAG, "[retractor_%d] motor not responding", slot_num);
            c->targetSpeed = 0;
            c->axisState = -1;
            c->lastLinkLogTick = now;
            rcan_log_status("link lost,");
        }
        c->linkOk = linkNow;
        retractor_check_close(c, slot_num, now);

        // Повторяем выключение до подтверждённого IDLE, в том числе после bus-off.
        if (c->stopPending && now - c->lastStopTick >= pdMS_TO_TICKS(100)) {
            c->lastStopTick = now;
            od_set_input_vel(c->node, 0.0f);
            od_set_axis_state(c->node, OD_AXIS_STATE_IDLE);
        }

        // Пока связи нет - периодически показываем, что происходит на шине
        if (!c->linkOk && (now - c->lastLinkLogTick) >= pdMS_TO_TICKS(LINK_LOG_MS)) {
            c->lastLinkLogTick = now;
            ESP_LOGW(TAG, "[retractor_%d] no heartbeat from motor node:%d at %s",
                     slot_num, c->node, bitrate_names[c->bitrate]);
            rcan_log_status("no reply,");
        }

        // Ось ушла в IDLE без ошибки (перезагрузка драйвера и т п) - возвращаем контур
        if (c->active_state && c->linkOk && c->latchedErrors == 0 &&
            c->axisState == OD_AXIS_STATE_IDLE &&
            (now - c->lastClosedLoopReqTick) >= pdMS_TO_TICKS(CLOSED_LOOP_RETRY_MS)) {
            if (retractor_motor_start(c, slot_num) != ESP_OK && c->closing)
                retractor_stop(c, slot_num, "canTxFailed", "canTxFailed");
        }

        // --- крайние положения: в запрещённую сторону не едем ---
        if (c->upLimit && c->targetSpeed > 0)   c->targetSpeed = 0;
        if (c->downLimit && c->targetSpeed < 0) c->targetSpeed = 0;
        if ((c->upLimit && c->cmdSpeed > 0) || (c->downLimit && c->cmdSpeed < 0)) {
            c->cmdSpeed = 0;    // упёрлись - останавливаемся сразу, без рампы
        }

        // --- скорость ---
        // Команда повторяется каждый тик - если в драйвере включён сторожевой
        // таймер оси, он остановит мотор, когда команды перестанут приходить
        int running = c->active_state && c->linkOk && c->busOk &&
                      c->latchedErrors == 0 && c->axisState == OD_AXIS_STATE_CLOSED_LOOP;
        if (running) {
            float target = (float)c->targetSpeed;
            if (c->accel > 0) {
                float step = (float)c->accel * (float)c->refreshPeriod / 1000.0f;
                if (c->cmdSpeed < target) {
                    c->cmdSpeed += step;
                    if (c->cmdSpeed > target) c->cmdSpeed = target;
                } else if (c->cmdSpeed > target) {
                    c->cmdSpeed -= step;
                    if (c->cmdSpeed < target) c->cmdSpeed = target;
                }
            } else {
                c->cmdSpeed = target;
            }
            esp_err_t err = od_set_input_vel(c->node, retractor_motor_velocity(c->cmdSpeed));
            if (err != ESP_OK && c->closing) retractor_stop(c, slot_num, "canTxFailed", "canTxFailed");
        } else {
            c->cmdSpeed = 0;
        }

        // --- рапорты ---
        retractor_report_angle(c);
        const char *fault = retractor_fault_string(c);
        if (fault != c->prevFaultReported) {
            c->prevFaultReported = fault;
            stdreport_s(c->faultReport, (char *)fault);
        }

        if (c->speedReportFlag && c->actualSpeed != c->prevSpeedReported &&
            (now - c->lastSpeedReportTick) >= pdMS_TO_TICKS(SPEED_REPORT_MIN_MS)) {
            c->prevSpeedReported = c->actualSpeed;
            c->lastSpeedReportTick = now;
            stdreport_i(c->speedReport, c->actualSpeed);
        }

        vTaskDelayUntil(&lastWakeTime, pdMS_TO_TICKS(c->refreshPeriod));
    }
}

void start_retractor_task(int slot_num)
{
    uint32_t heapBefore = xPortGetFreeHeapSize();
    char tmpString[60];
    sprintf(tmpString, "task_retractor_%d", slot_num);
    xTaskCreatePinnedToCore(retractor_task, tmpString, 1024*4, (void*)(intptr_t)slot_num, configMAX_PRIORITIES-5, NULL, 1);
    ESP_LOGD(TAG, "retractor task created for slot:%d Heap usage:%lu free heap:%u",
             slot_num, heapBefore - xPortGetFreeHeapSize(), xPortGetFreeHeapSize());
}

const char * get_manifest_retractor()
{
    return manifesto;
}
