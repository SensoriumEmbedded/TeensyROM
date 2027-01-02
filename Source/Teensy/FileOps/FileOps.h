// SPDX-License-Identifier: MIT
// Folder delete and file or folder rename for the menu's INST/DEL and Shift+N keys, and for the remote
// RenameItem and DeleteFolder commands (FileTransfer.ino), on the SD card or a USB drive. The drive is reached only through the callbacks in struct FileOpsIO, so the host tests run all of
// it against a real directory (tests/file_ops_harness.c) and the firmware against SD or the USB drive
// (StatusFunctions.c).
//
// A folder is deleted with everything in it, depth first: each file as it is found, each folder once it is
// empty, the folder itself last. There is nothing to put back once a file is gone, so a failure partway
// stops at once and says what was removed and what wasn't; the menu counts the contents and asks first.
//
// A rename takes the new name from the menu's one-line editor a key at a time (FileOpsTypeKey), checks it is
// one name FAT can hold, and refuses a name that is already taken rather than replacing it. A rename that only
// changes letter case goes through a temporary name, because FAT finds the target already there.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#ifdef ARDUINO
#include <avr/pgmspace.h>
#else
#ifndef FLASHMEM
#define FLASHMEM
#endif
#ifndef PSTR
#define PSTR(s) (s)
#endif
#ifndef PROGMEM
#define PROGMEM
#endif
#endif

#define FILEOPS_MAX_DEPTH  24     // folders inside the one being deleted; each level holds a directory open
#define FILEOPS_MAX_TYPED  38     // the editor's line, which starts in column 0 and must not wrap
#define FILEOPS_ERROR_SIZE 64
#define FILEOPS_COUNT_CAP  9999u  // counting stops here, so a huge folder doesn't hold up the prompt

struct FileOpsIO
{
   void *Ctx;
   // Calls Each for every entry of Dir, "." and ".." included or not, until Each returns false. False only
   // when Dir can't be read; what Each returned is the walk's business.
   bool (*Scan)(void *Ctx, const char *Dir, bool (*Each)(void *Arg, const char *Name, bool IsDir), void *Arg);
   bool (*Remove)(void *Ctx, const char *Path, bool IsDir);
   bool (*Exists)(void *Ctx, const char *Path);
   bool (*Rename)(void *Ctx, const char *From, const char *To);
};

struct FileOpsWalk
{
   const struct FileOpsIO *IO;
   char *Path;                  // the folder being walked, then each entry in it in turn
   size_t Size;
   uint32_t Depth;
   uint32_t Files, Folders;     // counted, or removed
   uint32_t Cap;                // counting stops here
   bool Delete;
   bool Stopped;                // a failure, or the count reached Cap
   char *Error;                 // set on a failure; NULL when the walk stopped at the cap
};

FLASHMEM static void FileOpsFail(char *Error, const char *Fmt, const char *Name)
{
   snprintf(Error, FILEOPS_ERROR_SIZE, Fmt, Name);
}

FLASHMEM static bool FileOpsWalkDir(struct FileOpsWalk *W);

FLASHMEM static bool FileOpsWalkEntry(void *Arg, const char *Name, bool IsDir)
{
   struct FileOpsWalk *W = (struct FileOpsWalk *)Arg;
   if (strcmp(Name, PSTR(".")) == 0 || strcmp(Name, PSTR("..")) == 0) return true;

   const size_t Len = strlen(W->Path);
   const int Added = snprintf(W->Path + Len, W->Size - Len, PSTR("/%s"), Name);
   if (Added < 0 || (size_t)Added >= W->Size - Len)
   {
      W->Path[Len] = 0;
      FileOpsFail(W->Error, PSTR("Path too long: %.40s"), Name);
      W->Stopped = true;
      return false;
   }

   bool Ok = true;
   if (IsDir)
   {
      if (W->Depth == FILEOPS_MAX_DEPTH)
      {
         FileOpsFail(W->Error, PSTR("Folders nested too deep: %.40s"), Name);
         Ok = false;
      }
      else
      {
         W->Depth++;
         Ok = FileOpsWalkDir(W);
         W->Depth--;
         if (Ok && W->Delete && !W->IO->Remove(W->IO->Ctx, W->Path, true))
         {
            FileOpsFail(W->Error, PSTR("Couldn't remove folder %.40s"), Name);
            Ok = false;
         }
         if (Ok) W->Folders++;
      }
   }
   else if (W->Delete && !W->IO->Remove(W->IO->Ctx, W->Path, false))
   {
      FileOpsFail(W->Error, PSTR("Couldn't remove %.40s"), Name);
      Ok = false;
   }
   else W->Files++;

   W->Path[Len] = 0;
   if (!Ok) W->Stopped = true;
   else if (!W->Delete && W->Files + W->Folders >= W->Cap) W->Stopped = true;
   return !W->Stopped;
}

