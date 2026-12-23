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

#ifndef _SKIN_STORE_H
#define _SKIN_STORE_H

void skin_store_init(void);
const uint8_t* skin_store_get(uint16_t index, uint32_t* length);

#endif
