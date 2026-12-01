/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
 * KIND, either express or implied.
 *
 ****************************************************************************/
#ifndef _MTKFM_H_
#define _MTKFM_H_

/* MediaTek FM receiver (e.g. MT6627), driven through /dev/fm */
void mtkfm_init(void);
int mtkfm_set(int setting, int value);
int mtkfm_get(int setting);

#ifndef CONFIG_TUNER_MULTI
#define tuner_set mtkfm_set
#define tuner_get mtkfm_get
#endif

#endif /* _MTKFM_H_ */
