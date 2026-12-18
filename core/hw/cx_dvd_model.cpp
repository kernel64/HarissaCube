// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_dvd_model.h"

#include <math.h>
#include <string.h>

int g_cxDiscSpeed;
CxDvdModelStat g_cxDvdModelStat;

static const double LAYER_BYTES = 4699979776.0;
static const double R_INNER = 0.024, R_OUTER_WII = 0.058, R_OUTER_GC = 0.038;
static const double TRACK_PITCH = 0.00000074;
static const double GC_RATE_IN = 1024.0 * 1024.0 * 2.1, GC_RATE_OUT = 1024.0 * 1024.0 * 3.325;
static const double WII_RATE_IN = 1024.0 * 1024.0 * 3.48, WII_RATE_OUT = 1024.0 * 1024.0 * 8.41;
static const double GC_TURNS = 28.5, WII_TURNS = 57.0;
static const double BUFFER_RATE = 32.0 * 1024.0 * 1024.0;
static const double READ_LATENCY = 0.0006;

enum { ECC = 0x8000, WII_BLOCK_DATA = 0x7C00, READ_AHEAD = 1024 * 1024 };

static u64 s_startOff, s_endOff, s_startTime, s_endTime;

void cx_dvd_model_reset(void)
{
    s_startOff = s_endOff = s_startTime = s_endTime = 0;
    memset(&g_cxDvdModelStat, 0, sizeof(g_cxDvdModelStat));
}

static double radius(u64 off)
{
    double o = (double)(off % (u64)(LAYER_BYTES * 2.0));
    if (o > LAYER_BYTES) o = LAYER_BYTES * 2.0 - o;
    return sqrt(o / LAYER_BYTES * (R_OUTER_WII * R_OUTER_WII - R_INNER * R_INNER) + R_INNER * R_INNER);
}

static double seek_time(u64 from, u64 to)
{
    double d = fabs(radius(from) - radius(to));
    return d < 0.001 ? d * 50.0 + 0.035 : d * 4.5 + 0.075;
}

static double turn_wait(u64 off, double t, int wii)
{
    double turns = wii ? WII_TURNS : GC_TURNS;
    double target = fmod(radius(off) / TRACK_PITCH, 1.0), at = fmod(t * turns, 1.0);
    return fmod(target + 1.0 - at, 1.0) / turns;
}

static double raw_time(u64 off, u64 len, int wii)
{
    double r = radius(off + len / 2), rate;
    if (wii) rate = (r - R_INNER) / (R_OUTER_WII - R_INNER) * (WII_RATE_OUT - WII_RATE_IN) + WII_RATE_IN;
    else rate = (r - R_INNER) / (R_OUTER_GC - R_INNER) * (GC_RATE_OUT - GC_RATE_IN) + GC_RATE_IN;
    return (double)len / rate;
}

u64 cx_dvd_model_read(u64 now, u64 hz, u64 off, u32 len, int wii, u64 wiiData)
{
    const u32 chunk = wii ? (u32)WII_BLOCK_DATA : (u32)ECC;
    u64 dvd = wii ? wiiData + off / WII_BLOCK_DATA * ECC : off;
    u64 first, last, bufStart, bufEnd, head;
    double t = READ_LATENCY, nowS = hz ? (double)now / (double)hz : 0.0;
    int seek = 0;
    dvd &= ~(u64)(ECC - 1);
    first = dvd;
    if (s_startTime == s_endTime) bufStart = bufEnd = head = 0;
    else
    {
        bufStart = s_endOff > READ_AHEAD ? s_endOff - READ_AHEAD : 0;
        if (now >= s_endTime) bufEnd = s_endOff;
        else if (now <= s_startTime) bufEnd = s_startOff;
        else
            bufEnd = s_startOff + (((now - s_startTime) * (s_endOff - s_startOff) / (s_endTime - s_startTime)) & ~(u64)(ECC - 1));
        head = bufEnd;
        if (dvd < bufStart) bufStart = bufEnd = 0;
    }
    do
    {
        u32 n = (u32)((off / chunk + 1) * chunk - off);
        if (n > len) n = len;
        if (dvd >= bufStart && dvd < bufEnd)
        {
            double b = (double)n / BUFFER_RATE;
            t += b;
            g_cxDvdModelStat.bufferBytes += n;
            g_cxDvdModelStat.bufferSecs += b;
        }
        else
        {
            double r;
            if (dvd != head)
            {
                seek = 1;
                r = seek_time(head, dvd);
                r += turn_wait(dvd, nowS + t + r, wii);
                g_cxDvdModelStat.seeks++;
                g_cxDvdModelStat.seekSecs += r;
            }
            else
            {
                r = raw_time(dvd, ECC, wii);
                g_cxDvdModelStat.discBlocks++;
                g_cxDvdModelStat.discSecs += r;
            }
            t += r;
            head = dvd + ECC;
        }
        off += n;
        len -= n;
        dvd += ECC;
    } while (len);
    last = dvd;
    if (!(last - bufStart <= 2 * ECC && bufStart != bufEnd))
    {
        s_startOff = last >= bufEnd ? last : bufEnd;
        s_endOff = last + READ_AHEAD - 2 * ECC;
        if (seek && s_endOff < first + READ_AHEAD) s_endOff = first + READ_AHEAD;
        if (s_endOff < s_startOff) s_endOff = s_startOff;
        s_startTime = now + (u64)(t * (double)hz);
        s_endTime = s_startTime + (u64)(raw_time(s_startOff, s_endOff - s_startOff, wii) * (double)hz);
        if (s_endTime == s_startTime) s_endTime++;
    }
    return (u64)(t * (double)hz);
}
