// SPDX-License-Identifier: MIT
// file_ops_harness ROOT count PATH          prints "files=<n> folders=<n> capped=<0|1>"
// file_ops_harness ROOT delete PATH         prints "files=<n> folders=<n>" of what went
// file_ops_harness ROOT rename FOLDER OLD NEW
//                                           prints "done" or "unchanged"
// file_ops_harness ROOT move FROM TO         the remote rename: prints "done"
// file_ops_harness ROOT deletefolder PATH    the remote folder delete: prints "changed=<0|1>"
// file_ops_harness type START HEX...        feeds GETIN keys (hex) to the name editor, which starts with START;
//                                           prints each key's echo as hex, then the name in brackets
// file_ops_harness nameok NAME              prints "ok"
// Paths are drive paths, as the firmware gives them ("/games"), under ROOT. A refusal prints its message on stderr
// and exits 1, after the counts for delete. FAIL_REMOVE=<path> makes removing that path fail, FAIL_RENAME=<n> makes
// the n'th rename (1-based) fail, and FAIL_SCAN=<path> makes reading that folder fail.
#define _DEFAULT_SOURCE
#include <dirent.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../FileOps/FileOps.h"

struct Drive
{
   const char *Root;
   char Full[8192];
   int Renames;
};

static const char *Join(struct Drive *D, const char *Path)
{
   snprintf(D->Full, sizeof D->Full, "%s%s", D->Root, Path);
   // SdFat takes a path with a slash at its end
   for (size_t Len = strlen(D->Full); Len > 1 && D->Full[Len - 1] == '/'; Len--) D->Full[Len - 1] = 0;
   return D->Full;
}

static bool Scan(void *Ctx, const char *Dir, bool (*Each)(void *Arg, const char *Name, bool IsDir), void *Arg)
{
   struct Drive *D = (struct Drive *)Ctx;
   const char *Fail = getenv("FAIL_SCAN");
   if (Fail && strcmp(Fail, Dir) == 0) return false;
   char Full[8192];
   snprintf(Full, sizeof Full, "%s", Join(D, Dir));
   DIR *Handle = opendir(Full);
   if (!Handle) return false;
   struct dirent *Entry;
   while ((Entry = readdir(Handle)) != NULL)
   {
      char Child[8192 + 256];
      snprintf(Child, sizeof Child, "%s/%s", Full, Entry->d_name);
      struct stat St;
      const bool IsDir = stat(Child, &St) == 0 && S_ISDIR(St.st_mode);
      if (!Each(Arg, Entry->d_name, IsDir)) break;
   }
   closedir(Handle);
   return true;
}

static bool Remove(void *Ctx, const char *Path, bool IsDir)
{
   const char *Fail = getenv("FAIL_REMOVE");
   if (Fail && strcmp(Fail, Path) == 0) return false;
   const char *Full = Join((struct Drive *)Ctx, Path);
   return (IsDir ? rmdir(Full) : unlink(Full)) == 0;
}

// FAT matches names without case, so these do too: is Name, in any case, in the folder that Path is in
static bool Taken(struct Drive *D, const char *Path)
{
   char Folder[8192];
   snprintf(Folder, sizeof Folder, "%s", Join(D, Path));
   char *Slash = strrchr(Folder, '/');
   char Name[256];
   snprintf(Name, sizeof Name, "%s", Slash + 1);
   *Slash = 0;
   DIR *Handle = opendir(Folder[0] ? Folder : "/");
   if (!Handle) return false;
   struct dirent *Entry;
   bool Found = false;
   while ((Entry = readdir(Handle)) != NULL) if (strcasecmp(Entry->d_name, Name) == 0) Found = true;
   closedir(Handle);
   return Found;
}

static bool Exists(void *Ctx, const char *Path)
{
   return Taken((struct Drive *)Ctx, Path);
}

// FAT's rename: refuses a target that is there, matching names without case, as SdFat does
static bool Rename(void *Ctx, const char *From, const char *To)
{
   struct Drive *D = (struct Drive *)Ctx;
   D->Renames++;
   const char *Fail = getenv("FAIL_RENAME");
   if (Fail && atoi(Fail) == D->Renames) return false;

   if (Taken(D, To)) return false;

   char FromFull[8192];
   snprintf(FromFull, sizeof FromFull, "%s", Join(D, From));
   return rename(FromFull, Join(D, To)) == 0;
}

