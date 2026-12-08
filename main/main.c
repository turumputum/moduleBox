/* Control with a touch pad playing MP3 files from SD Card

 This example code is in the Public Domain (or CC0 licensed, at your option.)

 Unless required by applicable law or agreed to in writing, this
 software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
 CONDITIONS OF ANY KIND, either express or implied.
 */
#include <sd_card.h>
#include <string.h>
#include <errno.h>

#include "freertos/FreeRTOS.h"
#include "freertos/FreeRTOSConfig.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "esp_freertos_hooks.h"

#include "esp_log.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "esp_heap_caps.h"
#include "esp_rom_sys.h"

#include "esp_peripherals.h"
#include "periph_sdcard.h"
#include "periph_touch.h"
#include "periph_button.h"
#include "input_key_service.h"
#include "periph_adc_button.h"
#include "board.h"
#include "udplink.h"

// #include "rtp_play.h"
#include <stdio.h>
#include <stdlib.h>
#include "esp_task_wdt.h"
#include "esp_vfs_fat.h"
#include "esp_heap_caps.h"
#include "esp_private/system_internal.h"   /* esp_reset_reason_set_hint */
#include "../bootloader_components/main/bootldsd_hint.h"
#include "esp_spiffs.h"
// #include "sdmmc_cmd.h"
// #include "driver/sdmmc_host.h"
// #include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "sdmmc_cmd.h"
#include "sdcard_list.h"
#include "sdcard_scan.h"
#include "sdkconfig.h"
#include "driver/adc.h"
#include "esp_adc_cal.h"

#include "stateConfig.h"
#include "stdreport.h"

#include "audioPlayer.h"

#include "LAN.h"
#include "artNet.h"
#include "inttypes.h"
#include "WIFI.h"

#include "ftp.h"

#include "lwip/dns.h"

#include "esp_console.h"
#include "linenoise/linenoise.h"
#include "argtable3/argtable3.h"
#include "esp_vfs_cdcacm.h"
#include "myMqtt.h"
#include "tusb.h"
#include "me_slot_config.h"
#include "executor.h"
#include "reporter.h"
#include "encoders.h"
#include "rfid.h"
#include "in_out.h"


#include "myCDC.h"

#include "p9813.h"

#include "3n_MOSFET.h"
#include "swiper.h"
//#include "smartLed.h"
#include "someUnique.h"

#include <manifest.h>
#include <mbdebug.h>
#include <moduleboxapp.h>

#include <scheduler.h>





extern uint8_t SLOTS_PIN_MAP[10][4];

extern void board_init(void);



#define MDNS_ENABLE_DEBUG 0

static const char *TAG = "MAIN";

#define SPI_DMA_CHAN 1
// #define MOUNT_POINT "/sdcard"
// static const char *MOUNT_POINT = "/sdcard";

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT BIT1

#undef  LOG_LOCAL_LEVEL
#define LOG_LOCAL_LEVEL ESP_LOG_DEBUG

#define CONFIG_FREERTOS_HZ 1000

#undef  CFG_TUSB_DEBUG
#define CFG_TUSB_DEBUG 3


int FTP_TASK_FINISH_BIT = BIT2;
EventGroupHandle_t xEventTask;



extern uint8_t FTP_SESSION_START_FLAG;
extern uint8_t FLAG_PC_AVAILEBLE;
extern uint8_t FLAG_PC_EJECT;

extern void usb_device_task(void *param);
extern void set_usb_debug(void);

//RTC_NOINIT_ATTR int RTC_flagMscEnabled;

extern exec_message_t exec_message;
extern QueueHandle_t exec_mailbox;

wl_handle_t s_wl_handle = WL_INVALID_HANDLE;

// static task
#define USBD_STACK_SIZE 8192  // увеличен с 4096: sdmmc_read_sectors вызывается из tud_msc_read10_cb
StackType_t usb_device_stack[USBD_STACK_SIZE];
StaticTask_t usb_device_taskdef;


#define CDC_STACK_SZIE      (configMINIMAL_STACK_SIZE*6)
StackType_t cdc_stack[CDC_STACK_SZIE];
StaticTask_t cdc_taskdef;
// static task for cdc
// #define CDC_STACK_SZIE      (configMINIMAL_STACK_SIZE*3)
// StackType_t cdc_stack[CDC_STACK_SZIE];
// StaticTask_t cdc_taskdef;
// void usb_device_task(void *param);
// void cdc_task(void *params);

