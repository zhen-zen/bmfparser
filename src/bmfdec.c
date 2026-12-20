/*
    SPDX-License-Identifier: GPL-2.0-only

    bmfdec.c - Decompress binary MOF file (BMF)
    Copyright (C) 2017  Pali Rohár <pali.rohar@gmail.com>

    Imported from https://github.com/pali/bmfdec
    Upstream commit: c7b72f6ece126a8f686d66402009a14cb032a769

    Local modifications:
      - Added KERNEL / userspace conditional includes and logging.
      - Switched bitstream reader to byte-wise LE loads to eliminate odd-length
        tail overreads and unaligned 16-bit accesses.
      - Initialized bit buffer state and added entry parameter validation.

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; version 2.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with this program; if not, write to the Free Software Foundation, Inc.,
    51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#ifdef KERNEL
#include <IOKit/IOLib.h>
#include <libkern/libkern.h>
#include <stdint.h>
#include <stddef.h>
#else
#include <stddef.h>
#include <stdint.h>
#ifdef DEBUG
#include <stdio.h>
#endif
#endif

#define INLINE static inline

typedef uint8_t __u8;
typedef uint16_t __u16;
typedef uint32_t __u32;

#ifdef DEBUG
#  ifdef KERNEL
#    define LOG_DECOMP(...) do { IOLog("bmfdec: " __VA_ARGS__); } while (0)
#  else
#    define LOG_DECOMP(...) do { fprintf(stderr, "bmfdec: " __VA_ARGS__); } while (0)
#  endif
#else
#  define LOG_DECOMP(...) do { } while (0)
#endif

/*
dblspace_dec.c

DMSDOS CVF-FAT module: [dbl|drv]space cluster read and decompression routines.

******************************************************************************
DMSDOS (compressed MSDOS filesystem support) for Linux
written 1995-1998 by Frank Gockel and Pavel Pisa

    (C) Copyright 1995-1998 by Frank Gockel
    (C) Copyright 1996-1998 by Pavel Pisa

Some code of dmsdos has been copied from the msdos filesystem
so there are the following additional copyrights:

    (C) Copyright 1992,1993 by Werner Almesberger (msdos filesystem)
    (C) Copyright 1994,1995 by Jacques Gelinas (mmap code)
    (C) Copyright 1992-1995 by Linus Torvalds

DMSDOS was inspired by the THS filesystem (a simple doublespace
DS-0-2 compressed read-only filesystem) written 1994 by Thomas Scheuermann.

The DMSDOS code is distributed under the Gnu General Public Licence.
See file COPYING for details.
******************************************************************************

*/

#define M_MOVSB(D,S,C) for(;(C);(C)--) *((__u8*)(D)++)=*((__u8*)(S)++)

/* for reading and writing from/to bitstream */
typedef struct {
  __u32 buf;          /* bit buffer */
  int pb;             /* already read bits from buf */
  const __u8 *pd;     /* first unread input byte */
  const __u8 *pe;     /* one past end of input data */
} bits_t;

static const unsigned dblb_bmsk[] = {
  0x0, 0x1, 0x3, 0x7, 0xF, 0x1F, 0x3F, 0x7F, 0xFF,
  0x1FF, 0x3FF, 0x7FF, 0xFFF, 0x1FFF, 0x3FFF, 0x7FFF, 0xFFFF
};

/* read next 16 bits from input in little-endian order without overreading */
#define RDN_G16(bits) \
  do { \
    (bits).buf >>= 16; \
    (bits).pb -= 16; \
    if ((size_t)((bits).pe - (bits).pd) >= 2u) { \
      __u32 _lo = (__u32)(bits).pd[0]; \
      __u32 _hi = (__u32)(bits).pd[1]; \
      (bits).pd += 2; \
      (bits).buf |= (_lo | (_hi << 8)) << 16; \
    } else if ((bits).pd < (bits).pe) { \
      __u32 _lo = (__u32)(bits).pd[0]; \
      (bits).pd += 1; \
      (bits).buf |= _lo << 16; \
    } \
  } while (0)

/* prepares at least 16 bits for reading */
#define RDN_PR(bits, u) \
  do { \
    if ((bits).pb >= 16) RDN_G16(bits); \
    (u) = (bits).buf >> (bits).pb; \
  } while (0)

/* initializes reading from bitstream */
INLINE void dblb_rdi(bits_t *pbits, const void *pin, size_t lin)
{
  pbits->buf = 0;
  pbits->pb = 32;
  pbits->pd = (const __u8 *)pin;
  pbits->pe = pbits->pd + lin;
}

/* reads n<=16 bits from bitstream *pbits */
INLINE unsigned dblb_rdn(bits_t *pbits, int n)
{
  unsigned u;
  RDN_PR(*pbits, u);
  pbits->pb += n;
  u &= dblb_bmsk[n];
  return u;
}

