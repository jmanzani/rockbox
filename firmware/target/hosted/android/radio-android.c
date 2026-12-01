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

/* Tuner driver for the MediaTek FM receiver of Android devices.
 *
 * The chip is controlled with ioctls on /dev/fm; the numbers and the layout
 * of the parameters are those the vendor library (libfmmt6627.so) uses. The
 * audio does not go through Rockbox: RockboxFM.java asks the media server to
 * route it. Opening /dev/fm needs the system user or the media group.
 */
#include <errno.h>
#include <fcntl.h>
#include <jni.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "config.h"
#include "kernel.h"
#include "logf.h"
#include "tuner.h"

#define FM_DEVICE          "/dev/fm"

#define FM_IOCTL_POWERUP   0xC004F500u
#define FM_IOCTL_POWERDOWN 0xC004F501u
#define FM_IOCTL_TUNE      0xC004F502u
#define FM_IOCTL_MUTE      0xC004F506u
#define FM_IOCTL_GETRSSI   0xC004F507u

#define FM_BAND_WIDE       3 /* 76-108 MHz, the one the vendor library uses */
#define FM_SPACE_100KHZ    1
#define FM_RX              0

/* Signal levels measured with the headphones as antenna: the noise is around
 * -85..-75 and the stations that can be heard are above -60 */
#define RSSI_STATION       (-68)
#define RSSI_MIN           (-100)
#define RSSI_MAX           (-10)

/* time the chip needs before the signal level is meaningful */
#define SETTLE_TICKS       (HZ/20)

struct fm_tune_parm
{
    uint8_t err;
    uint8_t band;
    uint8_t space;
    uint8_t hilo;
    uint16_t freq; /* in units of 100 kHz */
};

extern JNIEnv *env_ptr;

static jclass    fm_class;
static jmethodID fm_start_method;
static jmethodID fm_stop_method;

static int fm_fd = -1;
static int current_freq = 87500000;
static bool muted = true;
static bool audio_on = false;

static void audio_route(bool enable)
{
    if (enable == audio_on || !fm_class)
        return;

    (*env_ptr)->CallStaticVoidMethod(env_ptr, fm_class,
                    enable ? fm_start_method : fm_stop_method);
    audio_on = enable;
}

static void set_chip_mute(bool mute)
{
    int value = mute;
    muted = mute;
    if (fm_fd >= 0 && ioctl(fm_fd, FM_IOCTL_MUTE, &value) < 0)
        logf("fm: mute failed (%d)", errno);
}

static void fill_parm(struct fm_tune_parm *parm, int freq)
{
    memset(parm, 0, sizeof(*parm));
    parm->band = FM_BAND_WIDE;
    parm->space = FM_SPACE_100KHZ;
    parm->freq = freq / 100000;
}

static bool tune(int freq)
{
    struct fm_tune_parm parm;

    if (fm_fd < 0)
        return false;

    fill_parm(&parm, freq);
    if (ioctl(fm_fd, FM_IOCTL_TUNE, &parm) < 0)
    {
        logf("fm: tune %d failed (%d)", freq, errno);
        return false;
    }
    current_freq = freq;
    return true;
}

static int read_rssi(void)
{
    int rssi = RSSI_MIN;

    if (fm_fd < 0 || ioctl(fm_fd, FM_IOCTL_GETRSSI, &rssi) < 0)
        return RSSI_MIN;

    return rssi;
}

static int rssi_at(int freq)
{
    if (!tune(freq))
        return RSSI_MIN;

    sleep(SETTLE_TICKS);
    return read_rssi();
}

/* A strong station is also received on the next channels: only the channel
 * with the best signal counts. Leaves the tuner on the requested frequency */
static bool scan_frequency(int freq)
{
    int rssi = rssi_at(freq);
    bool found;

    if (rssi < RSSI_STATION)
        return false;

    found = rssi_at(freq - 100000) <= rssi && rssi_at(freq + 100000) < rssi;
    tune(freq);
    return found;
}

static void power_up(void)
{
    struct fm_tune_parm parm;

    if (fm_fd >= 0)
        return;

    fm_fd = open(FM_DEVICE, O_RDWR);
    if (fm_fd < 0)
    {
        logf("fm: cannot open " FM_DEVICE " (%d)", errno);
        return;
    }

    fill_parm(&parm, current_freq);
    if (ioctl(fm_fd, FM_IOCTL_POWERUP, &parm) < 0)
    {
        logf("fm: power up failed (%d)", errno);
        close(fm_fd);
        fm_fd = -1;
        return;
    }
    set_chip_mute(true);
}

static void power_down(void)
{
    int type = FM_RX;

    if (fm_fd < 0)
        return;

    audio_route(false);
    set_chip_mute(true);
    if (ioctl(fm_fd, FM_IOCTL_POWERDOWN, &type) < 0)
        logf("fm: power down failed (%d)", errno);
    close(fm_fd);
    fm_fd = -1;
}

void mtkfm_init(void)
{
    JNIEnv e = *env_ptr;
    jclass class = e->FindClass(env_ptr, "org/rockbox/RockboxFM");

    fm_class = e->NewGlobalRef(env_ptr, class);
    fm_start_method = e->GetStaticMethodID(env_ptr, class, "start", "()V");
    fm_stop_method = e->GetStaticMethodID(env_ptr, class, "stop", "()V");
    e->DeleteLocalRef(env_ptr, class);
}

int mtkfm_set(int setting, int value)
{
    switch (setting)
    {
        case RADIO_SLEEP:
            if (value)
                power_down();
            else
                power_up();
            break;

        case RADIO_FREQUENCY:
            current_freq = value;
            tune(value);
            break;

        case RADIO_SCAN_FREQUENCY:
            return scan_frequency(value);

        case RADIO_MUTE:
            set_chip_mute(value);
            /* the route stays up while muted, it is closed on power down */
            if (!value && fm_fd >= 0)
                audio_route(true);
            break;

        case RADIO_FORCE_MONO:
            /* not supported yet */
            break;

        default:
            return -1;
    }
    return 1;
}

int mtkfm_get(int setting)
{
    switch (setting)
    {
        case RADIO_PRESENT:
            return access(FM_DEVICE, R_OK|W_OK) == 0;

        case RADIO_TUNED:
            return read_rssi() >= RSSI_STATION;

        case RADIO_STEREO:
            return 0; /* not reported yet */

        case RADIO_RSSI:
            return read_rssi();

        case RADIO_RSSI_MIN:
            return RSSI_MIN;

        case RADIO_RSSI_MAX:
            return RSSI_MAX;

        default:
            return -1;
    }
}