// int isMscEnabled() {
//	return flagMscEnabled;
// }

#define RTC_FLAG_DISABLED_VALUE 0xAAAA5555

configuration me_config;
stateStruct me_state;

uint32_t ADC_AVERAGE;

#define RELAY_1_GPIO GPIO_NUM_18
#define RELAY_2_GPIO GPIO_NUM_48

void ftp_task(void *pvParameters);

void nvs_init()
{
	uint32_t startTick = xTaskGetTickCount();
	uint32_t heapBefore = xPortGetFreeHeapSize();
	esp_err_t ret;
	ret = nvs_flash_init();
	if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND)
	{
		ESP_ERROR_CHECK(nvs_flash_erase());
		ret = nvs_flash_init();
	}
	ESP_ERROR_CHECK(ret);

	ESP_LOGD(TAG, "NVS init complite. Duration: %ld ms. Heap usage: %lu free heap:%u", (xTaskGetTickCount() - startTick) * portTICK_PERIOD_MS, heapBefore - xPortGetFreeHeapSize(), xPortGetFreeHeapSize());
}


void setLogLevel(uint8_t level){
	if (level == 3){
		level = ESP_LOG_INFO;
	}
	else if (level == 4){
		level = ESP_LOG_DEBUG;
	}
	else if (level == 2){
		level = ESP_LOG_WARN;
	}
	else if (level == 1){
		level = ESP_LOG_ERROR;
	}
	else if (level == 0){
		level = ESP_LOG_NONE;
	}
	else if (level == 5){
		level = ESP_LOG_VERBOSE;
	}

	esp_log_level_set("*", ESP_LOG_ERROR);
	esp_log_level_set("stateConfig", level);
	esp_log_level_set("console", level);
	esp_log_level_set("MAIN", level);
	esp_log_level_set(TAG, level);
	esp_log_level_set("AUDIO", level);
	esp_log_level_set("WAV", level);
	esp_log_level_set("TIMER", level);
	esp_log_level_set("RANDOM", level);
	esp_log_level_set("STARTUP", level);
	esp_log_level_set("AUDIO_ELEMENT", ESP_LOG_ERROR);
	esp_log_level_set("MP3_DECODER", ESP_LOG_ERROR);
	esp_log_level_set("CODEC_ELEMENT_HELPER:", ESP_LOG_ERROR);
	esp_log_level_set("FATFS_STREAM", ESP_LOG_ERROR);
	esp_log_level_set("AUDIO_PIPELINE", ESP_LOG_ERROR);
	esp_log_level_set("I2S_STREAM", ESP_LOG_ERROR);
	esp_log_level_set("RSP_FILTER", ESP_LOG_ERROR);
	esp_log_level_set("WIFI", level);
	esp_log_level_set("esp_netif_handlers", level);
	esp_log_level_set("[FTP]", level);
	esp_log_level_set("system_api", level);
	esp_log_level_set("MDNS", level);
	esp_log_level_set("mqtt", level);
	esp_log_level_set("leds", level);
	esp_log_level_set("ST7789", level);
	esp_log_level_set("JPED_Decoder", ESP_LOG_ERROR);
	esp_log_level_set("SDMMC", level);
	esp_log_level_set("ME_SLOT_CONFIG", level);
	esp_log_level_set("BUTTONS", level);
	esp_log_level_set("EXECUTOR", level);
	esp_log_level_set("REPORTER", level);
	esp_log_level_set("LAN", level);
	esp_log_level_set("[UDP]", level);
	esp_log_level_set("artNet", level);
	esp_log_level_set("ARTNET_XL", level);
	esp_log_level_set("3n_MOSFET", level);
	esp_log_level_set("RFID", level);
	esp_log_level_set("ENCODER", level);
	esp_log_level_set("DISTANCE_SENS", level);
	esp_log_level_set("P9813", level);
	esp_log_level_set("TACHOMETER", level);
	esp_log_level_set("ANALOG", level);
	esp_log_level_set("ADC1", level);
	esp_log_level_set("PN532", level);
	esp_log_level_set("STEPPER", level);
	esp_log_level_set("IN_OUT", level);
	esp_log_level_set("SMART_LED", level);
	esp_log_level_set("myCDC", level);
	esp_log_level_set("SENSOR_2CH", level);
	esp_log_level_set("TENZO_BUTTON", level);
	esp_log_level_set("HID_BUTTON", level);
	esp_log_level_set("USB", level);
	esp_log_level_set("FLYWHEEL", level);
	esp_log_level_set("VIRTUAL_SLOTS", level);
	esp_log_level_set("myHID", level);
	esp_log_level_set("DWIN_UART", level);
	esp_log_level_set("SWIPER", level);
	esp_log_level_set("SOME_UNIQUE", level);
	esp_log_level_set("AUDIO_LAN", level);
	esp_log_level_set("OPUS_LAN", level);
	esp_log_level_set("RTP_STREAM", level);
	esp_log_level_set("ONE_WIRE", level);
	esp_log_level_set("ACCEL", level);
	esp_log_level_set("STEADYWIN", level);
	esp_log_level_set("RETRACTOR", level);
	esp_log_level_set("RETRACTOR_CAN", level);
	esp_log_level_set("VESC", level);
	esp_log_level_set("PPM", level);
	esp_log_level_set("CRSF", level);
	esp_log_level_set("RGB|HSV", level);
	esp_log_level_set("rmt", level);
	esp_log_level_set("servoDev", level);
	esp_log_level_set("PPMservo", level);
	esp_log_level_set("CyberGear", level);
	esp_log_level_set("BUTTON_LEDS", level);
	esp_log_level_set("PHONE_DIALER", level);
	esp_log_level_set("MASQUERADE", level);
	esp_log_level_set("TESTSD", level);
	}


