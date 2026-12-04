/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2017 Marcin Bukat
 * Copyright (C) 2025 by Melissa Autumn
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
#include "powermgmt.h"
#include "power.h"
#include "kernel.h"

unsigned short battery_level_disksafe = 3470;

/* the OF shuts down at this voltage */
unsigned short battery_level_shutoff = 3400;

/* voltages (millivolt) of 0%, 10%, ... 100% when charging disabled */
unsigned short percent_to_volt_discharge[11] =
{
    3400, 3675, 3715, 3750, 3775, 3810, 3850, 4028, 4125, 4237, 4376
};

/* voltages (millivolt) of 0%, 10%, ... 100% when charging enabled */
unsigned short percent_to_volt_charge[11] =
{
    3485, 3780, 3836, 3857, 3890, 3930, 3986, 4028, 4125, 4237, 4376
};
/* The kernel's gauge reads 0 % at about 3640 mV, but the R1 then runs
 * about an hour more, dark and idle, before the 3400 mV cut-off: on two
 * full run-downs the gauge said 0 % with 58 and 66 minutes left. Time
 * left, dark and idle, follows 7 + 0.93 x the gauge; below the gauge's
 * 0 % the voltage counts down the last 6 % (mV for each percent, from
 * the same run-downs). Discharging, the number never rises; charging,
 * it rises at most 1 % a minute, so plugging in at 1 % does not jump.
 * Playing, the gauge reads high at the bottom: a full run-down with music
 * on (4 Dec) showed 8 % in its last minute. So the voltage under that
 * load caps the number too, from 60 % down (mV for each percent, about
 * 8.5 minutes playing each); dark and idle the voltage reads higher and
 * the cap only bites in the last few percent. Not on the charger. */
static const unsigned short r1_load_mv[61] =
{
    3504, 3556, 3597, 3616, 3627, 3632, 3637, 3643, 3647, 3658,
    3668, 3674, 3683, 3689, 3695, 3700, 3706, 3710, 3714, 3717,
    3722, 3726, 3731, 3735, 3738, 3743, 3744, 3750, 3755, 3758,
    3762, 3767, 3770, 3776, 3781, 3786, 3792, 3796, 3803, 3809,
    3814, 3821, 3827, 3833, 3842, 3848, 3857, 3863, 3874, 3883,
    3898, 3907, 3919, 3932, 3943, 3952, 3964, 3974, 3985, 3996,
    4008
};
static const unsigned short r1_tail_mv[7] =
{
    3400, 3475, 3525, 3570, 3605, 3625, 3638
};

int r1_battery_level(int gauge, int millivolts, bool charging)
{
    static int shown = -1;
    static long rose_tick;
    int level;

    if (gauge < 0)
        return gauge;
    if (gauge > 0)
        level = (700 + 93 * gauge + 50) / 100;
    else if (charging) /* the charger lifts the voltage: hold what was shown */
        level = shown > 0 ? shown : 0;
    else
    {
        level = 0;
        while (level < 6 && millivolts >= r1_tail_mv[level + 1])
            level++;
    }
    if (!charging && millivolts >= 3000 && millivolts < r1_load_mv[60])   /* < 3 V: not read */
    {
        int cap = 0;
        while (cap < 60 && millivolts >= r1_load_mv[cap + 1])
            cap++;
        if (level > cap)
            level = cap;
    }
    if (level > 100)
        level = 100;

    if (shown >= 0 && level > shown)
    {
        if (!charging)
            level = shown;
        else if (TIME_BEFORE(current_tick, rose_tick + 60*HZ))
            level = shown;
        else
            level = shown + 1;
    }
    if (shown < 0 || level > shown)
        rose_tick = current_tick;
    shown = level;
    return level;
}