FLASHMEM static bool FileOpsWalkDir(struct FileOpsWalk *W)
{
   if (!W->IO->Scan(W->IO->Ctx, W->Path, FileOpsWalkEntry, W))
   {
      const char *Slash = strrchr(W->Path, '/');
      FileOpsFail(W->Error, PSTR("Couldn't read folder %.40s"), Slash ? Slash + 1 : W->Path);
      W->Stopped = true;
      return false;
   }
   return !W->Stopped || !W->Error[0];  // stopping at the count's cap is no failure
}

// What is inside Folder, every level down, for the prompt. Capped is set when the count stopped at
// FILEOPS_COUNT_CAP. Path must hold Folder and room for the deepest name under it.
FLASHMEM static bool FileOpsCount(const struct FileOpsIO *IO, char *Path, size_t Size, uint32_t *Files,
                                  uint32_t *Folders, bool *Capped, char *Error)
{
   Error[0] = 0;
   struct FileOpsWalk W = { IO, Path, Size, 0, 0, 0, FILEOPS_COUNT_CAP, false, false, Error };
   const bool Ok = FileOpsWalkDir(&W);
   *Files = W.Files;
   *Folders = W.Folders;
   *Capped = Ok && W.Stopped;
   return Ok;
}

// Removes Folder and everything in it. Files and Folders count what was removed, the top folder not included,
// whether or not it all went; on a failure Error names what stopped it and nothing after it was touched.
FLASHMEM static bool FileOpsDeleteTree(const struct FileOpsIO *IO, char *Path, size_t Size, uint32_t *Files,
                                       uint32_t *Folders, char *Error)
{
   Error[0] = 0;
   struct FileOpsWalk W = { IO, Path, Size, 0, 0, 0, UINT32_MAX, true, false, Error };
   bool Ok = FileOpsWalkDir(&W);
   *Files = W.Files;
   *Folders = W.Folders;
   if (Ok && !IO->Remove(IO->Ctx, Path, true))
   {
      const char *Slash = strrchr(Path, '/');
      FileOpsFail(Error, PSTR("Couldn't remove folder %.40s"), Slash ? Slash + 1 : Path);
      Ok = false;
   }
   return Ok;
}

// ---- rename ----

// A name the menu can rename to: one name, not a path, that FAT can hold and the listing shows. FAT drops a
// trailing dot or space, and the listing hides a name that starts with a dot, so both are refused rather
// than leaving the user to find a different name than the one they typed, or none.
FLASHMEM static bool FileOpsNameOk(const char *Name, char *Error)
{
   const size_t Len = strlen(Name);
   if (Len == 0)
   {
      FileOpsFail(Error, PSTR("No name typed%s"), "");
      return false;
   }
   if (Name[0] == '.')
   {
      FileOpsFail(Error, PSTR("A name starting with . is hidden%s"), "");
      return false;
   }
   if (Name[Len - 1] == '.' || Name[Len - 1] == ' ')
   {
      FileOpsFail(Error, PSTR("A name can't end in a dot or space%s"), "");
      return false;
   }
   for (const char *p = Name; *p; p++)
      if ((uint8_t)*p < 0x20 || (uint8_t)*p > 0x7e || strchr(PSTR("/\\<>:\"|?*"), *p))
      {
         FileOpsFail(Error, PSTR("A name can't hold %s"), "/ \\ < > : \" | ? *");
         return false;
      }
   return true;
}

