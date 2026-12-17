// SPDX-License-Identifier: MIT
// A .zip selected on SD or USB is extracted into a new folder named after it, beside it.
// Unzip/Unzip.h does the work against the callbacks below; this file is the drive and the menu.

FLASHMEM static const char *UnzipDrivePath(UnzipDrive *D, const char *Rel)
{
   snprintf(D->Path + D->RootLen, sizeof D->Path - D->RootLen, "/%s", Rel);
   return D->Path;
}

FLASHMEM static bool UnzipDriveRead(void *Ctx, uint32_t Offset, uint8_t *Buf, uint32_t Len)
{
   UnzipDrive *D = (UnzipDrive *)Ctx;
   return D->Zip.seek(Offset) && (size_t)D->Zip.read(Buf, Len) == Len;
}

FLASHMEM static enum UnzipKind UnzipDriveKind(void *Ctx, const char *Rel)
{
   UnzipDrive *D = (UnzipDrive *)Ctx;
   const char *Path = UnzipDrivePath(D, Rel);
   if (!D->Fs->exists(Path)) return UnzipNothing;
   File Existing = D->Fs->open(Path);
   const bool IsDir = Existing && Existing.isDirectory();
   Existing.close();
   return IsDir ? UnzipFolder : UnzipFile;
}

FLASHMEM static bool UnzipDriveMakeDir(void *Ctx, const char *Rel)
{
   UnzipDrive *D = (UnzipDrive *)Ctx;
   const char *Path = UnzipDrivePath(D, Rel);
   return !D->Fs->exists(Path) && D->Fs->mkdir(Path);
}

// FILE_WRITE appends to a file that is there already, so a second entry of one name is refused instead
FLASHMEM static bool UnzipDriveCreate(void *Ctx, const char *Rel)
{
   UnzipDrive *D = (UnzipDrive *)Ctx;
   const char *Path = UnzipDrivePath(D, Rel);
   if (D->Fs->exists(Path)) return false;
   D->Out = D->Fs->open(Path, FILE_WRITE);
   return (bool)D->Out;
}

FLASHMEM static bool UnzipDriveWrite(void *Ctx, const uint8_t *Buf, uint32_t Len)
{
   return ((UnzipDrive *)Ctx)->Out.write(Buf, Len) == Len;
}

FLASHMEM static bool UnzipDriveClose(void *Ctx)
{
   ((UnzipDrive *)Ctx)->Out.close();
   return true;
}

FLASHMEM static bool UnzipDriveRemove(void *Ctx, const char *Rel, bool IsDir)
{
   UnzipDrive *D = (UnzipDrive *)Ctx;
   const char *Path = UnzipDrivePath(D, Rel);
   return IsDir ? D->Fs->rmdir(Path) : D->Fs->remove(Path);
}

FLASHMEM static void UnzipReport(const char *Error)
{
   SendMsgPrintfln(PSTR("%s"), Error);
}

FLASHMEM static bool UnzipInto(UnzipDrive *D, struct UnzipWork *W, const char *ZipName)
{
   const struct UnzipIO IO = { D, UnzipDriveRead, UnzipDriveKind, UnzipDriveMakeDir, UnzipDriveCreate,
                               UnzipDriveWrite, UnzipDriveClose, UnzipDriveRemove };
   const uint32_t MaxName = sizeof D->Path - D->RootLen - 2;  // the '/' after the folder, the terminator
   struct UnzipSummary Sum;
   char Error[UNZIP_ERROR_SIZE];

   if (!UnzipCheck(W, &IO, D->Zip.size(), MaxName, ZipName, &Sum, Error))
   {
      UnzipReport(Error);
      return false;
   }
   SendMsgPrintfln(PSTR("Extracting %lu files, %luK into %s/"), (unsigned long)Sum.Files,
                   (unsigned long)(Sum.Bytes / 1024 + (Sum.Bytes % 1024 != 0)), W->Dest);
   if (UnzipWrite(W, &IO, D->Zip.size(), MaxName, &Sum, Error)) return true;

   UnzipReport(Error);
   if (Sum.Left) SendMsgPrintfln(PSTR("%lu extracted items couldn't be removed"), (unsigned long)Sum.Left);
   return false;
}

FLASHMEM void DoUnzip(FS *sourceFS, const char *ZipPath)
{
   UnzipDrive D;
   D.Fs = sourceFS;
   const long FolderLen = UnzipFolderOf(ZipPath);
   if (FolderLen < 0)
   {
      SendMsgPrintfln(PSTR("Path too long to open"));
      return;
   }
   D.RootLen = FolderLen;
   memcpy(D.Path, ZipPath, D.RootLen);
   D.Path[D.RootLen] = 0;
   const char *ZipName = ZipPath + D.RootLen + 1;
   SendMsgPrintfln(PSTR("Unzipping %s"), ZipName);

   D.Zip = sourceFS->open(ZipPath, FILE_READ);
   if (!D.Zip)
   {
      SendMsgPrintfln(PSTR("Can't open the zip"));
      return;
   }
   // The window and tables come from the RAM2 heap, only for as long as this runs
   struct UnzipWork *W = (struct UnzipWork *)malloc(sizeof *W);
   if (!W)
   {
      D.Zip.close();
      SendMsgPrintfln(PSTR("Not enough memory to unzip"));
      return;
   }
   const bool Done = UnzipInto(&D, W, ZipName);
   if (Done) strcpy(D.Path, W->Dest);  // the folder's name, for the cursor, once W is freed; unset if the check failed early
   free(W);
   D.Zip.close();
   if (!Done) return;

   SendMsgPrintfln(PSTR("Done"));
   LoadDirectory(sourceFS);
   for (uint16_t Idx = 0; Idx < NumDrvDirMenuItems; Idx++)
      if (DriveDirMenu[Idx].ItemType == rtDirectory && strcmp(DriveDirMenu[Idx].Name + 1, D.Path) == 0)
      {
         SetCursorToItemNum(Idx);
         break;
      }
}
