// SPDX-License-Identifier: MIT
// unzip_harness IN.zip OUTDIR [MAXNAME]: checks IN.zip, then extracts it with the firmware's Unzip.h as if it sat in
// OUTDIR, which must exist: into OUTDIR/<IN without .zip>, or the one folder all of it is in. Prints
// "dest=<folder> files=<n> folders=<n> bytes=<n>"; on a refusal prints it on stderr and exits 1, with "check:"
// before it if the check pass refused and nothing was written, and " left=<n>" after it if the undo could not
// remove everything. FAIL_WRITE_AFTER=<n> makes the drive refuse a write once n bytes are written, as a full card
// does. FAIL_MKDIR=<path> makes making that folder fail, FAIL_REMOVE=<path> removing that path, and
// FAIL_ALLOC_AFTER=<n> makes every allocation after the first n fail.
// unzip_harness --folder PATH prints UnzipFolderOf(PATH).
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <string.h>
#include <unistd.h>

static long AllocsLeft = -1;
static void *HarnessMalloc(size_t Size)
{
   if (AllocsLeft == 0) return NULL;
   if (AllocsLeft > 0) AllocsLeft--;
   return malloc(Size);
}
#define malloc HarnessMalloc
#include "../Unzip/Unzip.h"
#undef malloc

struct Drive
{
   FILE *Zip;
   const char *Root;
   FILE *Out;
   long FailAfter, Written;
   char Path[4096];
};

static const char *Join(struct Drive *D, const char *Rel)
{
   snprintf(D->Path, sizeof D->Path, "%s/%s", D->Root, Rel);
   return D->Path;
}

static bool Read(void *Ctx, uint32_t Offset, uint8_t *Buf, uint32_t Len)
{
   struct Drive *D = (struct Drive *)Ctx;
   return fseek(D->Zip, Offset, SEEK_SET) == 0 && fread(Buf, 1, Len, D->Zip) == Len;
}

static enum UnzipKind Kind(void *Ctx, const char *Path)
{
   struct stat St;
   if (stat(Join((struct Drive *)Ctx, Path), &St) != 0) return UnzipNothing;
   return S_ISDIR(St.st_mode) ? UnzipFolder : UnzipFile;
}

static bool MakeDir(void *Ctx, const char *Path)
{
   const char *Fail = getenv("FAIL_MKDIR");
   if (Fail && strcmp(Fail, Path) == 0) return false;
   return mkdir(Join((struct Drive *)Ctx, Path), 0777) == 0;
}

static bool Remove(void *Ctx, const char *Path, bool IsDir)
{
   const char *Fail = getenv("FAIL_REMOVE");
   if (Fail && strcmp(Fail, Path) == 0) return false;
   const char *Full = Join((struct Drive *)Ctx, Path);
   return (IsDir ? rmdir(Full) : unlink(Full)) == 0;
}

static bool Create(void *Ctx, const char *Path)
{
   struct Drive *D = (struct Drive *)Ctx;
   const int Fd = open(Join(D, Path), O_WRONLY | O_CREAT | O_EXCL, 0666);
   return Fd >= 0 && (D->Out = fdopen(Fd, "wb")) != NULL;
}

static bool Write(void *Ctx, const uint8_t *Buf, uint32_t Len)
{
   struct Drive *D = (struct Drive *)Ctx;
   if (D->FailAfter >= 0 && D->Written + (long)Len > D->FailAfter) return false;
   D->Written += Len;
   return fwrite(Buf, 1, Len, D->Out) == Len;
}

static bool Close(void *Ctx)
{
   struct Drive *D = (struct Drive *)Ctx;
   const bool Ok = fclose(D->Out) == 0;
   D->Out = NULL;
   return Ok;
}

static struct UnzipWork Work;

int main(int argc, char **argv)
{
   if (argc == 3 && strcmp(argv[1], "--folder") == 0)
   {
      printf("%ld\n", UnzipFolderOf(argv[2]));
      return 0;
   }
   if (argc < 3)
   {
      fprintf(stderr, "usage: unzip_harness IN.zip OUTDIR [MAXNAME]\n");
      return 2;
   }
   const char *ZipName = strrchr(argv[1], '/') ? strrchr(argv[1], '/') + 1 : argv[1];
   struct Drive D = { fopen(argv[1], "rb"), argv[2], NULL, -1, 0, { 0 } };
   if (!D.Zip) return 2;
   if (getenv("FAIL_WRITE_AFTER")) D.FailAfter = atol(getenv("FAIL_WRITE_AFTER"));
   if (getenv("FAIL_ALLOC_AFTER")) AllocsLeft = atol(getenv("FAIL_ALLOC_AFTER"));
   fseek(D.Zip, 0, SEEK_END);
   const uint32_t Size = ftell(D.Zip);
   const uint32_t MaxName = argc > 3 ? (uint32_t)atol(argv[3]) : UNZIP_MAX_NAME;

   const struct UnzipIO IO = { &D, Read, Kind, MakeDir, Create, Write, Close, Remove };
   struct UnzipSummary Sum;
   char Error[UNZIP_ERROR_SIZE];
   if (!UnzipCheck(&Work, &IO, Size, MaxName, ZipName, &Sum, Error))
   {
      fprintf(stderr, "check: %s\n", Error);
      return 1;
   }
   if (!UnzipWrite(&Work, &IO, Size, MaxName, &Sum, Error))
   {
      fprintf(stderr, Sum.Left ? "%s left=%u\n" : "%s\n", Error, (unsigned)Sum.Left);
      return 1;
   }
   printf("dest=%s files=%u folders=%u bytes=%u\n", Work.Dest, (unsigned)Sum.Files, (unsigned)Sum.Folders, (unsigned)Sum.Bytes);
   return 0;
}
