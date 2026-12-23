/*
 Access to the pictures in the skins partition.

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
#include <string.h>
#include "esp_log.h"
#include "esp_err.h"
#include "esp_partition.h"
#include "control.h"
#include "skin_store.h"

static const char *TAG = "app_skin_store";

#define SKIN_PARTITION_TYPE     0x40
#define SKIN_PARTITION_NAME     "skins"
#define MAX_ENTRIES             100

typedef struct
{
    uint32_t offset;
    uint32_t length;
} SkinEntry;

static const uint8_t* store = NULL;
static uint32_t store_size = 0;

/****************************************************************************
* NAME:        
* DESCRIPTION: Map the whole partition into memory
* PARAMETERS:  
* RETURN:      
* NOTES:       Done once and kept. Mapping pictures one by one stops both cores
*              for a moment, and one task could unmap a page another task still reads
*****************************************************************************/
void skin_store_init(void)
{
    const esp_partition_t* partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, SKIN_PARTITION_TYPE, SKIN_PARTITION_NAME);
    esp_partition_mmap_handle_t handle;
    const void* map;

    if (partition == NULL)
    {
        ESP_LOGE(TAG, "Could not find partition");
        return;
    }

    esp_err_t err = esp_partition_mmap(partition, 0, partition->size, ESP_PARTITION_MMAP_DATA, &map, &handle);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to map partition: %s", esp_err_to_name(err));
        return;
    }

    store = (const uint8_t*)map;
    store_size = partition->size;
}

/****************************************************************************
* NAME:        
* DESCRIPTION: Find a picture
* PARAMETERS:  
* RETURN:      NULL if there is none
* NOTES:       The memory stays valid
*****************************************************************************/
const uint8_t* skin_store_get(uint16_t index, uint32_t* length)
{
    SkinEntry entry;

    if ((store == NULL) || (index >= MAX_ENTRIES))
    {
        return NULL;
    }

    memcpy(&entry, store + (index * sizeof(entry)), sizeof(entry));

    // the partition may be empty, or hold an older set of pictures
    if ((entry.length <= sizeof(uint32_t)) || (entry.offset > store_size) || (entry.length > (store_size - entry.offset)))
    {
        ESP_LOGW(TAG, "No picture %d", (int)index);
        return NULL;
    }

    *length = entry.length;
    return store + entry.offset;
}
