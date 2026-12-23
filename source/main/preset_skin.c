/*
 Chooses an amp skin from the name of a preset.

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

#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include "sdkconfig.h"
#include "esp_err.h"
#include "control.h"
#include "preset_skin.h"

#if CONFIG_TONEX_CONTROLLER_ROOM_UI
typedef struct
{
    const char* word;       // lower case, without spaces or dashes
    uint8_t skin;
} tSkinWord;

static const tSkinWord skin_words[] =
{
    {"revvd40",     AMP_SKIN_REVVD40},
    {"d40",         AMP_SKIN_REVVD40},
    {"revvd25",     AMP_SKIN_REVVD25SILVER},
    {"d25",         AMP_SKIN_REVVD25SILVER},
    {"chimera",     AMP_SKIN_BENSONCHIMERA},
    {"benson",      AMP_SKIN_BENSONCHIMERA},
    {"matchless",   AMP_SKIN_MATCHLESSHC30},
    {"hc30",        AMP_SKIN_MATCHLESSHC30},
};

/****************************************************************************
* NAME:        
* DESCRIPTION: Check if a name has a word, in any case. "HC-30" and "HC 30" match "hc30"
* PARAMETERS:  
* RETURN:      1 if found
* NOTES:       Must be at the start of a word, and "d25" must not match "D250"
*****************************************************************************/
static uint8_t has_word(const char* name, const char* word)
{
    for (const char* start = name; *start != 0; start++)
    {
        if ((start != name) && isalnum((unsigned char)start[-1]))
        {
            continue;
        }

        const char* n = start;
        const char* w = word;

        while (*w != 0)
        {
            if ((w != word) && ((*n == ' ') || (*n == '-') || (*n == '_')))
            {
                n++;
            }
            else if (tolower((unsigned char)*n) == *w)
            {
                n++;
                w++;
            }
            else
            {
                break;
            }
        }

        if ((*w == 0) && !isdigit((unsigned char)*n))
        {
            return 1;
        }
    }

    return 0;
}
#endif

uint8_t preset_skin_get(uint8_t saved, const char* name)
{
    if (saved == SKIN_SAVED_FIRST)
    {
        return 0;
    }

#if CONFIG_TONEX_CONTROLLER_ROOM_UI
    if (saved == SKIN_SAVED_AUTO)
    {
        for (size_t i = 0; i < (sizeof(skin_words) / sizeof(skin_words[0])); i++)
        {
            if (has_word(name, skin_words[i].word))
            {
                if ((skin_words[i].skin == AMP_SKIN_REVVD25SILVER) && has_word(name, "black"))
                {
                    return AMP_SKIN_REVVD25BLACK;
                }
                return skin_words[i].skin;
            }
        }
    }
#endif

    return saved;
}

uint8_t preset_skin_to_saved(uint8_t skin)
{
    return (skin == 0) ? SKIN_SAVED_FIRST : skin;
}