void heap_report(){
	while(1){
		ESP_LOGD(TAG, "free Heap size %d", xPortGetFreeHeapSize());
		vTaskDelay(pdMS_TO_TICKS(1000));
	}
}


bool startNetworkServices()
{
	bool result 			= false;
	char errorString		[40] = "";

	if (me_config.LAN_enable || me_config.WIFI_enable)
	{
		if (me_config.LAN_enable == 1)	
		{
			if (LAN_init() != 0)
			{
				sprintf(errorString, "%s", "LAN init failed");
			}
			else
				result = true;
		}
		if (me_config.WIFI_enable == 1)
		{
			if (wifiInit() != ESP_OK)
			{
				sprintf(errorString, "%s", "WIFI init failed");
			}
			else
				result = true;
		}

		if (result)
		{
extern int network_get_active_interfaces();
			bool ready = false;

			ESP_LOGD(TAG, "waiting for active interfaces...");

			// Фоновое ожидание без таймаута (мы уже в network_services_task):
			// сервисы стартуют, как только поднимется любой интерфейс.
			// WiFi может подключиться спустя любое время - его ретрай бесконечен.
			while (!ready)
			{
				if (((ESP_OK == me_state.WIFI_init_res) || (ESP_OK == me_state.LAN_init_res))
					&& (network_get_active_interfaces() > 0))
				{
					ready = true;
					break;
				}
				vTaskDelay(pdMS_TO_TICKS(200));
			}

			start_udp_receive_task(); 	// OK
			start_artNet_task();		// OK
			start_osc_recive_task(); 	// OK
			start_ftp_task(); 			// OK
			start_mdns_task();			// OK
			start_mqtt_task();			// OK
		}
	}
	else
		ESP_LOGI(TAG, "Network disabled.");

	if (errorString[0])
	{
		ESP_LOGE(TAG, "%s", errorString);
		mblog(E, errorString);
	}

	return result;
}

// Поднятие сети в фоне, чтобы не задерживать старт слотов на ожидание
// LAN/WIFI (до 20 с по LAN и до 100 с по WIFI при недоступном линке).
// Модули, которым сеть действительно нужна, сами ждут LAN_init_res.
void network_services_task(void *arg)
{
	startNetworkServices();
	vTaskDelete(NULL);
}
void makeStatusReport(bool spread)
{
	char topic [ 64 ];
	char str [ 256 ];

	snprintf(str, sizeof(str) - 1, "Heap %d, %s, %s, %s\n", 
			xPortGetFreeHeapSize(),
			networkGetStatusString(),
			artnetGetStatusString(),
			usbGetStatusString()
			);

	if (spread)
	{
		usbprint(str);

		if (me_state.UDP_init_res == ESP_OK)
		{
			udplink_send(0, str);
		}

		if (me_state.MQTT_init_res == ESP_OK)
		{
			snprintf(topic, sizeof(topic) - 1, "%s/status", me_config.deviceName);
			mqtt_pub(topic, str);
		}
	}
	
	mblog(I, str);
}

/* Причина последнего сброса - текстом. Нужна для расследования порчи FAT: если
   том бьётся в момент panic-brownout-watchdog посреди записи, это видно только
   отсюда, обычный лог до ребута ничего не успевает записать. */