// The ASCII a key from the C64's GETIN stands for in a name, or 0 for a key that doesn't belong in one.
// The menu runs the lower-case character set: unshifted letters are lower case and shifted ones upper.
// C= @ prints the bottom-line graphic the listing shows for '_', so it types '_'.
FLASHMEM static char FileOpsKeyChar(uint8_t Key)
{
   char Ch;
   if (Key >= 0x41 && Key <= 0x5a) Ch = Key | 0x20;
   else if (Key >= 0xc1 && Key <= 0xda) Ch = Key & 0x7f;
   else if ((Key >= 0x20 && Key <= 0x40) || Key == 0x5b || Key == 0x5d || Key == 0x5e) Ch = Key;
   else if (Key == 0xa4) Ch = '_';
   else return 0;
   return strchr(PSTR("/\\<>:\"|?*"), Ch) ? 0 : Ch;
}

// One key of the menu's name editor, applied to Typed. Returns what the C64 prints for it, its own key or
// DEL, or 0 when the key changes nothing: one the name can't hold, a full line, DEL with nothing to remove.
FLASHMEM static uint8_t FileOpsTypeKey(char *Typed, uint8_t Key)
{
   const size_t Len = strlen(Typed);
   if (Key == 0x14)  // INST/DEL
   {
      if (!Len) return 0;
      Typed[Len - 1] = 0;
      return Key;
   }
   const char Ch = FileOpsKeyChar(Key);
   if (!Ch || Len >= FILEOPS_MAX_TYPED) return 0;
   Typed[Len] = Ch;
   Typed[Len + 1] = 0;
   return Key;
}

// The editor starts with the current name to change, unless it's too long for the line.
FLASHMEM static void FileOpsStartTyping(char *Typed, const char *Current)
{
   if (strlen(Current) <= FILEOPS_MAX_TYPED) strcpy(Typed, Current);
   else Typed[0] = 0;
}

// The info page's size, on two lines: the exact byte count, then the C64-style count of 256-byte blocks it
// fills, both with thousands separators. Out holds at least FILEOPS_SIZE_TEXT bytes.
#define FILEOPS_SIZE_TEXT 40

FLASHMEM static void FileOpsGrouped(char *Out, uint64_t Value)
{
   char Digits[21];
   int Len = 0;
   do
   {
      Digits[Len++] = (char)('0' + Value % 10);
      Value /= 10;
   } while (Value);
   int Pos = 0;
   for (int i = Len - 1; i >= 0; i--)
   {
      Out[Pos++] = Digits[i];
      if (i && i % 3 == 0) Out[Pos++] = ',';
   }
   Out[Pos] = 0;
}

FLASHMEM static void FileOpsBytesText(char *Out, uint64_t Bytes)
{
   char Number[27];  // 20 digits and 6 separators at most
   FileOpsGrouped(Number, Bytes);
   snprintf(Out, FILEOPS_SIZE_TEXT, PSTR("%s byte%s"), Number, Bytes == 1 ? PSTR("") : PSTR("s"));
}

FLASHMEM static void FileOpsBlocksText(char *Out, uint64_t Bytes)
{
   char Number[27];
   const uint64_t Blocks = Bytes / 256 + (Bytes % 256 ? 1 : 0);
   FileOpsGrouped(Number, Blocks);
   snprintf(Out, FILEOPS_SIZE_TEXT, PSTR("(%s block%s)"), Number, Blocks == 1 ? PSTR("") : PSTR("s"));
}

// The type the menu's list shows for an item, as a word for the info page: "Prg file", "Folder", "File".
FLASHMEM static const char *FileOpsTypeWord(uint8_t ItemType)
{
   // 3 letters each, in regItemTypes order from rtD64 (Menu_Regs.h), the same as the C64's TblItemType
   static const char Codes[] PROGMEM = "D64D71D81PrgCrtHexP00SIDKlaArtTxtSeq16k8Hi8Lo128REUTRHGEOZip";
   static char Word[12];
   if (ItemType == 2) return PSTR("Folder");  // rtDirectory
   if (ItemType < 3 || (size_t)(ItemType - 3) * 3 >= sizeof Codes - 1) return PSTR("File");
   memcpy(Word, Codes + (ItemType - 3) * 3, 3);
   strcpy(Word + 3, PSTR(" file"));
   return Word;
}

// A timestamp as the info page shows it. Year is the full year, Month 1-12.
#define FILEOPS_TIME_TEXT 24

FLASHMEM static void FileOpsTimeText(char *Out, unsigned Year, unsigned Month, unsigned Day, unsigned Hour,
                                     unsigned Minute, unsigned Second)
{
   snprintf(Out, FILEOPS_TIME_TEXT, PSTR("%04u-%02u-%02u %02u:%02u:%02u"), Year % 10000, Month % 100, Day % 100,
            Hour % 100, Minute % 100, Second % 100);
}

