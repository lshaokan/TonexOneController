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

#ifndef _PRESET_SKIN_H
#define _PRESET_SKIN_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

// saved skin value of a preset whose skin was never chosen
#define SKIN_SAVED_AUTO         0

// saved skin value when the first skin (0) was chosen by the user
#define SKIN_SAVED_FIRST        0xFF

// returns the skin to show, for the value saved with the preset and the preset name
uint8_t preset_skin_get(uint8_t saved, const char* name);

// returns the value to save, for a skin chosen by the user
uint8_t preset_skin_to_saved(uint8_t skin);

#ifdef __cplusplus
} /*extern "C"*/
#endif

#endif
