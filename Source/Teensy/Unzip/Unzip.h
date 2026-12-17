// SPDX-License-Identifier: MIT
// Extracts a .zip from the SD card or a USB drive into a new folder named after it, or, when every entry already sits in
// one top-level folder, into that folder: stored and deflated entries only, no encryption,
// no ZIP64, every entry's CRC-32 checked -- the subset tools/lib/zip.mjs reads. The inflater decodes the way
// zlib's contrib/puff does, one bit at a time with no lookup tables, so its tables fit in a few hundred bytes.
// Every name and header is checked, and the new folder looked up on the drive, in a pass that writes nothing, before
// the first write; a failure after that removes what the extraction made.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ARDUINO
#include <avr/pgmspace.h>
#else
#define FLASHMEM
#define PROGMEM
#define PSTR(s) (s)
#endif

#define UNZIP_WINDOW     32768u   // deflate's largest back-reference
#define UNZIP_IN_SIZE    512u
#define UNZIP_MAX_BITS   15
#define UNZIP_MAX_LCODES 286
#define UNZIP_MAX_DCODES 30
#define UNZIP_FIX_LCODES 288
#define UNZIP_ERROR_SIZE 80
#define UNZIP_MAX_NAME   255

// Sizes of the fixed records (APPNOTE.TXT 4.3.7, 4.3.12, 4.3.16)
#define UNZIP_LOCAL_LEN  30u
#define UNZIP_CENTRAL_LEN 46u
#define UNZIP_EOCD_LEN   22u
#define UNZIP_MAX_COMMENT 65535u

enum UnzipKind { UnzipNothing, UnzipFile, UnzipFolder };

// What extraction needs from the drive. Paths are relative to the destination folder and use '/'.
struct UnzipIO
{
   void *Ctx;
   bool (*Read)(void *Ctx, uint32_t Offset, uint8_t *Buf, uint32_t Len);  // from the .zip
   enum UnzipKind (*Kind)(void *Ctx, const char *Path);  // what is at Path now
   bool (*MakeDir)(void *Ctx, const char *Path);   // a new folder
   bool (*Create)(void *Ctx, const char *Path);    // a new file; false if anything is there already
   bool (*Write)(void *Ctx, const uint8_t *Buf, uint32_t Len);
   bool (*Close)(void *Ctx);                       // the file Create opened; false if it did not reach the drive
   bool (*Remove)(void *Ctx, const char *Path, bool IsDir);  // undoes MakeDir or Create
};

// What the write pass made, newest first, so a failure can remove it in the order that empties each folder first
struct UnzipMade
{
   struct UnzipMade *Next;
   bool IsDir;
   char Name[];
};

struct UnzipHuffman { int16_t Count[UNZIP_MAX_BITS + 1]; int16_t *Symbol; };

// Too big for the stack: the caller allocates it, on the firmware from the RAM2 heap, and only while extracting
struct UnzipWork
{
   uint8_t Window[UNZIP_WINDOW];
   uint8_t In[UNZIP_IN_SIZE];
   char Dest[UNZIP_MAX_NAME + 1];               // the folder the zip extracts into
   char Name[UNZIP_MAX_NAME + 1 + UNZIP_MAX_NAME + 1];  // "Dest/" when PrefixLen is set, then the entry's name
   uint32_t PrefixLen, Longest;
   bool Wrapped;  // every entry sits under one top-level folder, so Dest is that folder and nothing is prefixed
   int16_t Lengths[UNZIP_MAX_LCODES + UNZIP_MAX_DCODES];
   int16_t LenSym[UNZIP_FIX_LCODES], DistSym[UNZIP_MAX_DCODES];
   struct UnzipHuffman LenCode, DistCode;

   // the entry being inflated
   const struct UnzipIO *IO;
   uint32_t InAt, InLeft, InPos, InLen;   // .zip offset of the next refill, bytes not yet refilled, buffer cursor
   uint32_t BitBuf, BitCnt;
   uint32_t Out, OutLimit, WinPos, Crc;
   bool Failed;        // the archive ran out or could not be read
   bool WriteFailed;   // the drive refused a write
   struct UnzipMade *Made;
};

// Left: what a failed extraction made and could not remove again
struct UnzipSummary { uint32_t Files, Folders, Bytes, Left; };

