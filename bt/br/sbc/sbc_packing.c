/******************************************************************************
 *
 *  Copyright 1999-2012 Broadcom Corporation
 *
 *  Licensed under the Apache License, Version 2.0 (the "License");
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at:
 *
 *  http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 *
 ******************************************************************************/

/******************************************************************************
 *
 *  This file contains code for packing the Encoded data into bit streams.
 *
 ******************************************************************************/

#include "sbc_enc_func_declare.h"
#include "sbc_encoder.h"

#if (SBC_ARM_ASM_OPT == TRUE)
#define Mult32(s32In1, s32In2, s32OutLow) \
  {                                       \
    __asm {                                  \
        MUL s32OutLow,s32In1,s32In2; }  \
  }
#define Mult64(s32In1, s32In2, s32OutLow, s32OutHi) \
  {                                                 \
    __asm {                                             \
        SMULL s32OutLow,s32OutHi,s32In1,s32In2 }  \
  }
#else
#define Mult32(s32In1, s32In2, s32OutLow) s32OutLow = (int32_t)(s32In1) * (int32_t)(s32In2);
#define Mult64(s32In1, s32In2, s32OutLow, s32OutHi)                \
  {                                                                \
    __builtin_mul_overflow(s32In1, (uint16_t)s32In2, &s64OutTemp); \
    s32OutLow = s64OutTemp & 0xFFFFFFFF;                           \
    s32OutHi = (s64OutTemp >> 32) & 0xFFFFFFFF;                    \
  }
#endif