INLINE int dblb_rdlen(bits_t *pbits)
{
  unsigned u;
  RDN_PR(*pbits, u);
  switch (u & 15) {
    case  1: case  3: case  5: case  7:
    case  9: case 11: case 13: case 15:
      pbits->pb += 1;     return 3;
    case  2: case  6:
    case 10: case 14:
      pbits->pb += 2 + 1; return (int)(1 & (u >> 2)) + 4;
    case  4: case 12:
      pbits->pb += 3 + 2; return (int)(3 & (u >> 3)) + 6;
    case  8:
      pbits->pb += 4 + 3; return (int)(7 & (u >> 4)) + 10;
    case  0:
      break;
  }
  switch ((u >> 4) & 15) {
    case  1: case  3: case  5: case  7:
    case  9: case 11: case 13: case 15:
      pbits->pb += 5 + 4; return (int)(15 & (u >> 5)) + 18;
    case  2: case  6:
    case 10: case 14:
      pbits->pb += 6 + 5; return (int)(31 & (u >> 6)) + 34;
    case  4: case 12:
      pbits->pb += 7 + 6; return (int)(63 & (u >> 7)) + 66;
    case  8:
      pbits->pb += 8 + 7; return (int)(127 & (u >> 8)) + 130;
    case  0:
      break;
  }
  pbits->pb += 9;
  if (u & 256)
    return (int)dblb_rdn(pbits, 8) + 258;
  return -1;
}

INLINE int dblb_decrep(bits_t *pbits, __u8 **p, void *pout, __u8 *pend,
                       int repoffs, int k, int flg)
{
  int replen;
  __u8 *r;

  if (repoffs == 0) {
    LOG_DECOMP("DMSDOS: decrb: zero offset ?\n");
    return -2;
  }
  if (repoffs == 0x113f) {
    int pos = (int)(*p - (__u8 *)pout);
    LOG_DECOMP("DMSDOS: decrb: 0x113f sync found.\n");
    if ((pos % 512) && !(flg & 0x4000)) {
      LOG_DECOMP("DMSDOS: decrb: sync at decompressed pos %d ?\n", pos);
      return -2;
    }
    return 0;
  }
  replen = dblb_rdlen(pbits) + k;

  if (replen <= 0) {
    LOG_DECOMP("DMSDOS: decrb: illegal count ?\n");
    return -2;
  }
  if ((ptrdiff_t)repoffs > *p - (__u8 *)pout) {
    LOG_DECOMP("DMSDOS: decrb: of>pos ?\n");
    return -2;
  }
  if ((ptrdiff_t)replen > pend - *p) {
    LOG_DECOMP("DMSDOS: decrb: output overfill ?\n");
    return -2;
  }
  r = *p - repoffs;
  M_MOVSB(*p, r, replen);
  return 0;
}

/* DS decompression */
/* flg=0x4000 is used, when called from stacker_dec.c, because of
   stacker does not store original cluster size and it can mean,
   that last cluster in file can be ended by garbage */
int ds_dec(const void *pin, int lin, void *pout, int lout, int flg)
{
  __u8 *p, *pend;
  unsigned u, repoffs;
  int r;
  bits_t bits;

  if (!pin || !pout || lin < 4 || lout <= 0)
    return -1;

  dblb_rdi(&bits, pin, (size_t)lin);
  p = (__u8 *)pout;
  pend = p + lout;
  if (dblb_rdn(&bits, 16) != 0x5344)
    return -1;

  u = dblb_rdn(&bits, 16);
  u = ((u & 0xffu) << 8) | ((u >> 8) & 0xffu);
  LOG_DECOMP("DMSDOS: DS decompression version %u\n", u);

  do {
    r = 0;
    RDN_PR(bits, u);
    switch (u & 3) {
      case 0:
        bits.pb += 2 + 6;
        repoffs = (u >> 2) & 63;
        r = dblb_decrep(&bits, &p, pout, pend, (int)repoffs, -1, flg);
        break;
      case 1:
        bits.pb += 2 + 7;
        *(p++) = (__u8)((u >> 2) | 128);
        break;
      case 2:
        bits.pb += 2 + 7;
        *(p++) = (__u8)((u >> 2) & 127);
        break;
      case 3:
        if (u & 4) {
          bits.pb += 3 + 12;
          repoffs = ((u >> 3) & 4095) + 320;
        } else {
          bits.pb += 3 + 8;
          repoffs = ((u >> 3) & 255) + 64;
        }
        r = dblb_decrep(&bits, &p, pout, pend, (int)repoffs, -1, flg);
        break;
    }
  } while ((r == 0) && (p < pend) && (bits.pd < bits.pe || (bits.pd == bits.pe && bits.pb < 16)));

  if (r < 0)
    return r;

  if (!(flg & 0x4000)) {
    u = dblb_rdn(&bits, 3);
    if (u == 7)
      u = dblb_rdn(&bits, 12) + 320;
    if (u != 0x113f) {
      LOG_DECOMP("DMSDOS: decrb: final sync not found?\n");
      return -2;
    }
  }

  return (int)(p - (__u8 *)pout);
}

/*
 * BMF file is compressed by DS-01 algorithm with additional header:
 * 4 bytes: 46 4f 4d 42 - 'F' 'O' 'M' 'B'
 * 4 bytes: 01 00 00 00 - version 0x01
 * 4 bytes: size of compressed data (little endian) without this header
 * 4 bytes: size of decompressed data (little endian) without this header
 */

/*
 * Decompressed part of BMF file contains:
 * 4 bytes: 46 4f 4d 42 - 'F' 'O' 'M' 'B'
 * 4 bytes: N = size of first part (little endian) since beginning
 * N-8 bytes: first part data
 * 16 bytes: 42 4d 4f 46 51 55 41 4c 46 4c 41 56 4f 52 31 31 - "BMOFQUALFLAVOR11"
 * 4 bytes: M = count of 8-byte flavor entries (little endian) after
 * M*8 bytes: second part data
 */