FLASHMEM static void UnzipFail(char *Error, const char *Fmt, const char *Name)
{
   snprintf(Error, UNZIP_ERROR_SIZE, Fmt, Name);
}

FLASHMEM static uint16_t UnzipU16(const uint8_t *p) { return p[0] | p[1] << 8; }
FLASHMEM static uint32_t UnzipU32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static const uint32_t UnzipCrcNibble[16] PROGMEM =
{
   0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
   0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c,
};

FLASHMEM static uint32_t UnzipCrc(uint32_t Crc, const uint8_t *Buf, uint32_t Len)
{
   Crc = ~Crc;
   while (Len--)
   {
      Crc ^= *Buf++;
      Crc = (Crc >> 4) ^ UnzipCrcNibble[Crc & 15];
      Crc = (Crc >> 4) ^ UnzipCrcNibble[Crc & 15];
   }
   return ~Crc;
}

// ---- inflate (RFC 1951) ----

FLASHMEM static int UnzipByte(struct UnzipWork *W)
{
   if (W->InPos == W->InLen)
   {
      const uint32_t Len = W->InLeft < UNZIP_IN_SIZE ? W->InLeft : UNZIP_IN_SIZE;
      if (!Len || !W->IO->Read(W->IO->Ctx, W->InAt, W->In, Len))
      {
         W->Failed = true;
         return 0;
      }
      W->InAt += Len;
      W->InLeft -= Len;
      W->InPos = 0;
      W->InLen = Len;
   }
   return W->In[W->InPos++];
}

// After a failure every read returns zeros: the callers check Failed once per symbol, before it can matter
FLASHMEM static uint32_t UnzipBits(struct UnzipWork *W, uint32_t Need)
{
   uint32_t Val = W->BitBuf;
   while (W->BitCnt < Need)
   {
      if (W->Failed) return 0;
      Val |= (uint32_t)UnzipByte(W) << W->BitCnt;
      W->BitCnt += 8;
   }
   W->BitBuf = Val >> Need;
   W->BitCnt -= Need;
   return Val & ((1u << Need) - 1);
}

FLASHMEM static bool UnzipFlush(struct UnzipWork *W)
{
   if (!W->WinPos) return true;
   W->Crc = UnzipCrc(W->Crc, W->Window, W->WinPos);
   if (!W->IO->Write(W->IO->Ctx, W->Window, W->WinPos)) W->WriteFailed = true;
   W->WinPos = 0;
   return !W->WriteFailed;
}

// Flushes as the window fills, so the window always holds the last 32 KB written, or all of it
FLASHMEM static bool UnzipPut(struct UnzipWork *W, uint8_t Byte)
{
   if (W->Out == W->OutLimit) return false;  // more than the central directory said
   W->Window[W->WinPos++] = Byte;
   W->Out++;
   return W->WinPos < UNZIP_WINDOW || UnzipFlush(W);
}

FLASHMEM static int UnzipDecode(struct UnzipWork *W, const struct UnzipHuffman *H)
{
   int Code = 0, First = 0, Index = 0;
   for (int Len = 1; Len <= UNZIP_MAX_BITS; Len++)
   {
      Code |= UnzipBits(W, 1);
      const int Count = H->Count[Len];
      if (Code - Count < First) return H->Symbol[Index + (Code - First)];
      Index += Count;
      First = (First + Count) << 1;
      Code <<= 1;
   }
   return -1;
}

// 0 for a complete code, >0 for an incomplete one, <0 for an over-subscribed one
FLASHMEM static int UnzipConstruct(struct UnzipHuffman *H, const int16_t *Length, int N)
{
   int16_t Offs[UNZIP_MAX_BITS + 1];
   for (int Len = 0; Len <= UNZIP_MAX_BITS; Len++) H->Count[Len] = 0;
   for (int Sym = 0; Sym < N; Sym++) H->Count[Length[Sym]]++;
   if (H->Count[0] == N) return 0;
   int Left = 1;
   for (int Len = 1; Len <= UNZIP_MAX_BITS; Len++)
   {
      Left = (Left << 1) - H->Count[Len];
      if (Left < 0) return Left;
   }
   Offs[1] = 0;
   for (int Len = 1; Len < UNZIP_MAX_BITS; Len++) Offs[Len + 1] = Offs[Len] + H->Count[Len];
   for (int Sym = 0; Sym < N; Sym++) if (Length[Sym]) H->Symbol[Offs[Length[Sym]]++] = Sym;
   return Left;
}