static const char * resetReasonStr(esp_reset_reason_t r){
	switch(r){
		case ESP_RST_POWERON:   return "POWERON";
		case ESP_RST_EXT:       return "EXT";
		case ESP_RST_SW:        return "SW";
		case ESP_RST_PANIC:     return "PANIC";
		case ESP_RST_INT_WDT:   return "INT_WDT";
		case ESP_RST_TASK_WDT:  return "TASK_WDT";
		case ESP_RST_WDT:       return "WDT";
		case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
		case ESP_RST_BROWNOUT:  return "BROWNOUT";
		case ESP_RST_SDIO:      return "SDIO";
		default:                return "UNKNOWN";
	}
}

void setVolumeLabel()
{
	char label[11] = "           ";

	int sz = strlen(me_config.deviceName);

	if (sz)
	{
		if (sz > 11)
			sz = 11;

		memcpy(label, me_config.deviceName, sz);
	}
	else
		memcpy(label, "MODULEBOX", 9);

	char * on = label;

	for (int i = 0; i < 11; i++, on++)
	{
	    switch (*on)
	    {
		case '/':
		case '\\':
		case ':':
		case '*':
		case '?':
		case '\"':
		case '<':
		case '>':
		case '|':
		    *on = '_';
		    break;
		default:
		    break;
	    }
	}

	f_setlabel(label); 
}

uint64_t get_free_bytes_on_disk()
{
	FATFS* fsinfo;
	DWORD fre_clust;
	if(f_getfree("0:",&fre_clust,&fsinfo)!= 0) return 0;
    uint64_t size = ((uint64_t)(fsinfo->csize))*(fsinfo->n_fatent - 2)
#if _MAX_SS != 512
        *(fsinfo->ssize);
#else
        *512;
#endif

	return size;
}


// OOM-инструментовка- вызывается ядром при ЛЮБОМ провале heap_caps_malloc/calloc/realloc-
// caps показывает откуда просили (0x...0800 = MALLOC_CAP_INTERNAL, 0x...0400 = SPIRAM)-
// IRAM_ATTR + esp_rom_printf чтобы быть ISR/lock-safe- внутри НЕ зовём malloc-
static void IRAM_ATTR oom_failed_alloc_cb(size_t size, uint32_t caps, const char *function_name)
{
	esp_rom_printf("OOM: req=%u caps=0x%x fn=%s\n",
	               (unsigned)size, (unsigned)caps, function_name ? function_name : "?");
}