int main(int argc, char **argv)
{
   char Error[FILEOPS_ERROR_SIZE];
   if (argc >= 3 && strcmp(argv[1], "type") == 0)
   {
      char Typed[FILEOPS_MAX_TYPED + 1];
      FileOpsStartTyping(Typed, argv[2]);
      for (int i = 3; i < argc; i++) printf("%02x ", FileOpsTypeKey(Typed, (uint8_t)strtoul(argv[i], NULL, 16)));
      printf("[%s]\n", Typed);
      return 0;
   }
   if (argc == 3 && strcmp(argv[1], "size") == 0)
   {
      char Bytes[FILEOPS_SIZE_TEXT], Blocks[FILEOPS_SIZE_TEXT];
      FileOpsBytesText(Bytes, strtoull(argv[2], NULL, 10));
      FileOpsBlocksText(Blocks, strtoull(argv[2], NULL, 10));
      printf("%s|%s\n", Bytes, Blocks);
      return 0;
   }
   if (argc == 3 && strcmp(argv[1], "typeword") == 0)
   {
      printf("%s\n", FileOpsTypeWord((uint8_t)atoi(argv[2])));
      return 0;
   }
   if (argc == 8 && strcmp(argv[1], "time") == 0)
   {
      char Out[FILEOPS_TIME_TEXT];
      FileOpsTimeText(Out, atoi(argv[2]), atoi(argv[3]), atoi(argv[4]), atoi(argv[5]), atoi(argv[6]), atoi(argv[7]));
      printf("%s\n", Out);
      return 0;
   }
   if (argc == 3 && strcmp(argv[1], "nameok") == 0)
   {
      if (!FileOpsNameOk(argv[2], Error))
      {
         fprintf(stderr, "%s\n", Error);
         return 1;
      }
      printf("ok\n");
      return 0;
   }
   if (argc < 4)
   {
      fprintf(stderr, "usage: see the top of file_ops_harness.c\n");
      return 2;
   }

   struct Drive D = { argv[1], { 0 }, 0 };
   const struct FileOpsIO IO = { &D, Scan, Remove, Exists, Rename };
   char Path[384];
   uint32_t Files, Folders;

   if (strcmp(argv[2], "count") == 0)
   {
      snprintf(Path, sizeof Path, "%s", argv[3]);
      bool Capped;
      if (!FileOpsCount(&IO, Path, sizeof Path, &Files, &Folders, &Capped, Error))
      {
         fprintf(stderr, "%s\n", Error);
         return 1;
      }
      if (strcmp(Path, argv[3]) != 0) return 3;  // the walk must leave the path as it found it
      printf("files=%u folders=%u capped=%d\n", (unsigned)Files, (unsigned)Folders, Capped);
      return 0;
   }
   if (strcmp(argv[2], "delete") == 0)
   {
      snprintf(Path, sizeof Path, "%s", argv[3]);
      const bool Ok = FileOpsDeleteTree(&IO, Path, sizeof Path, &Files, &Folders, Error);
      printf("files=%u folders=%u\n", (unsigned)Files, (unsigned)Folders);
      if (!Ok)
      {
         fprintf(stderr, "%s\n", Error);
         return 1;
      }
      return 0;
   }
   if (strcmp(argv[2], "rename") == 0 && argc == 6)
   {
      char From[384], To[384];
      switch (FileOpsRename(&IO, argv[3], argv[4], argv[5], From, To, sizeof From, Error))
      {
         case FileOpsRenameDone: printf("done\n"); return 0;
         case FileOpsRenameUnchanged: printf("unchanged\n"); return 0;
         default: fprintf(stderr, "%s\n", Error); return 1;
      }
   }
   if (strcmp(argv[2], "move") == 0 && argc == 5)
   {
      char To[384], Temp[384];
      snprintf(To, sizeof To, "%s", argv[4]);
      if (!FileOpsMove(&IO, argv[3], To, Temp, sizeof Temp, Error))
      {
         fprintf(stderr, "%s\n", Error);
         return 1;
      }
      printf("done\n");
      return 0;
   }
   if (strcmp(argv[2], "deletefolder") == 0)
   {
      bool Changed;
      snprintf(Path, sizeof Path, "%s", argv[3]);
      const bool Ok = FileOpsDeleteFolder(&IO, Path, sizeof Path, &Changed, Error);
      printf("changed=%d\n", Changed);
      if (!Ok) fprintf(stderr, "%s\n", Error);
      return !Ok;
   }
   fprintf(stderr, "usage: see the top of file_ops_harness.c\n");
   return 2;
}