static const uint16_t UnzipLenBase[29] PROGMEM =
   { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const uint8_t UnzipLenExtra[29] PROGMEM =
   { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const uint16_t UnzipDistBase[30] PROGMEM =
   { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073,
     4097, 6145, 8193, 12289, 16385, 24577 };
static const uint8_t UnzipDistExtra[30] PROGMEM =
   { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
static const uint8_t UnzipOrder[19] PROGMEM = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };

FLASHMEM static bool UnzipCodes(struct UnzipWork *W)
{
   for (;;)
   {
      int Sym = UnzipDecode(W, &W->LenCode);
      if (W->Failed || Sym < 0) return false;
      if (Sym < 256)
      {
         if (!UnzipPut(W, Sym)) return false;
         continue;
      }
      if (Sym == 256) return true;
      Sym -= 257;
      if (Sym >= 29) return false;
      uint32_t Len = UnzipLenBase[Sym] + UnzipBits(W, UnzipLenExtra[Sym]);
      Sym = UnzipDecode(W, &W->DistCode);
      if (W->Failed || Sym < 0) return false;  // the distance code holds 30 symbols at most, so no check above them
      const uint32_t Dist = UnzipDistBase[Sym] + UnzipBits(W, UnzipDistExtra[Sym]);
      if (W->Failed || Dist > W->Out) return false;
      while (Len--)
         if (!UnzipPut(W, W->Window[(W->WinPos - Dist) & (UNZIP_WINDOW - 1)])) return false;
   }
}

FLASHMEM static bool UnzipStored(struct UnzipWork *W)
{
   W->BitBuf = W->BitCnt = 0;  // to the byte boundary
   const uint32_t Len = UnzipBits(W, 16);
   if (UnzipBits(W, 16) != (~Len & 0xffff) || W->Failed) return false;
   for (uint32_t i = 0; i < Len; i++)
   {
      const uint8_t Byte = UnzipByte(W);
      if (W->Failed || !UnzipPut(W, Byte)) return false;
   }
   return true;
}

FLASHMEM static bool UnzipFixed(struct UnzipWork *W)
{
   int Sym = 0;
   for (; Sym < 144; Sym++) W->Lengths[Sym] = 8;
   for (; Sym < 256; Sym++) W->Lengths[Sym] = 9;
   for (; Sym < 280; Sym++) W->Lengths[Sym] = 7;
   for (; Sym < UNZIP_FIX_LCODES; Sym++) W->Lengths[Sym] = 8;
   UnzipConstruct(&W->LenCode, W->Lengths, UNZIP_FIX_LCODES);
   for (Sym = 0; Sym < UNZIP_MAX_DCODES; Sym++) W->Lengths[Sym] = 5;
   UnzipConstruct(&W->DistCode, W->Lengths, UNZIP_MAX_DCODES);
   return UnzipCodes(W);
}

FLASHMEM static bool UnzipDynamic(struct UnzipWork *W)
{
   const int NLen = UnzipBits(W, 5) + 257, NDist = UnzipBits(W, 5) + 1, NCode = UnzipBits(W, 4) + 4;
   if (W->Failed || NLen > UNZIP_MAX_LCODES || NDist > UNZIP_MAX_DCODES) return false;
   int Index = 0;
   for (; Index < NCode; Index++) W->Lengths[UnzipOrder[Index]] = UnzipBits(W, 3);
   for (; Index < 19; Index++) W->Lengths[UnzipOrder[Index]] = 0;
   if (W->Failed || UnzipConstruct(&W->LenCode, W->Lengths, 19) != 0) return false;

   for (Index = 0; Index < NLen + NDist; )
   {
      int Sym = UnzipDecode(W, &W->LenCode);
      if (W->Failed || Sym < 0) return false;
      if (Sym < 16)
      {
         W->Lengths[Index++] = Sym;
         continue;
      }
      int16_t Len = 0;
      if (Sym == 16)
      {
         if (!Index) return false;
         Len = W->Lengths[Index - 1];
         Sym = 3 + UnzipBits(W, 2);
      }
      else if (Sym == 17) Sym = 3 + UnzipBits(W, 3);
      else Sym = 11 + UnzipBits(W, 7);
      if (W->Failed || Index + Sym > NLen + NDist) return false;
      while (Sym--) W->Lengths[Index++] = Len;
   }
   if (!W->Lengths[256]) return false;  // no end-of-block code

   // An incomplete code is allowed only as a single code of one bit
   int Err = UnzipConstruct(&W->LenCode, W->Lengths, NLen);
   if (Err && (Err < 0 || NLen != W->LenCode.Count[0] + W->LenCode.Count[1])) return false;
   Err = UnzipConstruct(&W->DistCode, W->Lengths + NLen, NDist);
   if (Err && (Err < 0 || NDist != W->DistCode.Count[0] + W->DistCode.Count[1])) return false;
   return UnzipCodes(W);
}

// Writes the entry through IO->Write; true only if it is exactly Size bytes with the given CRC-32.
// WriteFailed tells a drive that refused a write from a damaged archive.
FLASHMEM static bool UnzipInflateEntry(struct UnzipWork *W, const struct UnzipIO *IO, uint32_t DataAt,
                                       uint32_t Packed, uint32_t Size, uint32_t Crc, bool Deflated)
{
   W->IO = IO;
   W->InAt = DataAt;
   W->InLeft = Packed;
   W->InPos = W->InLen = 0;
   W->BitBuf = W->BitCnt = 0;
   W->Out = W->WinPos = W->Crc = 0;
   W->OutLimit = Size;
   W->Failed = W->WriteFailed = false;
   W->LenCode.Symbol = W->LenSym;
   W->DistCode.Symbol = W->DistSym;

   bool Ok = true;
   if (!Deflated)
      while (Ok && W->Out < Size)
      {
         const uint8_t Byte = UnzipByte(W);
         Ok = !W->Failed && UnzipPut(W, Byte);
      }
   else
   {
      uint32_t Last;
      do
      {
         Last = UnzipBits(W, 1);
         const uint32_t Type = UnzipBits(W, 2);
         Ok = !W->Failed && (Type == 0 ? UnzipStored(W) : Type == 1 ? UnzipFixed(W) : Type == 2 && UnzipDynamic(W));
      } while (Ok && !Last);
   }
   return Ok && UnzipFlush(W) && W->Out == Size && W->Crc == Crc;
}

// ---- the archive ----

// A name that lands inside the destination folder and that FAT can hold. '\' (some Windows tools) becomes '/'.
FLASHMEM static bool UnzipSafeName(char *Name)
{
   if (!Name[0] || Name[0] == '/' || Name[0] == '\\') return false;
   const char *Part = Name;
   for (char *p = Name; ; p++)
   {
      if (*p == '\\') *p = '/';
      if (*p == '/' || !*p)
      {
         const size_t Len = p - Part;
         if (Len == 0 && *p) return false;  // "a//b"
         if ((Len == 1 && Part[0] == '.') || (Len == 2 && Part[0] == '.' && Part[1] == '.')) return false;
         if (!*p) return true;
         Part = p + 1;
         continue;
      }
      if ((uint8_t)*p < 0x20 || strchr("<>:\"|?*", *p)) return false;
   }
}

// macOS Finder adds its resource forks under __MACOSX/; they are no use on a C64
FLASHMEM static bool UnzipSkipped(const char *Name)
{
   return strncmp(Name, "__MACOSX/", 9) == 0;
}

FLASHMEM static bool UnzipFindEnd(struct UnzipWork *W, const struct UnzipIO *IO, uint32_t ZipSize, uint32_t *EndAt)
{
   if (ZipSize < UNZIP_EOCD_LEN) return false;
   const uint32_t Lowest = ZipSize - UNZIP_EOCD_LEN > UNZIP_MAX_COMMENT ? ZipSize - UNZIP_EOCD_LEN - UNZIP_MAX_COMMENT : 0;
   uint32_t Top = ZipSize;  // the chunk covers [Top - Len, Top)
   while (Top > Lowest)
   {
      const uint32_t Len = Top - Lowest < UNZIP_IN_SIZE ? Top - Lowest : UNZIP_IN_SIZE;
      if (!IO->Read(IO->Ctx, Top - Len, W->In, Len)) return false;
      for (int32_t i = (int32_t)Len - 4; i >= 0; i--)
      {
         const uint32_t At = Top - Len + i;
         if (At + UNZIP_EOCD_LEN > ZipSize || UnzipU32(W->In + i) != 0x06054b50) continue;
         uint8_t Rec[UNZIP_EOCD_LEN];
         if (!IO->Read(IO->Ctx, At, Rec, sizeof Rec)) return false;
         if (At + UNZIP_EOCD_LEN + UnzipU16(Rec + 20) != ZipSize) continue;  // a signature inside the comment
         *EndAt = At;
         return true;
      }
      if (Top - Len == Lowest) break;
      Top -= Len - 3;  // overlap so a signature across chunks is still seen
   }
   return false;
}

// Logged before it is made, so nothing made goes unlogged; Unlog drops the entry when making it failed
FLASHMEM static bool UnzipLog(struct UnzipWork *W, const char *Name, bool IsDir)
{
   struct UnzipMade *M = (struct UnzipMade *)malloc(sizeof *M + strlen(Name) + 1);
   if (!M) return false;
   M->Next = W->Made;
   M->IsDir = IsDir;
   strcpy(M->Name, Name);
   W->Made = M;
   return true;
}

FLASHMEM static void UnzipUnlog(struct UnzipWork *W)
{
   struct UnzipMade *M = W->Made;
   W->Made = M->Next;
   free(M);
}

// Removes what the log holds when Undo is set, and frees the log; returns how many it could not remove
FLASHMEM static uint32_t UnzipEndLog(struct UnzipWork *W, const struct UnzipIO *IO, bool Undo)
{
   uint32_t Left = 0;
   while (W->Made)
   {
      if (Undo && !IO->Remove(IO->Ctx, W->Made->Name, W->Made->IsDir)) Left++;
      UnzipUnlog(W);
   }
   return Left;
}

// Makes each folder Name lives in, and Name itself if it ends in '/'
FLASHMEM static bool UnzipMakeFolders(struct UnzipWork *W, const struct UnzipIO *IO, char *Error)
{
   for (char *Slash = strchr(W->Name, '/'); Slash; Slash = strchr(Slash + 1, '/'))
   {
      *Slash = 0;
      const enum UnzipKind Kind = IO->Kind(IO->Ctx, W->Name);
      bool Ok = Kind == UnzipFolder;
      if (Kind == UnzipNothing)
      {
         if (!UnzipLog(W, W->Name, true))
         {
            *Slash = '/';
            UnzipFail(Error, PSTR("Not enough memory"), "");
            return false;
         }
         Ok = IO->MakeDir(IO->Ctx, W->Name);
         if (!Ok) UnzipUnlog(W);
      }
      if (!Ok) UnzipFail(Error, PSTR("Can't make folder: %.40s"), W->Name);
      *Slash = '/';
      if (!Ok) return false;
   }
   return true;
}

// One pass over the central directory: with Extract false it only checks, writing nothing; with Extract true it writes.
FLASHMEM static bool UnzipWalk(struct UnzipWork *W, const struct UnzipIO *IO, uint32_t ZipSize, uint32_t MaxName,
                               bool Extract, struct UnzipSummary *Sum, char *Error)
{
   uint32_t EndAt;
   uint8_t Rec[UNZIP_CENTRAL_LEN];
   memset(Sum, 0, sizeof *Sum);
   if (!UnzipFindEnd(W, IO, ZipSize, &EndAt) || !IO->Read(IO->Ctx, EndAt, Rec, UNZIP_EOCD_LEN))
   {
      UnzipFail(Error, PSTR("Not a zip file"), "");
      return false;
   }
   const uint32_t Entries = UnzipU16(Rec + 10), DirSize = UnzipU32(Rec + 12), DirAt = UnzipU32(Rec + 16);
   if (UnzipU16(Rec + 4) || UnzipU16(Rec + 6) || UnzipU16(Rec + 8) != Entries)
   {
      UnzipFail(Error, PSTR("Multi-part zips not supported"), "");
      return false;
   }
   if (Entries == 0xffff || DirSize == 0xffffffff || DirAt == 0xffffffff)
   {
      UnzipFail(Error, PSTR("ZIP64 not supported"), "");
      return false;
   }
   if (DirAt > EndAt || DirSize > EndAt - DirAt)
   {
      UnzipFail(Error, PSTR("Damaged zip directory"), "");
      return false;
   }

   char *const Name = W->Name + W->PrefixLen;
   uint32_t At = DirAt;
   for (uint32_t Entry = 0; Entry < Entries; Entry++)
   {
      if (DirAt + DirSize - At < UNZIP_CENTRAL_LEN || !IO->Read(IO->Ctx, At, Rec, UNZIP_CENTRAL_LEN) ||
          UnzipU32(Rec) != 0x02014b50)
      {
         UnzipFail(Error, PSTR("Damaged zip directory"), "");
         return false;
      }
      const uint16_t Flags = UnzipU16(Rec + 8), Method = UnzipU16(Rec + 10);
      const uint32_t Crc = UnzipU32(Rec + 16), Packed = UnzipU32(Rec + 20), Size = UnzipU32(Rec + 24);
      const uint32_t NameLen = UnzipU16(Rec + 28);
      const uint32_t RecLen = UNZIP_CENTRAL_LEN + NameLen + UnzipU16(Rec + 30) + UnzipU16(Rec + 32);
      const uint32_t LocalAt = UnzipU32(Rec + 42);
      if (RecLen > DirAt + DirSize - At)
      {
         UnzipFail(Error, PSTR("Damaged zip directory"), "");
         return false;
      }
      if (NameLen > UNZIP_MAX_NAME || !IO->Read(IO->Ctx, At + UNZIP_CENTRAL_LEN, (uint8_t *)Name, NameLen))
      {
         UnzipFail(Error, PSTR("Name too long in zip"), "");
         return false;
      }
      Name[NameLen] = 0;
      At += RecLen;
      if (memchr(Name, 0, NameLen) || !UnzipSafeName(Name))
      {
         UnzipFail(Error, PSTR("Unsafe name: %.40s"), Name);
         return false;
      }
      if (UnzipSkipped(Name)) continue;
      if (W->PrefixLen + NameLen > MaxName)
      {
         UnzipFail(Error, PSTR("Path too long: %.40s"), W->Name);
         return false;
      }
      const bool IsDir = Name[NameLen - 1] == '/';
      if (Flags & 0x41)
      {
         UnzipFail(Error, PSTR("Encrypted: %.40s"), W->Name);
         return false;
      }
      if ((Method != 0 && Method != 8) || (Method == 0 && Packed != Size) || (IsDir && Size))
      {
         UnzipFail(Error, PSTR("Unsupported entry: %.40s"), W->Name);
         return false;
      }
      if (Packed == 0xffffffff || Size == 0xffffffff || LocalAt == 0xffffffff)
      {
         UnzipFail(Error, PSTR("ZIP64 not supported"), "");
         return false;
      }

      // The data starts after the local header, whose name and extra field can differ in length from the central one's
      uint8_t Local[UNZIP_LOCAL_LEN];
      if (LocalAt > DirAt || DirAt - LocalAt < UNZIP_LOCAL_LEN || !IO->Read(IO->Ctx, LocalAt, Local, UNZIP_LOCAL_LEN) ||
          UnzipU32(Local) != 0x04034b50)
      {
         UnzipFail(Error, PSTR("Damaged entry: %.40s"), W->Name);
         return false;
      }
      const uint32_t DataAt = LocalAt + UNZIP_LOCAL_LEN + UnzipU16(Local + 26) + UnzipU16(Local + 28);
      if (DataAt > DirAt || Packed > DirAt - DataAt)
      {
         UnzipFail(Error, PSTR("Damaged entry: %.40s"), W->Name);
         return false;
      }

      if (IsDir) Sum->Folders++;
      else
      {
         Sum->Files++;
         if (Size > 0xffffffff - Sum->Bytes)
         {
            UnzipFail(Error, PSTR("Too big to extract"), "");
            return false;
         }
         Sum->Bytes += Size;
      }
      if (!Extract)
      {
         const char *Slash = strchr(Name, '/');
         const size_t TopLen = Slash ? (size_t)(Slash - Name) : 0;
         if (Sum->Files + Sum->Folders == 1)
         {
            W->Wrapped = Slash != NULL;
            memcpy(W->Dest, Name, TopLen);
            W->Dest[TopLen] = 0;
         }
         else if (W->Wrapped && (TopLen != strlen(W->Dest) || memcmp(Name, W->Dest, TopLen) != 0)) W->Wrapped = false;
         if (NameLen > W->Longest) W->Longest = NameLen;
         continue;
      }

      // Folders an entry lives in need no entry of their own
      if (!UnzipMakeFolders(W, IO, Error)) return false;
      if (IsDir) continue;
      if (!UnzipLog(W, W->Name, false))
      {
         UnzipFail(Error, PSTR("Not enough memory"), "");
         return false;
      }
      if (!IO->Create(IO->Ctx, W->Name))
      {
         UnzipUnlog(W);
         UnzipFail(Error, PSTR("Can't create: %.40s"), W->Name);
         return false;
      }
      const bool Ok = UnzipInflateEntry(W, IO, DataAt, Packed, Size, Crc, Method == 8);
      if (!IO->Close(IO->Ctx) || W->WriteFailed)
      {
         UnzipFail(Error, PSTR("Write failed: %.40s"), W->Name);
         return false;
      }
      if (!Ok)
      {
         UnzipFail(Error, PSTR("Damaged data: %.40s"), W->Name);
         return false;
      }
   }
   return true;
}

// Checks every entry, picks W->Dest, and checks it is not on the drive yet; writes nothing. ZipName is the zip's own
// name, ending in ".zip"; MaxName is the longest path, relative to the zip's folder, the drive can take.
FLASHMEM static bool UnzipCheck(struct UnzipWork *W, const struct UnzipIO *IO, uint32_t ZipSize, uint32_t MaxName,
                                const char *ZipName, struct UnzipSummary *Sum, char *Error)
{
   W->PrefixLen = W->Longest = 0;
   W->Wrapped = false;
   if (!UnzipWalk(W, IO, ZipSize, MaxName, false, Sum, Error)) return false;
   if (!W->Wrapped)
   {
      snprintf(W->Dest, sizeof W->Dest, "%.*s", (int)strlen(ZipName) - 4, ZipName);
      W->PrefixLen = strlen(W->Dest) + 1;
      if (W->PrefixLen + W->Longest > MaxName)
      {
         UnzipFail(Error, PSTR("Path too long: %.40s/"), W->Dest);
         return false;
      }
   }
   if (IO->Kind(IO->Ctx, W->Dest) != UnzipNothing)
   {
      UnzipFail(Error, PSTR("Already exists: %.40s"), W->Dest);
      return false;
   }
   return true;
}

// Writes every entry, after UnzipCheck passed. On false, Error says why, and what was made is removed again;
// Sum->Left counts what could not be.
FLASHMEM static bool UnzipWrite(struct UnzipWork *W, const struct UnzipIO *IO, uint32_t ZipSize, uint32_t MaxName,
                                struct UnzipSummary *Sum, char *Error)
{
   W->Made = NULL;
   bool Ok = true;
   if (W->PrefixLen)
   {
      // Made here, not as the first entry's folder, so a zip with nothing to extract still gets it
      memcpy(W->Name, W->Dest, W->PrefixLen - 1);
      W->Name[W->PrefixLen - 1] = '/';
      W->Name[W->PrefixLen] = 0;
      Ok = UnzipMakeFolders(W, IO, Error);
   }
   if (Ok) Ok = UnzipWalk(W, IO, ZipSize, MaxName, true, Sum, Error);
   Sum->Left = UnzipEndLog(W, IO, !Ok);
   return Ok;
}

// The length of the folder ZipPath is in, where its new folder goes ("/a.zip" gives 0); -1 if it does not end in
// ".zip" after a name. The menu's path to a file is cut short when the folder and the name together are too
// long for it, and a cut path no longer ends in the extension its item type was read from.
FLASHMEM static long UnzipFolderOf(const char *ZipPath)
{
   const size_t Len = strlen(ZipPath);
   if (Len < 5 || ZipPath[Len - 5] == '/') return -1;
   const char *Ext = ZipPath + Len - 4;
   if (Ext[0] != '.' || (Ext[1] | 0x20) != 'z' || (Ext[2] | 0x20) != 'i' || (Ext[3] | 0x20) != 'p') return -1;
   const char *Slash = strrchr(ZipPath, '/');
   return Slash ? Slash - ZipPath : -1;
}

#ifdef ARDUINO
// The firmware's side, in Unzip.ino. Declared here so the sketch's generated prototypes can name it.
struct UnzipDrive
{
   FS *Fs;
   File Zip, Out;
   char Path[MaxNamePathLength];  // the zip's folder, then a path inside it
   size_t RootLen;
};
#endif