enum FileOpsRenamed { FileOpsRenameFailed, FileOpsRenameDone, FileOpsRenameUnchanged };

FLASHMEM static bool FileOpsJoin(char *Out, size_t Size, const char *Folder, const char *Name)
{
   const size_t FolderLen = strlen(Folder);
   const bool Root = FolderLen == 0 || (FolderLen == 1 && Folder[0] == '/');
   const int Len = Root ? snprintf(Out, Size, PSTR("/%s"), Name) : snprintf(Out, Size, PSTR("%s/%s"), Folder, Name);
   return Len >= 0 && (size_t)Len < Size;
}

// Renames Folder/OldName to Folder/NewName. Size is the room for each full path; From and To, each Size
// bytes, are the caller's so that none of this lands on a small stack.
FLASHMEM static enum FileOpsRenamed FileOpsRename(const struct FileOpsIO *IO, const char *Folder,
                                                  const char *OldName, const char *NewName, char *From, char *To,
                                                  size_t Size, char *Error)
{
   Error[0] = 0;
   if (!FileOpsNameOk(NewName, Error)) return FileOpsRenameFailed;
   if (strcmp(OldName, NewName) == 0) return FileOpsRenameUnchanged;
   if (!FileOpsJoin(From, Size, Folder, OldName) || !FileOpsJoin(To, Size, Folder, NewName))
   {
      FileOpsFail(Error, PSTR("Path too long%s"), "");
      return FileOpsRenameFailed;
   }

   if (strcasecmp(OldName, NewName) != 0)
   {
      if (IO->Exists(IO->Ctx, To))
      {
         FileOpsFail(Error, PSTR("%.40s is already there"), NewName);
         return FileOpsRenameFailed;
      }
      if (IO->Rename(IO->Ctx, From, To)) return FileOpsRenameDone;
      FileOpsFail(Error, PSTR("Rename failed%s"), "");
      return FileOpsRenameFailed;
   }

   // Letter case only: FAT matches names without case, so the new name already "exists". Go through a
   // temporary name beside it, and put the old one back if the second step fails.
   const size_t ToLen = strlen(To);
   char Suffix[8];
   for (unsigned Try = 0; ; Try++)
   {
      if (Try == 10)
      {
         FileOpsFail(Error, PSTR("Rename failed%s"), "");
         return FileOpsRenameFailed;
      }
      snprintf(Suffix, sizeof Suffix, PSTR(".~tr%u"), Try);
      if (ToLen + strlen(Suffix) >= Size)
      {
         FileOpsFail(Error, PSTR("Path too long%s"), "");
         return FileOpsRenameFailed;
      }
      strcpy(To + ToLen, Suffix);
      if (!IO->Exists(IO->Ctx, To)) break;
   }
   if (!IO->Rename(IO->Ctx, From, To))
   {
      FileOpsFail(Error, PSTR("Rename failed%s"), "");
      return FileOpsRenameFailed;
   }
   strcpy(From, To);  // the temporary path, now the one to move from
   To[ToLen] = 0;     // the new name again
   if (IO->Rename(IO->Ctx, From, To)) return FileOpsRenameDone;

   if (FileOpsJoin(To, Size, Folder, OldName)) IO->Rename(IO->Ctx, From, To);  // put the old name back
   FileOpsFail(Error, PSTR("Rename failed%s"), "");
   return FileOpsRenameFailed;
}

// ---- the remote commands: whole paths from a host ----

// A path that SdFat takes as it is written: at least one name, and none that starts with a space, which SdFat
// skips, so that "/ games" means "/games", or that is nothing but dots and spaces.
FLASHMEM static bool FileOpsPathOk(const char *Path, char *Error)
{
   bool Any = false;
   while (true)
   {
      while (*Path == '/') Path++;
      if (!*Path) break;
      const size_t Len = strcspn(Path, PSTR("/"));
      if (Path[0] == ' ' || strspn(Path, PSTR(". ")) >= Len)
      {
         FileOpsFail(Error, PSTR("A name can't start with a space or be just dots%s"), "");
         return false;
      }
      Any = true;
      Path += Len;
   }
   if (!Any) FileOpsFail(Error, PSTR("Not the drive itself%s"), "");
   return Any;
}

