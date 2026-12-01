/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2010 Jonathan Gordon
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


import android.app.Activity;
import android.app.AlertDialog;
import android.app.Dialog;
import android.content.Context;
import android.content.DialogInterface;
import android.content.res.Configuration;
import android.os.Build;
import android.text.Editable;
import android.view.LayoutInflater;
import android.view.View;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;

public class RockboxKeyboardInput
{
    public void kbd_input(final String text, final String ok, final String cancel)
    {
        final Activity c = RockboxService.getInstance().getActivity();

        c.runOnUiThread(new Runnable() {
            public void run()
            {
                LayoutInflater inflater = LayoutInflater.from(c);
                View addView = inflater.inflate(R.layout.keyboardinput, null);
                EditText input = (EditText) addView.findViewById(R.id.KbdInput);
                input.setText(text);
                new AlertDialog.Builder(c)
                    .setTitle(R.string.KbdInputTitle)
                    .setView(addView)
                    .setIcon(R.drawable.icon)
                    /* The back key must always be able to close the dialog:
                     * the thread that asked for the text waits for the answer
                     * and, on a device without a way to type, nothing else
                     * could release it */
                    .setCancelable(true)
                    .setOnCancelListener(new DialogInterface.OnCancelListener()
                    {
                        public void onCancel(DialogInterface dialog)
                        {
                            put_result(false, "");
                        }
                    })
                    .setPositiveButton(ok, new DialogInterface.OnClickListener()
                    {
                        public void onClick(DialogInterface dialog, int whichButton) {
                            EditText input = (EditText)((Dialog)dialog)
                                                    .findViewById(R.id.KbdInput);
                            Editable s = input.getText();
                            put_result(true, s.toString());
                        }
                    })
                    .setNegativeButton(cancel, new DialogInterface.OnClickListener()
                    {
                        public void onClick(DialogInterface dialog, int whichButton)
                        {
                            put_result(false, "");
                        }
                    })
                    .show();
            }
        });
    }

    private native void put_result(boolean accepted, String new_string);

    /* Whether the user can type a text on this device. If not, the native
     * code keeps the proposed text instead of showing the dialog, which
     * could not be closed and would leave the player waiting for ever */
    public boolean can_type()
    {
        /* The Innioasis Y1 only has a wheel and buttons. Its system claims a
         * touch screen, so the features it reports cannot be trusted. */
        if ("Y1".equals(Build.MODEL))
            return false;

        RockboxService service = RockboxService.getInstance();
        Configuration config = service.getResources().getConfiguration();
        InputMethodManager imm = (InputMethodManager)
                service.getSystemService(Context.INPUT_METHOD_SERVICE);

        /* neither a physical keyboard nor an on-screen one */
        if (config.keyboard == Configuration.KEYBOARD_NOKEYS &&
            (imm == null || imm.getEnabledInputMethodList().isEmpty()))
            return false;

        return true;
    }

    public boolean is_usable()
    {
        return RockboxService.getInstance().getActivity() != null;
    }
}
