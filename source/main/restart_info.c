/*
 Remembers why the controller restarted, to show it on the screen.

 Licensed under the Apache License, Version 2.0 (the "License");
 you may not use this file except in compliance with the License.
 You may obtain a copy of the License at

        http://www.apache.org/licenses/LICENSE-2.0

 Unless required by applicable law or agreed to in writing, software
 distributed under the License is distributed on an "AS IS" BASIS,
 WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 See the License for the specific language governing permissions and
 limitations under the License.
*/

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "restart_info.h"

#if CONFIG_IDF_TARGET_ARCH_XTENSA
#include "esp_debug_helpers.h"
#include "esp_private/panic_internal.h"
#include "esp_private/cache_utils.h"
#include "xtensa_context.h"
#include "esp_cpu_utils.h"
#endif

static const char *TAG = "app_restart";

#define FAULT_MAGIC         0x46A17C0D
#define PEDAL_LOST_MAGIC    0x9EDA1057
#define FAULT_DEPTH         7

typedef struct
{
    uint32_t magic;
    uint32_t pc[FAULT_DEPTH];
    char task[configMAX_TASK_NAME_LEN];
} RestartNote;

// kept through a restart, but not when the power goes off
static RTC_NOINIT_ATTR RestartNote note;

static char text[200] = {0};

#if CONFIG_IDF_TARGET_ARCH_XTENSA
void __real_esp_panic_handler(panic_info_t* info);

/****************************************************************************
* NAME:        
* DESCRIPTION: Save where the fault happened, then carry on as normal
* PARAMETERS:  
* RETURN:      
* NOTES:       Everything used here must work with the flash cache off
*****************************************************************************/
void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t* info)
{
    const XtExcFrame* frame = (const XtExcFrame*)info->frame;

    // a second fault while handling the first must not replace it
    if ((frame != NULL) && (note.magic != FAULT_MAGIC))
    {
        esp_backtrace_frame_t step = {.pc = frame->pc, .sp = frame->a1, .next_pc = frame->a0, .exc_frame = frame};
        uint8_t more = 1;

        for (uint32_t i = 0; i < FAULT_DEPTH; i++)
        {
            note.pc[i] = more ? esp_cpu_process_stack_pc(step.pc) : 0;
            more = more && (step.next_pc != 0) && esp_backtrace_get_next_frame(&step);
        }

        for (uint32_t i = 0; i < sizeof(note.task); i++)
        {
            note.task[i] = 0;
        }
        note.magic = FAULT_MAGIC;

        if (spi_flash_cache_enabled())
        {
            TaskHandle_t task = xTaskGetCurrentTaskHandleForCore(info->core);
            const char* name = (task != NULL) ? pcTaskGetName(task) : "";

            for (uint32_t i = 0; (i < (sizeof(note.task) - 1)) && (name[i] != 0); i++)
            {
                note.task[i] = name[i];
            }
        }
    }

    __real_esp_panic_handler(info);
}
#endif

/****************************************************************************
* NAME:        
* DESCRIPTION: Call before a restart because the pedal went away
* PARAMETERS:  
* RETURN:      
* NOTES:       
*****************************************************************************/
void restart_info_pedal_lost(void)
{
    note.magic = PEDAL_LOST_MAGIC;
}

/****************************************************************************
* NAME:        
* DESCRIPTION: Work out why the controller started. Call once, at start up
* PARAMETERS:  
* RETURN:      
* NOTES:       
*****************************************************************************/
void restart_info_init(void)
{
    const char* cause = NULL;
    uint8_t has_fault = 0;

    switch (esp_reset_reason())
    {
        case ESP_RST_PANIC:
        {
            cause = "software fault";
            has_fault = 1;
        } break;

        case ESP_RST_INT_WDT:       // fallthrough
        case ESP_RST_TASK_WDT:      // fallthrough
        case ESP_RST_WDT:
        {
            cause = "it got stuck";
            has_fault = 1;
        } break;

        case ESP_RST_BROWNOUT:
        {
            cause = "the power dropped";
        } break;

        case ESP_RST_SW:
        {
            // also used after saving settings, which is not worth a message
            cause = (note.magic == PEDAL_LOST_MAGIC) ? "lost the pedal" : NULL;
        } break;

        default:
        {
            // power on, or restarted by a computer
        } break;
    }

    if (cause != NULL)
    {
        int length = snprintf(text, sizeof(text), "Restarted: %s", cause);

        if (has_fault && (note.magic == FAULT_MAGIC))
        {
            note.task[sizeof(note.task) - 1] = 0;
            length += snprintf(text + length, sizeof(text) - length, "\n%s", note.task);

            for (uint32_t i = 0; (i < FAULT_DEPTH) && (note.pc[i] != 0); i++)
            {
                length += snprintf(text + length, sizeof(text) - length, " %lX", (unsigned long)note.pc[i]);
            }
        }
        ESP_LOGW(TAG, "%s", text);
    }

    note.magic = 0;
}

/****************************************************************************
* NAME:        
* DESCRIPTION: Get the message to show
* PARAMETERS:  
* RETURN:      NULL if this was a normal start
* NOTES:       
*****************************************************************************/
const char* restart_info_get_text(void)
{
    return (text[0] != 0) ? text : NULL;
}