/* return number of bytes written to output */
uint32_t EncPacking(SBC_ENC_PARAMS* pstrEncParams, uint8_t* output) {
  uint8_t* pu8PacketPtr; /* packet ptr*/
  uint8_t Temp;
  int32_t s32Blk;        /* counter for block*/
  int32_t s32Ch;         /* counter for channel*/
  int32_t s32Sb;         /* counter for sub-band*/
  int32_t s32PresentBit; /* represents bit to be stored*/
  int32_t s32LoopCountJ;  /* loop counter*/
  int32_t s32LoopCount;   /* loop counter*/
  uint8_t u8XoredVal;     /* to store XORed value in CRC calculation*/
  uint8_t u8CRC;          /* to store CRC value*/
  int16_t* ps16GenPtr;
  int32_t s32NumOfBlocks;
  int32_t s32NumOfSubBands = pstrEncParams->s16NumOfSubBands;
  int32_t s32NumOfChannels = pstrEncParams->s16NumOfChannels;
  int16_t* ps16ScfPtr;
  int32_t* ps32SbPtr;
  uint32_t u16PacketLength;

  pu8PacketPtr = output; /*Initialize the ptr*/
  if (pstrEncParams->Format == SBC_FORMAT_MSBC) {
    *pu8PacketPtr++ = (uint8_t)0xAD; /*Sync word*/
  } else {
    *pu8PacketPtr++ = (uint8_t)0x9C; /*Sync word*/
  }

  if (pstrEncParams->Format == SBC_FORMAT_MSBC) {
    pu8PacketPtr += 3; /* Skip reserved bytes and CRC */
  } else {
    *pu8PacketPtr++ = (uint8_t)(pstrEncParams->FrameHeader);
    *pu8PacketPtr = (uint8_t)(pstrEncParams->s16BitPool & 0x00FF);
    pu8PacketPtr += 2; /* Skip for CRC */
  }

  /*here it indicate if it is byte boundary or nibble boundary*/
  s32PresentBit = 8;
  Temp = 0;
#if (SBC_JOINT_STE_INCLUDED == TRUE)
  if (pstrEncParams->s16ChannelMode == SBC_JOINT_STEREO) {
    /* pack join stero parameters */
    for (s32Sb = 0; s32Sb < s32NumOfSubBands; s32Sb++) {
      Temp <<= 1;
      Temp |= pstrEncParams->as16Join[s32Sb];
    }

    /* pack RFA */
    if (s32NumOfSubBands == SUB_BANDS_4) {
      s32PresentBit = 4;
    } else {
      *(pu8PacketPtr++) = Temp;
      Temp = 0;
    }
  }
#endif

  /* Pack Scale factor */
  ps16GenPtr = pstrEncParams->as16ScaleFactor;
  s32Sb = s32NumOfChannels * s32NumOfSubBands;
  /*Temp=*pu8PacketPtr;*/
  for (s32Ch = s32Sb; s32Ch > 0; s32Ch--) {
    Temp <<= 4;
    Temp |= *ps16GenPtr++;

    if (s32PresentBit == 4) {
      s32PresentBit = 8;
      *(pu8PacketPtr++) = Temp;
      Temp = 0;
    } else {
      s32PresentBit = 4;
    }
  }

  /* Pack samples */
  /* (changed from AOSP's, fm1-base) each subband's quantizer set once a frame (its levels, offset and shift) and the
   * bits written through a word: the same bytes. The quantized value is bits scf+14 .. scf+29 of the 64-bit product,
   * which AOSP put together from the two halves; the filter's output stays under 2^30 (|sb| <= 2^(scf+15)), so the
   * value never has more bits than its allocation and the writer needs no mask. The product in 32-bit arithmetic,
   * exact: floor(t * lev / 2^14) = (t >> 14) * lev + ((t & 0x3FFF) * lev >> 14), both terms and their sum under 2^32
   * (t <= 2^29, lev < 2^16), then >> scf: no 64-bit multiply at all. The CRC four
   * bits at a time. */
  {
    int32_t q_off[SBC_MAX_NUM_OF_CHANNELS * SBC_MAX_NUM_OF_SUBBANDS];
    uint16_t q_lev[SBC_MAX_NUM_OF_CHANNELS * SBC_MAX_NUM_OF_SUBBANDS];
    uint8_t q_sh[SBC_MAX_NUM_OF_CHANNELS * SBC_MAX_NUM_OF_SUBBANDS];
    uint8_t q_nb[SBC_MAX_NUM_OF_CHANNELS * SBC_MAX_NUM_OF_SUBBANDS];
    uint8_t q_at[SBC_MAX_NUM_OF_CHANNELS * SBC_MAX_NUM_OF_SUBBANDS];
    uint32_t m = 0, j, acc = Temp, k = (uint32_t)(8 - s32PresentBit), total = 0;
    static const uint8_t crc4[16] = {0x00, 0x1D, 0x3A, 0x27, 0x74, 0x69, 0x4E, 0x53,
                                     0xE8, 0xF5, 0xD2, 0xCF, 0x9C, 0x81, 0xA6, 0xBB};
    ps16GenPtr = pstrEncParams->as16Bits;
    ps16ScfPtr = pstrEncParams->as16ScaleFactor;
    for (s32Ch = 0; s32Ch < s32Sb; s32Ch++) {
      const int32_t nb = ps16GenPtr[s32Ch], scf = ps16ScfPtr[s32Ch];
      if (nb != 0) {
        q_at[m] = (uint8_t)s32Ch;
        q_nb[m] = (uint8_t)nb;
        q_lev[m] = (uint16_t)(((uint32_t)1 << nb) - 1u);
        q_off[m] = (int32_t)((uint32_t)1 << (scf + 13));
        q_sh[m] = (uint8_t)scf;                 /* (the product's shift less the 14 taken before the sum) */
        total += (uint32_t)nb;
        m++;
      }
    }
    ps32SbPtr = pstrEncParams->s32SbBuffer;
    s32NumOfBlocks = pstrEncParams->s16NumOfBlocks;
    for (s32Blk = s32NumOfBlocks; s32Blk > 0; s32Blk--) {
      for (j = 0; j < m; j++) {
        const uint32_t t = (uint32_t)((ps32SbPtr[q_at[j]] >> 2) + q_off[j]);   /* 0 <= t <= 2^(scf+14) */
        const uint32_t lev = q_lev[j];
        const uint32_t q = ((t >> 14) * lev + (((t & 0x3FFFu) * lev) >> 14)) >> q_sh[j];
        acc = (acc << q_nb[j]) | q;
        k += q_nb[j];
        while (k >= 8u) {
          k -= 8u;
          *(pu8PacketPtr++) = (uint8_t)(acc >> k);
        }
      }
      ps32SbPtr += s32Sb;
    }
    if (k != 0u || total == 0u) {               /* (AOSP: the last byte, partly filled, or a zero after no bits) */
      *(pu8PacketPtr++) = (uint8_t)(acc << (8u - k));
    }
    u16PacketLength = (uint32_t)(pu8PacketPtr - output);
    /*find CRC*/
    pu8PacketPtr = output + 1; /*Initialize the ptr*/
    u8CRC = 0x0F;
    s32LoopCount = s32Sb >> 1;
    for (s32Ch = 1; s32Ch < (s32LoopCount + 4); s32Ch++) {   /* skip sync word and CRC bytes */
      if (s32Ch != 3) {
        Temp = *pu8PacketPtr;
        u8CRC = (uint8_t)((u8CRC << 4) ^ crc4[(u8CRC ^ Temp) >> 4]);
        u8CRC = (uint8_t)((u8CRC << 4) ^ crc4[(u8CRC >> 4) ^ (Temp & 0x0F)]);
      }
      pu8PacketPtr++;
    }
    Temp = *pu8PacketPtr;
    if (pstrEncParams->s16ChannelMode == SBC_JOINT_STEREO) {
      for (s32LoopCountJ = 7; s32LoopCountJ >= (8 - s32NumOfSubBands); s32LoopCountJ--) {
        u8XoredVal = ((u8CRC >> 7) & 0x01) ^ ((Temp >> s32LoopCountJ) & 0x01);
        u8CRC <<= 1;
        u8CRC ^= (u8XoredVal * 0x1D);
        u8CRC &= 0xFF;
      }
    }
  }
  /* CRC calculation ends here */
  /* store CRC in packet */
  output[3] = u8CRC;
  return u16PacketLength;
}
