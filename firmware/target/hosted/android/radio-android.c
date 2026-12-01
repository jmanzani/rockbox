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
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "config.h"
#include "kernel.h"
#include "logf.h"
#include "tuner.h"
#include "rds.h"

#define FM_DEVICE          "/dev/fm"

#define FM_IOCTL_POWERUP   0xC004F500u
#define FM_IOCTL_POWERDOWN 0xC004F501u
#define FM_IOCTL_TUNE      0xC004F502u
#define FM_IOCTL_MUTE      0xC004F506u
#define FM_IOCTL_GETRSSI   0xC004F507u
#define FM_IOCTL_RDS_ONOFF 0xC004F512u /* argument: uint16_t, 1 = on */

/* The driver decodes the RDS itself: a read() on /dev/fm returns this
 * structure (688 bytes) with the fields that changed flagged in "events".
 * Offsets taken from the vendor library (libfmmt6627.so). */
#define RDS_STRUCT_SIZE    688
#define RDS_OFF_PI         24   /* uint16_t */
#define RDS_OFF_PS         272  /* 8 characters */
#define RDS_OFF_RT         482  /* up to 64 characters */
#define RDS_OFF_RT_LEN     548  /* uint8_t */
#define RDS_OFF_EVENTS     554  /* uint16_t */
#define RDS_EVENT_PI       0x02
#define RDS_EVENT_PS       0x08
#define RDS_EVENT_RT       0x40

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

/* ---- RDS: station name and radio text ----
 *
 * read() on /dev/fm can block until the chip has something, so a thread of
 * its own does it and hands the text to the RDS layer of Rockbox. */
static pthread_t rds_tid;
static volatile bool rds_run = false;
static volatile bool rds_done = true;

static void rds_wakeup(int sig)
{
    (void)sig; /* only here to interrupt a blocked read() */
}

/* the driver gives RDS characters; keep plain ASCII, the rest becomes a
 * space. Returns the length without the trailing spaces. */
static size_t rds_clean(char *dst, const uint8_t *src, size_t len)
{
    size_t i;
    for (i = 0; i < len; i++)
        dst[i] = (src[i] >= 0x20 && src[i] < 0x7F) ? (char)src[i] : ' ';
    while (len > 0 && dst[len - 1] == ' ')
        len--;
    dst[len] = '\0';
    return len;
}

/* The chip reports a field once, when it changes, but the RDS layer of
 * Rockbox forgets the text after 10 seconds without news. So the last values
 * are kept here and pushed again every second until the frequency changes. */
static char     rds_ps[9], rds_rt[65];
static uint16_t rds_pi;
static bool     rds_have_pi;
static volatile bool rds_clear_cache;  /* set when the frequency changes */

static void rds_handle(const uint8_t *buf)
{
    uint16_t events;
    char text[65];
    size_t len;

    events = buf[RDS_OFF_EVENTS] | (buf[RDS_OFF_EVENTS + 1] << 8);

    if (events & RDS_EVENT_PI)
    {
        rds_pi = buf[RDS_OFF_PI] | (buf[RDS_OFF_PI + 1] << 8);
        rds_have_pi = true;
    }
    if (events & RDS_EVENT_PS)
    {
        len = rds_clean(text, buf + RDS_OFF_PS, 8);
        if (len > 0)
            memcpy(rds_ps, text, len + 1);
    }
    if (events & RDS_EVENT_RT)
    {
        len = buf[RDS_OFF_RT_LEN];
        if (len > 64)
            len = 64;
        len = rds_clean(text, buf + RDS_OFF_RT, len);
        if (len > 0)
            memcpy(rds_rt, text, len + 1);
    }
}

static void rds_publish(void)
{
    if (rds_clear_cache)
    {
        rds_ps[0] = rds_rt[0] = '\0';
        rds_have_pi = false;
        rds_clear_cache = false;
    }
    if (rds_have_pi)
        rds_push_info(RDS_INFO_PI, rds_pi, sizeof(rds_pi));
    if (rds_ps[0])
        rds_push_info(RDS_INFO_PS, (uintptr_t)rds_ps, strlen(rds_ps));
    if (rds_rt[0])
        rds_push_info(RDS_INFO_RT, (uintptr_t)rds_rt, strlen(rds_rt));
}

static long rds_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void *rds_thread(void *arg)
{
    int fd = (int)(intptr_t)arg;
    uint8_t buf[RDS_STRUCT_SIZE];
    struct pollfd pfd;
    ssize_t n;

    pfd.fd = fd;
    pfd.events = POLLIN;
    long last_publish = 0;

    rds_ps[0] = rds_rt[0] = '\0';
    rds_have_pi = false;
    rds_clear_cache = false;

    while (rds_run)
    {
        int r = poll(&pfd, 1, 500);
        if (!rds_run)
            break;
        if (rds_now_ms() - last_publish >= 1000 || rds_clear_cache)
        {
            rds_publish();
            last_publish = rds_now_ms();
        }
        if (r < 0)
        {
            if (errno == EINTR)
                continue;
            break;
        }
        if (r == 0)
            continue;

        n = read(fd, buf, sizeof(buf));
        if (!rds_run)
            break;
        if (n < 0)
        {
            if (errno == EINTR || errno == EAGAIN)
                continue;
            break;
        }
        if (n == RDS_STRUCT_SIZE)
            rds_handle(buf);
        else
            usleep(50000);
    }

    rds_done = true;
    return NULL;
}

static void rds_start(void)
{
    struct sigaction sa;
    uint16_t on = 1;

    if (fm_fd < 0 || !rds_done)
        return;

    if (ioctl(fm_fd, FM_IOCTL_RDS_ONOFF, &on) < 0)
    {
        logf("fm: RDS on failed (%d)", errno);
        return;
    }

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = rds_wakeup; /* no SA_RESTART: read() must return EINTR */
    sigaction(SIGUSR2, &sa, NULL);

    rds_run = true;
    rds_done = false;
    if (pthread_create(&rds_tid, NULL, rds_thread, (void *)(intptr_t)fm_fd))
    {
        rds_run = false;
        rds_done = true;
        logf("fm: cannot start the RDS thread");
    }
}

static void rds_stop(void)
{
    uint16_t off = 0;
    int i;

    if (rds_done)
        return;

    rds_run = false;
    if (fm_fd >= 0)
        ioctl(fm_fd, FM_IOCTL_RDS_ONOFF, &off);

    /* wake the thread if it is blocked in read() and wait up to a second */
    for (i = 0; i < 100 && !rds_done; i++)
    {
        pthread_kill(rds_tid, SIGUSR2);
        sleep(HZ/100);
    }

    if (rds_done)
        pthread_join(rds_tid, NULL);
    else
    {
        logf("fm: the RDS thread did not stop");
        pthread_detach(rds_tid);
    }
    rds_reset();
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
    rds_start();
}

static void power_down(void)
{
    int type = FM_RX;

    if (fm_fd < 0)
        return;

    rds_stop();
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
    rds_init();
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
            rds_clear_cache = true;
            rds_reset();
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
