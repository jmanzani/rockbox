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

package org.rockbox;

import org.rockbox.Helper.Logger;

import android.content.Context;
import android.media.AudioManager;
import android.media.MediaPlayer;

/* Audio of the FM receiver of MediaTek devices. The samples never reach
 * Rockbox: the media server routes them while this player is running. The
 * tuner itself is controlled by native code (radio-android.c) */
public class RockboxFM
{
    private static final String SOURCE = "MEDIATEK://MEDIAPLAYER_PLAYERTYPE_FM";
    private static final int STREAM_FM = 10; /* MediaTek's own stream */

    private static MediaPlayer player;
    /* Rockbox volume as a fraction of full scale. Quiet until it is set */
    private static float volume = 0.2f;

    private static AudioManager audioManager()
    {
        return (AudioManager) RockboxService.getInstance()
                    .getSystemService(Context.AUDIO_SERVICE);
    }

    private static void applyVolume()
    {
        AudioManager manager = audioManager();
        int level = (int) Math.ceil(manager.getStreamMaxVolume(STREAM_FM) * volume);

        if (level != manager.getStreamVolume(STREAM_FM))
        {
            Logger.d("fm: stream volume " + level);
            manager.setStreamVolume(STREAM_FM, level, 0);
        }
    }

    /* called by RockboxPCM when the Rockbox volume changes */
    static synchronized void setVolume(float fraction)
    {
        volume = Math.max(0.0f, Math.min(1.0f, fraction));
        if (player != null)
            applyVolume();
    }

    public static synchronized void start()
    {
        if (player != null)
            return;

        MediaPlayer mp = new MediaPlayer();
        try {
            mp.setDataSource(SOURCE);
            mp.setAudioStreamType(STREAM_FM);
            mp.prepare();
            player = mp;
            applyVolume();
            mp.start();
            Logger.d("fm: audio started");
        } catch (Exception e) {
            Logger.e("fm: cannot start the audio: " + e);
            player = null;
            mp.release();
        }
    }

    public static synchronized void stop()
    {
        if (player == null)
            return;

        player.stop();
        player.release();
        player = null;
        Logger.d("fm: audio stopped");
    }
}
