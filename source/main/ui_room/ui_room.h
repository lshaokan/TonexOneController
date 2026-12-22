/*
 "Room" look for the 800x480 displays.

 Amps in rooms with moving light, plus effect pages where every control moves in
 steps using large arrow buttons, instead of free-running sliders.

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

#ifndef _UI_ROOM_H
#define _UI_ROOM_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include "lvgl.h"

enum RoomPages
{
    ROOM_PAGE_GATE,
    ROOM_PAGE_COMP,
    ROOM_PAGE_AMP,
    ROOM_PAGE_EQ,
    ROOM_PAGE_MOD,
    ROOM_PAGE_DELAY,
    ROOM_PAGE_REVERB,
    ROOM_PAGE_GLOBAL,
    ROOM_PAGE_LAST
};

// All of these must be called with the LVGL lock held (i.e. from the display task)

// restyle the main screen and create the effect pages. Call once, after ui_init()
void ui_room_init(void);

// copy the current Tonex parameter values to the screen
void ui_room_refresh(void);

// show the effect pages, on the page last used
void ui_room_show_pages(void);

// show the effect pages, on a specific page
void ui_room_open_page(uint8_t page);

// set the preset name. Text is "<number>: <name>"
void ui_room_set_preset_text(const char* text);

// set the skin of the current preset, one of the SKIN values in control.h
void ui_room_set_skin(uint16_t index);

// enter or leave the edit mode for the amp picture and description
void ui_room_set_edit_mode(uint8_t enable);

#ifdef __cplusplus
} /*extern "C"*/
#endif

#endif
