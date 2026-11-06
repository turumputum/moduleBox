// Host tests include the production player, replacing only platform services
#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t TickType_t;
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define portMAX_DELAY (-1)
#define configMAX_PRIORITIES 25
#define MAX_STRING_LENGTH 256
#define RPTT_int 1
#define RPTT_string 2
typedef struct { char str[MAX_STRING_LENGTH]; } command_message_t;
typedef struct { char *deviceName; } configuration;
typedef struct {
    char *action_topic_list[10], *trigger_topic_list[10];
    void *command_queue[10];
} stateStruct;
#include "stdcommand.h"

configuration me_config = {"test"};
stateStruct me_state;
static TickType_t now;
static int actionCount, eventIndex, eventCount, errorCount, yieldCount;
static char actions[64][MAX_STRING_LENGTH];
static const char *script;
static int loopOption, endOption;
static const char manifesto[] = "";
typedef struct {
    int afterActions;
    TickType_t tick;
    int command;
    const char *filename;
    int value;
} TestEvent;
static TestEvent events[8];

// Retain argument evaluation so production log variables are checked by compiler
static void test_log(const char *tag, const char *format, ...) { (void)tag; (void)format; }
#define ESP_LOGD test_log
#define ESP_LOGW test_log
static TickType_t xTaskGetTickCount(void) { return now; }
static void vTaskDelay(TickType_t ticks) {
    assert(++yieldCount < 1000);
    now += ticks;
}
static uint32_t xPortGetFreeHeapSize(void) { return 10000; }
static void *xQueueCreate(int count, size_t size) { return NULL; }
static void xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, int stack,
                                   void *arg, int priority, void *handle, int core) {}
static void waitForWorkPermit(int slot) {}
static void stdreport_enable(int slot, int active) {}
static int stdreport_register(int type, int slot, const char *unit, const char *topic) { return 1; }
static void stdreport_s(int report, char *name) { ++errorCount; }
static int get_option_flag_val(int slot, const char *name) {
    if(!strcmp(name, "loopMode")) return loopOption;
    if(!strcmp(name, "executeToEnd")) return endOption;
    return 0;
}
static void execute(char *action) {
    assert(actionCount < 64);
    strcpy(actions[actionCount++], action);
}
static FILE *test_fopen(const char *path, const char *mode) {
    assert(!strcmp(path, "/sdcard/test.txt"));
    if(!script) return NULL;
    FILE *file = tmpfile();
    assert(file);
    fputs(script, file);
    rewind(file);
    return file;
}
#define fopen test_fopen
#include "../components/virtualSlots/listOfActions.c"
#undef fopen

void stdcommand_init(PSTDCOMMANDS cmds, int slot) { cmds->slot_num = slot; }
int _stdcommand_register(PSTDCOMMANDS cmds, int id, const char *name, int count, ...) {
    assert(cmds->count < STDCOMMAN_MAX_KEYWORDS);
    cmds->keywords[cmds->count].id = id;
    cmds->keywords[cmds->count++].keyword = name;
    return id;
}
int stdcommand_receive(PSTDCOMMANDS cmds, PSTDCOMMAND_PARAMS params, int timeout) {
    assert(timeout >= 0); // Tests exercise the player, not the infinite task
    if(eventIndex < eventCount && events[eventIndex].afterActions <= actionCount){
        TestEvent *event = &events[eventIndex];
        if(event->tick <= now + (TickType_t)timeout){
            if(event->tick > now) now = event->tick;
            params->count = 1;
            params->p[0].p = event->filename;
            params->p[0].i = event->value;
            ++eventIndex;
            return event->command;
        }
    }
    now += (TickType_t)timeout;
    return -1;
}

static LOA_CONFIG setup(const char *text, int loop, int toEnd) {
    LOA_CONFIG c = {0};
    script = text;
    now = 0;
    actionCount = eventIndex = eventCount = errorCount = yieldCount = 0;
    c.active_state = 1;
    c.loopMode = loop;
    c.executeToEnd = toEnd;
    return c;
}
static void event(int afterActions, TickType_t tick, int command, const char *name) {
    assert(eventCount < 8);
    events[eventCount++] = (TestEvent){afterActions, tick, command, name, 0};
}
static void play(LOA_CONFIG *c) {
    STDCOMMAND_PARAMS params = {0};
    loa_play_file(c, "test.txt", &params, 0);
}