void app_main(void)
{
	heap_caps_register_failed_alloc_callback(oom_failed_alloc_cb);

	setLogLevel(4);
	me_state.free_i2c_num=0;
	ESP_LOGD(TAG, "Start up");
	ESP_LOGD(TAG, "free Heap size %d", xPortGetFreeHeapSize());

	// for (int i = 0; i < 10; i++)
	// {
	// 	ESP_LOGD(TAG, "Wait a little...");
	// 	vTaskDelay(pdMS_TO_TICKS(1000));
	// }

	// initLeds();
	board_init(); // USB hardware
	
	mblog_init();

	nvs_init();

	xTaskCreatePinnedToCore(executer_task, "executer_task",  1024 * 4,NULL ,configMAX_PRIORITIES - 6, NULL, 0);
	
	
	me_state.sd_init_res = ESP_FAIL;
	me_state.sd_init_res = spisd_init();
	if (me_state.sd_init_res != ESP_OK)	{
		ESP_LOGE(TAG, "sdcard_init FAIL");
		const char *base_path = "/sdcard";
		const esp_vfs_fat_mount_config_t mount_config = {
				/* Ровно +1 к прежним 3: лог держится открытым между записями
				   (см. mblog.c) и постоянно занимает один дескриптор. Каждый
				   лишний слот при PER_FILE_CACHE стоит до 4 КБ кучи. */
				.max_files = 4,
				.format_if_mount_failed = true,
				.allocation_unit_size = CONFIG_WL_SECTOR_SIZE
		};
		//esp_vfs_fat_spiflash_mount_rw_wl
		//esp_err_t err = esp_vfs_fat_spiflash_mount(base_path, "storage", &mount_config, &s_wl_handle);
		esp_err_t err = esp_vfs_fat_spiflash_mount_rw_wl(base_path, "storage", &mount_config, &s_wl_handle);
		
		if (err != ESP_OK) {
			ESP_LOGE(TAG, "Failed to mount FATFS (%s)", esp_err_to_name(err));
			return;
		}
	}

	// xTaskCreatePinnedToCore(usb_device_task, "usbd", USBD_STACK_SIZE, NULL, configMAX_PRIORITIES - 12, NULL,0);
	// //xTaskCreateStatic(usb_device_task, "usbd", USBD_STACK_SIZE, NULL, configMAX_PRIORITIES - 20, usb_device_stack, &usb_device_taskdef);
	

	// xTaskCreateStatic(cdc_task, "cdc", CDC_STACK_SZIE, NULL, configMAX_PRIORITIES - 2, cdc_stack, &cdc_taskdef);
	

	load_Default_Config();

//	scanFileSystem();
	sprintf(me_config.configFile, "/sdcard/%s", "config.ini");

	saveManifesto();

	initWorkPermissions();

	me_state.config_init_res = loadConfig();
	if (me_state.config_init_res != ESP_OK)	{
		char tmpString[40];
		sprintf(tmpString, "Load config FAIL in line: %d", me_state.config_init_res);
		mblog(E, tmpString);
	}

	setVolumeLabel();

	{
		esp_reset_reason_t rr = esp_reset_reason();
		/* PANIC-BROWNOUT-WDT - аварийный ребут, пишем как ошибку, чтобы попало в лог
		   при любом logLevel и сразу бросалось в глаза при grep. */
		mblog((rr == ESP_RST_POWERON || rr == ESP_RST_SW || rr == ESP_RST_EXT) ? I : E,
		      "Log session begin. Reset reason: %s (%d)", resetReasonStr(rr), (int)rr);
	}
	
	set_usb_debug();

	ESP_LOGD(TAG, "Free SPIRAM: %d bytes",heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

	/* Реестр Art-Net поднимается ДО слотов: слот-модули подписываются на
	   юниверсы в момент старта задачи. Сокет откроется позже, вместе с
	   остальными сетевыми сервисами. */
	init_artNet();

	me_state.slot_init_res = init_slots();

	// Запускаем USB задачу только после завершения инициализации слотов
	// чтобы избежать конкурентного доступа к SD карте (FATFS + USB MSC)
	{
		/* Полная цена USB: стек задачи usbd (USBD_STACK_SIZE) берётся из кучи
		   ЗДЕСЬ, а сам tud_init внутри задачи почти ничего не ест (TinyUSB
		   аллоцирует статически, буферы классов лежат в BSS). Задача cdc
		   считается лишь частично - её стек статический (cdc_stack в BSS),
		   из кучи идёт только TCB. */
		uint32_t usbHeapBefore = xPortGetFreeHeapSize();

		xTaskCreatePinnedToCore(usb_device_task, "usbd", USBD_STACK_SIZE, NULL, configMAX_PRIORITIES - 12, NULL, 0);
		xTaskCreateStatic(cdc_task, "cdc", CDC_STACK_SZIE, NULL, configMAX_PRIORITIES - 2, cdc_stack, &cdc_taskdef);

		ESP_LOGD(TAG, "USB tasks created. Heap usage: %lu (usbd stack %d) free heap:%u",
				(unsigned long)(usbHeapBefore - xPortGetFreeHeapSize()),
				USBD_STACK_SIZE, xPortGetFreeHeapSize());
	}

	//start_dwinUart_task(1);
	//debugTopicLists();
	
	start_scheduler_task();

	// Слоты без сети стартуют немедленно; сеть поднимается в фоне.
	setWorkPermission(EVERY_SLOT);

	xTaskCreatePinnedToCore(network_services_task, "net_up", 1024 * 8, NULL, configMAX_PRIORITIES - 10, NULL, 0);

	ESP_LOGI(TAG, "Ver %s. Load complite, start working. free Heap size %d", VERSION, xPortGetFreeHeapSize());
	//xTaskCreatePinnedToCore(heap_report, "heap_report",  1024 * 4,NULL ,configMAX_PRIORITIES - 16, NULL, 0);

	int freeHeapSize;
	int freeHeapSizeFLAG = 0;

	uint32_t periodicTicks = xTaskGetTickCount();
	uint32_t scheduleTicks = xTaskGetTickCount();
	uint32_t diagTicks     = xTaskGetTickCount();
	uint32_t taskListTicks = xTaskGetTickCount();

	while (1)
	{

		// if (xQueueReceive(exec_mailbox, &exec_message, (25 / portTICK_PERIOD_MS)) == pdPASS)
		// {
		// 	ESP_LOGD(TAG, "Exec mail incoming:%s", exec_message.str);
		// 	// char *event = exec_message.str + strlen(me_config.deviceName) + 1;
		// 	//execute(exec_message.str);
		// }
		// #define STATS_TICKS         pdMS_TO_TICKS(1000)
		
		// printf("\n\nGetting real time stats over %"PRIu32" ticks\n", STATS_TICKS);
        // esp_err_t ret = print_real_time_stats(STATS_TICKS);
		// if (ret == ESP_OK) {
        //     printf("Real time stats obtained\n");
        // } else {
        //     printf("Error getting real time stats: %s\n", esp_err_to_name(ret));
        // }
        // vTaskDelay(pdMS_TO_TICKS(1000));
		// char task_list[1024];
		// vTaskList(task_list);
		// ESP_LOGI(TAG, "Task list:\n%s", task_list);

		// UBaseType_t stack_remaining = uxTaskGetStackHighWaterMark(NULL);
        // ESP_LOGI(TAG, "Stack remaining: %u", stack_remaining);

		freeHeapSize = xPortGetFreeHeapSize();
		if (freeHeapSize < 4096)
		{
			if (!freeHeapSizeFLAG)
			{
				mblog(I, "Free heap size is LOW - %d bytes", freeHeapSize);
				freeHeapSizeFLAG = 1;
			}
		}
		else
			freeHeapSizeFLAG = 0;

		uint32_t now = xTaskGetTickCount();

		// every 15 minutes
		if (me_config.statusPeriod)
		{
			if ((now - periodicTicks) >= pdMS_TO_TICKS(me_config.statusPeriod * 1000)) 
			{
				makeStatusReport(me_config.statusAllChannels);

				periodicTicks = now;
			}
		}

		// every second
		if ((now - scheduleTicks) >= pdMS_TO_TICKS(1000))
		{
			scheduler_periodic_turn();

			scheduleTicks = now;
		}

		/* Диагностика отключена — раскомментировать при отладке зависаний.
		   reportSystemDiag() пишет JSON в /sdcard/log.txt раз в минуту,
		   logTaskList() — дамп задач каждые 15 минут. */
#if 0
		if ((now - diagTicks) >= pdMS_TO_TICKS(60 * 1000))
		{
			reportSystemDiag();
			diagTicks = now;
		}

		if ((now - taskListTicks) >= pdMS_TO_TICKS(15 * 60 * 1000))
		{
			logTaskList();
			taskListTicks = now;
		}
#else
		(void)diagTicks; (void)taskListTicks;
#endif

		vTaskDelay(pdMS_TO_TICKS(200));
	}
}

#define EVERYONE ((EventBits_t)(1 << 0))
#define THISONE  ((EventBits_t)(1 << (slot + 1)))

static StaticEventGroup_t uxWorkPermBuff;
static EventGroupHandle_t uxWorkPerm = 0;

void initWorkPermissions()
{
	uxWorkPerm = xEventGroupCreateStatic(&uxWorkPermBuff);
}
void setWorkPermission(int slot)
{
	if (slot == EVERY_SLOT)
	{
		ESP_LOGD(TAG, "Running all slots");
	}
	else	
		ESP_LOGD(TAG, "Running SLOT %d", slot);

	// EVERY_SLOT + 1 = 0
	xEventGroupSetBits(uxWorkPerm, 1 << (slot + 1));
}

/* Безопасная перезагрузка (объявлена в stateConfig.h). Порядок важен:
   1) закрыть лог - он держится открытым между записями, иначе его хвост и
      размер в каталоге не доедут до карты;
   2) размонтировать ФС - f_mount(NULL) сбрасывает окно FAT и записи каталога.

   sdcard_lock() здесь НЕ берём: размонтирование идёт через тот же diskio и
   захватило бы этот же нерекурсивный мьютекс - получили бы дедлок. Сериализацию
   с чужими операциями обеспечивает сам diskio.

   Оговорка: это защита от ПРОГРАММНОГО ребута. От реального обрыва питания она
   не спасает - там код просто не выполнится. */
void safeRestart(void)
{
	ESP_LOGI(TAG, "RESTART: closing file log");
	mblog_close();

	if (me_state.sd_init_res == ESP_OK)
	{
		ESP_LOGI(TAG, "RESTART: unmounting SD");
		spisd_umount_fs();
	}
	else if (s_wl_handle != WL_INVALID_HANDLE)
	{
		/* SD не поднялась - /sdcard обслуживает внутренний раздел storage */
		ESP_LOGI(TAG, "RESTART: unmounting internal storage");
		esp_vfs_fat_spiflash_unmount_rw_wl("/sdcard", s_wl_handle);
	}

	ESP_LOGI(TAG, "RESTART: calling esp_restart");
	esp_restart();
}

void waitForWorkPermit_(int slot, const char * moduleName)
{
	EventBits_t bits;

	do 
	{
		bits = xEventGroupWaitBits(
			uxWorkPerm,
			EVERYONE | THISONE,
			pdFALSE,              	// Очистить ожидаемые биты при выходе
			pdFALSE,             	// Любой из указанных битов
			portMAX_DELAY);

	} while (!((bits & EVERYONE) || (bits & THISONE)));

	ESP_LOGD(TAG, "slot %d [%s] started working", slot, moduleName);
}
int workIsPermitted_(int slot, const char * moduleName)
{
	EventBits_t bits;

	bits = xEventGroupGetBits(uxWorkPerm);

	if (!((bits & EVERYONE) || (bits & THISONE)))
	{
		waitForWorkPermit_(slot, moduleName);
	}

	return 1;
}
#undef EVERYONE
#undef THISONE

uint32_t xQueueReceiveLast(QueueHandle_t xQueue, void *pvBuffer, TickType_t xTicksToWait)
{
	uint32_t result = pdFAIL;

	if (xQueueReceive(xQueue, pvBuffer, 0) == pdPASS)
	{
		// Очередь не пустая - выбираем всё до последнего без таймаута
		
		result = pdPASS;

		while (xQueueReceive(xQueue, pvBuffer, 0) == pdPASS)
		{
			// Nothing
		}
	}
	else
	{
		// Очередь пустая - ждём положенный таймаут
	
		result = xQueueReceive(xQueue, pvBuffer, xTicksToWait);
	}

	return result;
}

/* ---------------- Обновление прошивки через загрузчик bootldsd ----------------
   Цепочка: FTP кладёт UPDATE.FW на карту -> moveUpdateToTheInternalStorage() переносит
   его в /int (раздел storage во flash) -> requestFirmwareLoader() ставит RTC-подсказку ->
   safeRestart() -> bootloader видит подсказку и запускает bootldsd (0x10000) -> тот
   пишет образ в program и перезапускается в него. Карта загрузчику не нужна.
   Формат подсказки и bootloader: bootloader_components/main/. */

void requestFirmwareLoader(void)
{
	esp_reset_reason_set_hint((esp_reset_reason_t)BOOTLDSD_RESET_HINT);
	ESP_LOGI(TAG, "MOVE UPDATE: bootldsd requested on next restart");
}

int moveUpdateToTheInternalStorage(void)
{
	int 			result 		= -1;
	const char * 	inFname 	= "/sdcard/UPDATE.FW";
	const char * 	outFname 	= "/int/UPDATE.FW";
	FILE * 			fin;
	FILE * 			fout;
	size_t copied = 0;
	const size_t progress_interval = 256 * 1024;
	size_t next_progress = progress_interval;
	/* Крупными кусками: FATFS на IDF 5.5.4 портит большие файлы при потоке мелких
	   write() (см. manifest.c), да и 2 МБ по 64 байта копировались бы минуту. */
	const size_t	chunk		= 32 * 1024;
	unsigned char *	buff;
	
	if (ESP_OK != me_state.sd_init_res)
	{
		ESP_LOGI(TAG, "MOVE UPDATE: SD is not currently mounted, no moving needed");
		return result;
	}

	if ((fin = fopen(inFname, "rb")) == NULL)
	{
		ESP_LOGI(TAG, "MOVE UPDATE: cannot open %s (errno=%d)", inFname, errno);
		spisd_umount_fs();
		return result;
	}

	ESP_LOGI(TAG, "MOVE UPDATE: opened %s, allocating %zu-byte copy buffer", inFname, chunk);

	if ((buff = heap_caps_malloc(chunk, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) == NULL &&
	    (buff = malloc(chunk)) == NULL)
	{
		ESP_LOGE(TAG, "MOVE UPDATE: no memory for copy buffer");
		fclose(fin);
		spisd_umount_fs();
		return result;
	}

	const char *base_path = "/int";
	const esp_vfs_fat_mount_config_t mount_config = {
			.max_files = 3,
			.format_if_mount_failed = true,
			.allocation_unit_size = CONFIG_WL_SECTOR_SIZE
	};
	ESP_LOGI(TAG, "MOVE UPDATE: buffer ready, mounting storage on %s", base_path);
	esp_err_t err = esp_vfs_fat_spiflash_mount_rw_wl(base_path, "storage", &mount_config, &s_wl_handle);
	
	if (ESP_OK == err) 
	{
		ESP_LOGI(TAG, "MOVE UPDATE: mounted %s, checking space", base_path);
		uint64_t total_bytes, free_bytes;
		esp_err_t info_err = esp_vfs_fat_info(base_path, &total_bytes, &free_bytes);
		if (info_err == ESP_OK)
			ESP_LOGI(TAG, "MOVE UPDATE: %s free=%" PRIu64 " total=%" PRIu64 " bytes", base_path, free_bytes, total_bytes);
		else
			ESP_LOGW(TAG, "MOVE UPDATE: cannot get %s space: %s", base_path, esp_err_to_name(info_err));

		ESP_LOGI(TAG, "MOVE UPDATE: opening %s for writing", outFname);
		if ((fout = fopen(outFname, "w+b")) != NULL)
		{
			result = 0;
			ESP_LOGI(TAG, "MOVE UPDATE: target open, reading first SD block");
			while (1)
			{
				size_t rd = fread(buff, 1, chunk, fin);
				if (ferror(fin))
				{
					ESP_LOGE(TAG, "MOVE UPDATE: SD read failed at %zu bytes (errno=%d)", copied, errno);
					result = -1;
					break;
				}
				if (rd == 0) break;
				if (copied == 0)
					ESP_LOGI(TAG, "MOVE UPDATE: first read returned %zu bytes, writing to %s", rd, outFname);
				size_t wr = fwrite(buff, 1, rd, fout);
				if (wr != rd)
				{
					ESP_LOGE(TAG, "MOVE UPDATE: write failed at %zu bytes (%zu of %zu, errno=%d)", copied, wr, rd, errno);
					result = -1;
					break;
				}
				if (copied == 0)
					ESP_LOGI(TAG, "MOVE UPDATE: first write returned %zu bytes", wr);
				copied += wr;
				if (copied >= next_progress)
				{
					ESP_LOGI(TAG, "MOVE UPDATE: copied %zu bytes", copied);
					next_progress += progress_interval;
				}
			}

			ESP_LOGI(TAG, "MOVE UPDATE: closing %s after %zu bytes", outFname, copied);
			if (fclose(fout) != 0)
			{
				ESP_LOGE(TAG, "MOVE UPDATE: target close failed (errno=%d)", errno);
				result = -1;
			}

			if (!result)
			{
				ESP_LOGI(TAG, "MOVE UPDATE: target closed, %zu bytes copied", copied);
			}
			else
			{
				ESP_LOGE(TAG, "MOVE UPDATE: failed moved '%s' to '%s'", inFname, outFname);

				remove(outFname);
			}
		}
		else
		{
			ESP_LOGE(TAG, "MOVE UPDATE: cannot create %s (errno=%d)", outFname, errno);
		}

		ESP_LOGI(TAG, "MOVE UPDATE: unmounting %s", base_path);
		err = esp_vfs_fat_spiflash_unmount_rw_wl(base_path, s_wl_handle);
		ESP_LOGI(TAG, "MOVE UPDATE: unmount %s returned %s", base_path, esp_err_to_name(err));
		s_wl_handle = WL_INVALID_HANDLE;
	}
	else
	{
		ESP_LOGE(TAG, "MOVE UPDATE: failed to mount internal storage FATFS: %s", esp_err_to_name(err));
	}

	ESP_LOGI(TAG, "MOVE UPDATE: closing %s", inFname);
	fclose(fin);
	free(buff);

	if (!result)
	{
		ESP_LOGI(TAG, "MOVE UPDATE: removing %s", inFname);
		if (remove(inFname) != 0)
			ESP_LOGW(TAG, "MOVE UPDATE: cannot remove %s (errno=%d)", inFname, errno);
		requestFirmwareLoader();
	}

	ESP_LOGI(TAG, "MOVE UPDATE: unmounting SD");
	spisd_umount_fs();
	ESP_LOGI(TAG, "MOVE UPDATE: SD unmount returned, copy result=%d", result);

	return result;
}

// USB Device Driver task
// This top level thread process all usb events and invoke callbacks
