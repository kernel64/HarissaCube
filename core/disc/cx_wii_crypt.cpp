// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_disc_internal.h"
#include "cx_wii_disc.h"

#include <stdlib.h>
#include <string.h>

#include "../common/cx_aes.h"
#include "../common/cx_log.h"

static const u8 s_commonKeys[2][16] = {
    { 0xEB, 0xE4, 0x2A, 0x22, 0x5E, 0x85, 0x93, 0xE4, 0x48, 0xD9, 0xC5, 0x45, 0x73, 0x81, 0xAA, 0xF7 },
    { 0x63, 0xB8, 0x2B, 0xB4, 0xF4, 0x61, 0x4E, 0x2E, 0x13, 0xF2, 0xFE, 0xFB, 0xBA, 0x4C, 0x9B, 0x7E },
};

enum
{
    SECTOR = 0x8000,
    DATA = 0x7C00,
    HASHES = 0x400,
    KEYS = 8,
    SLOTS = 8,
    RUN = 8
};

struct CxWiiCryptKey
{
    u64 partData;
    CxAesKey key;
};

struct CxWiiCrypt
{
    CxWiiCryptKey keys[KEYS];
    int numKeys;
    u64 slotSector[SLOTS];
    u32 slotUsed[SLOTS];
    u32 clock;
    u8 *slot;
    u8 *raw;
};

void cx_wii_crypt_free(CxWiiCrypt *c)
{
    if (!c) return;
    free(c->slot);
    free(c->raw);
    free(c);
}

static CxWiiCrypt *crypt_get(CxDisc *d)
{
    CxWiiCrypt *c = d->crypt;
    int i;
    if (c) return c;
    c = (CxWiiCrypt *)calloc(1, sizeof(CxWiiCrypt));
    if (!c) return NULL;
    c->slot = (u8 *)malloc((size_t)SLOTS * DATA);
    c->raw = (u8 *)malloc((size_t)RUN * SECTOR);
    if (!c->slot || !c->raw)
    {
        cx_wii_crypt_free(c);
        return NULL;
    }
    for (i = 0; i < SLOTS; i++) c->slotSector[i] = ~(u64)0;
    d->crypt = c;
    return c;
}

static const CxAesKey *crypt_key(CxDisc *d, CxWiiCrypt *c, u64 partData)
{
    CxWiiPart parts[16];
    u8 tik[0x2A4], iv[16], titleKey[16];
    CxAesKey common;
    int n, i;
    for (i = 0; i < c->numKeys; i++)
        if (c->keys[i].partData == partData) return &c->keys[i].key;
    n = cx_wii_partitions(d, parts, 16);
    for (i = 0; i < n; i++)
        if (parts[i].dataOffset == partData) break;
    if (i >= n || cx_disc_read(d, parts[i].offset, tik, sizeof(tik))) return NULL;
    {
        u32 index = tik[0x1F1];
        if (index > 1)
        {
            CX_WARN("[disc] ticket common key index %u unknown: using the retail key", index);
            index = 0;
        }
        memset(iv, 0, sizeof(iv));
        memcpy(iv, tik + 0x1DC, 8);
        cx_aes_set_key(&common, s_commonKeys[index]);
        cx_aes_cbc_decrypt(&common, iv, tik + 0x1BF, titleKey, 16);
    }
    if (c->numKeys >= KEYS) c->numKeys = 0;
    c->keys[c->numKeys].partData = partData;
    cx_aes_set_key(&c->keys[c->numKeys].key, titleKey);
    return &c->keys[c->numKeys++].key;
}

static u8 *slot_find(CxWiiCrypt *c, u64 sector)
{
    int i;
    for (i = 0; i < SLOTS; i++)
        if (c->slotSector[i] == sector)
        {
            c->slotUsed[i] = ++c->clock;
            return c->slot + (size_t)i * DATA;
        }
    return NULL;
}

static u8 *slot_claim(CxWiiCrypt *c, u64 sector)
{
    int i, best = 0;
    for (i = 1; i < SLOTS; i++)
        if (c->slotUsed[i] < c->slotUsed[best]) best = i;
    c->slotSector[best] = sector;
    c->slotUsed[best] = ++c->clock;
    return c->slot + (size_t)best * DATA;
}

int cx_wii_crypt_read(CxDisc *d, u64 partDataOffset, u64 offset, u8 *out, u32 len)
{
    CxWiiCrypt *c = crypt_get(d);
    const CxAesKey *key = NULL;
    if (!c || (partDataOffset & (SECTOR - 1))) return -1;
    if (!d->noCrypt)
    {
        key = crypt_key(d, c, partDataOffset);
        if (!key) return -1;
    }
    while (len)
    {
        u64 s = offset / DATA;
        u32 in = (u32)(offset % DATA);
        u32 n = DATA - in < len ? DATA - in : len;
        u64 abs = partDataOffset / SECTOR + s;
        u8 *b = slot_find(c, abs);
        u32 run, k;
        if (b)
        {
            memcpy(out, b + in, n);
            offset += n;
            out += n;
            len -= n;
            continue;
        }
        run = 1;
        while (run < RUN && (u64)run * DATA < (u64)in + len && !slot_find(c, abs + run)) run++;
        if (cx_disc_read(d, abs * SECTOR, c->raw, run * SECTOR)) return -1;
        for (k = 0; k < run && len; k++)
        {
            const u8 *src = c->raw + (size_t)k * SECTOR;
            in = (u32)(offset % DATA);
            n = DATA - in < len ? DATA - in : len;
            if (n == DATA && !key)
                memcpy(out, src + HASHES, DATA);
            else if (n == DATA)
                cx_aes_cbc_decrypt(key, src + 0x3D0, src + HASHES, out, DATA);
            else
            {
                b = slot_claim(c, abs + k);
                if (key)
                    cx_aes_cbc_decrypt(key, src + 0x3D0, src + HASHES, b, DATA);
                else
                    memcpy(b, src + HASHES, DATA);
                memcpy(out, b + in, n);
            }
            offset += n;
            out += n;
            len -= n;
        }
    }
    return 0;
}