FLASHMEM static bool FileOpsStopScan(void *Arg, const char *Name, bool IsDir)
{
   (void)Arg; (void)Name; (void)IsDir;
   return false;
}

FLASHMEM static bool FileOpsParentExists(const struct FileOpsIO *IO, char *Path)
{
   char *Slash = strrchr(Path, '/');
   if (!Slash || Slash == Path) return true;
   *Slash = 0;
   const bool There = IO->Exists(IO->Ctx, Path);
   *Slash = '/';
   return There;
}

// Renames or moves a file, or a folder with what is in it, on one drive. Never replaces anything, so a change
// of letter case alone takes the host two renames. Size is the room for each path; Temp is the caller's.
//
// SdFat would move a folder into itself, which cuts it off from the drive's tree. Comparing the paths can't
// rule that out, as a folder also answers to its 8.3 name and to any case of its letters. So a folder that
// moves elsewhere is first renamed where it is: if the place it goes to is gone then, that was inside it.
FLASHMEM static bool FileOpsMove(const struct FileOpsIO *IO, const char *From, char *To, char *Temp, size_t Size,
                                 char *Error)
{
   Error[0] = 0;
   if (!FileOpsPathOk(From, Error) || !FileOpsPathOk(To, Error)) return false;
   if (!IO->Exists(IO->Ctx, From)) FileOpsFail(Error, PSTR("File not found%s"), "");
   else if (IO->Exists(IO->Ctx, To)) FileOpsFail(Error, PSTR("File already exists%s"), "");
   else if (!FileOpsParentExists(IO, To)) FileOpsFail(Error, PSTR("No such folder to move to%s"), "");
   if (Error[0]) return false;

   const char *FromName = strrchr(From, '/'), *ToName = strrchr(To, '/');
   const bool SamePlace = FromName && FromName[1] && ToName && FromName - From == ToName - To &&
                          strncmp(From, To, (size_t)(ToName - To)) == 0;
   if (SamePlace || !IO->Scan(IO->Ctx, From, FileOpsStopScan, NULL))
   {
      if (IO->Rename(IO->Ctx, From, To)) return true;
      FileOpsFail(Error, PSTR("Rename failed%s"), "");
      return false;
   }

   size_t Len = strlen(From);
   while (Len > 1 && From[Len - 1] == '/') Len--;
   unsigned Try = 0;
   do
   {
      const int Made = snprintf(Temp, Size, PSTR("%.*s.~tr%u"), (int)Len, From, Try);
      if (Made < 0 || (size_t)Made >= Size)
      {
         FileOpsFail(Error, PSTR("Path too long%s"), "");
         return false;
      }
   } while (IO->Exists(IO->Ctx, Temp) && ++Try < 10);
   if (Try == 10 || !IO->Rename(IO->Ctx, From, Temp))
   {
      FileOpsFail(Error, PSTR("Rename failed%s"), "");
      return false;
   }
   if (!FileOpsParentExists(IO, To)) FileOpsFail(Error, PSTR("Can't move a folder into itself%s"), "");
   else if (IO->Rename(IO->Ctx, Temp, To)) return true;
   else FileOpsFail(Error, PSTR("Rename failed%s"), "");
   if (!IO->Rename(IO->Ctx, Temp, From))
      FileOpsFail(Error, PSTR("Failed, and it is now %.40s"), strrchr(Temp, '/') ? strrchr(Temp, '/') + 1 : Temp);
   return false;
}

// Deletes a folder with everything in it. Path must hold room for the deepest name under it. What the walk
// can't do is found before anything goes, so that check has no cap. Changed: something was removed.
FLASHMEM static bool FileOpsDeleteFolder(const struct FileOpsIO *IO, char *Path, size_t Size, bool *Changed,
                                         char *Error)
{
   *Changed = false;
   Error[0] = 0;
   if (!FileOpsPathOk(Path, Error)) return false;
   struct FileOpsWalk Check = { IO, Path, Size, 0, 0, 0, UINT32_MAX, false, false, Error };
   if (!FileOpsWalkDir(&Check)) return false;
   uint32_t Files, Folders;
   const bool Ok = FileOpsDeleteTree(IO, Path, Size, &Files, &Folders, Error);
   *Changed = Ok || Files + Folders != 0;
   return Ok;
}