int main(void) {
    LOA_CONFIG c;
    const char *two = "relay_1/action/setVal:1\nrelay_1/action/setVal:0\n";
    const char *delayed = "first\ndelay_ms:100\nlast\n";

    c = setup(two, 0, 0);
    play(&c);
    assert(actionCount == 2 && !strcmp(actions[0], "test/relay_1/action/setVal:1"));

    for(int loop = 0; loop <= 1; ++loop){
        for(int toEnd = 0; toEnd <= 1; ++toEnd){
            c = setup(two, loop, toEnd);
            int stopAfter = loop ? 3 : 1;
            event(stopAfter, 0, LOACMD_stop, NULL);
            play(&c);
            assert(actionCount == stopAfter + toEnd);
            assert(c.active_state && !c.playing && !c.stopRequested && eventIndex == 1);
        }
    }

    for(int toEnd = 0; toEnd <= 1; ++toEnd){
        c = setup(delayed, 1, toEnd);
        event(1, 25, LOACMD_stop, NULL);
        play(&c);
        assert(actionCount == 1 + toEnd);
        assert(now == (toEnd ? 100u : 25u));
    }

    // Receiving execute during a delay must preserve the original deadline
    c = setup(delayed, 1, 1);
    event(1, 20, LOACMD_execute, "next.txt");
    event(1, 30, LOACMD_stop, NULL);
    event(1, 40, LOACMD_execute, "ignored.txt");
    play(&c);
    assert(now == 100 && actionCount == 2 && c.pendingCount == 0 && eventIndex == 3);
    char name[LOA_FILENAME_MAX];
    assert(!loa_pending_pop(&c, name));

    // An immediate stop also clears waiting files and returns to idle
    c = setup(delayed, 1, 0);
    event(1, 20, LOACMD_execute, "next.txt");
    event(1, 30, LOACMD_stop, NULL);
    play(&c);
    assert(now == 30 && actionCount == 1 && c.pendingCount == 0 && !c.playing);

    // Disable takes priority over executeToEnd and clears pending work
    c = setup(delayed, 1, 1);
    assert(loa_pending_push(&c, "next.txt"));
    event(1, 25, STDCMD_ENABLE, NULL);
    play(&c);
    assert(now == 25 && actionCount == 1 && !c.active_state && !c.pendingCount);

    // Empty/comment-only loops remain responsive and yield CPU time
    const char *empty[] = {"", "\n# comment\n; comment\n"};
    for(int i = 0; i < 2; ++i){
        for(int toEnd = 0; toEnd <= 1; ++toEnd){
            c = setup(empty[i], 1, toEnd);
            event(0, 3, LOACMD_stop, NULL);
            play(&c);
            assert(now == 3 && actionCount == 0 && yieldCount == 3);
        }
    }

    // Graceful stop between passes must not start another pass
    c = setup(two, 1, 1);
    event(2, 1, LOACMD_stop, NULL);
    play(&c);
    assert(actionCount == 2 && now == 1);

    // Stop while idle does not poison the next execute
    c = setup(two, 0, 0);
    STDCOMMAND_PARAMS params = {0};
    loa_handle_command(&c, LOACMD_stop, &params, 0);
    play(&c);
    assert(actionCount == 2 && !c.stopRequested);

    // Each new file starts with a fresh stop state, including loop mode
    c = setup(two, 1, 1);
    event(1, 0, LOACMD_stop, NULL);
    play(&c);
    event(5, 0, LOACMD_stop, NULL);
    play(&c);
    assert(actionCount == 6);

    // Tick counter rollover must not extend or shorten a delay
    c = setup(delayed, 0, 0);
    now = UINT32_MAX - 50;
    play(&c);
    assert(actionCount == 2 && now == 49);

    c = setup(NULL, 1, 0);
    play(&c);
    assert(errorCount == 1 && !actionCount);

    // Configuration exposes both flags and the stop command
    loopOption = endOption = 1;
    c = setup(two, 0, 0);
    configure_listOfActions(&c, 0);
    assert(c.loopMode && c.executeToEnd);
    int foundStop = 0;
    for(int i = 0; i < c.cmds.count; ++i){
        if(!strcmp(c.cmds.keywords[i].keyword, "action/stop")) foundStop = 1;
    }
    assert(foundStop);
    free(me_state.action_topic_list[0]);
    free(me_state.trigger_topic_list[0]);
    loopOption = endOption = 0;
    memset(&c, 0, sizeof(c));
    configure_listOfActions(&c, 0);
    assert(!c.loopMode && !c.executeToEnd);
    free(me_state.action_topic_list[0]);
    free(me_state.trigger_topic_list[0]);
    puts("listOfActions: all playback tests passed");
    return 0;
}
