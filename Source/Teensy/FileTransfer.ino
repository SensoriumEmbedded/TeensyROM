
bool NDJSONformat;

FLASHMEM bool GetPathParameter(char FileNamePath[])
{
    uint16_t CharNum = 0;
    char currentChar;

    while (true)
    {
        if (!SerialAvailabeTimeout()) return false;  // it has sent the FailToken
        currentChar = CmdChannel->read();

        if (currentChar == 0) break;

        // Read on past the limit: what is left of the path would run as commands
        if (CharNum < MaxNamePathLength) FileNamePath[CharNum++] = currentChar;
    }

    if (CharNum == MaxNamePathLength)
    {
        SendU16(FailToken);
        CmdChannel->print("Path too long!\n");
        return false;
    }
    FileNamePath[CharNum] = 0;
    return true;
}

FLASHMEM FS* GetStorageDevice(uint32_t storageType)
{
    if (!storageType) return &firstPartition;

    if (!SD.begin(BUILTIN_SDCARD))
    {
        SendU16(FailToken);
        CmdChannel->printf("Specified storage device was not found: %u\n", storageType);
        return nullptr;
    }
    return &SD;
}

FLASHMEM bool GetFileStream(uint32_t SD_nUSB, char FileNamePath[], FS* sourceFS, File& file)
{
    if (sourceFS->exists(FileNamePath))
    {
        SendU16(FailToken);
        CmdChannel->printf("File already exists.\n");
        return false;
    }
    file = sourceFS->open(FileNamePath, FILE_WRITE);

    int retry = 0;

    while(retry < 3 && !file)
    {
      file = sourceFS->open(FileNamePath, FILE_WRITE);
      retry++;
    }

    if (!file)
    {
        SendU16(FailToken);
        CmdChannel->printf("Could not open for write: %s:%s\n", (SD_nUSB ? "SD" : "USB"), FileNamePath);
        return false;
    }
    return true;
}

FLASHMEM bool EnsureDirectory(const char* path, FS& fs)
{
    const char* lastSlash = strrchr(path, '/');

    if (lastSlash == path || lastSlash == nullptr)
    {
        return true;
    }

    char prevChar = *lastSlash;
    *(char*)lastSlash = '\0';

    bool result = true;

    if (!fs.exists(path))
    {
        if (!EnsureDirectory(path, fs))
        {
            result = false;
        }
        else
        {
            result = fs.mkdir(path);
        }
    }
    *(char*)lastSlash = prevChar;

    return result;
}

FLASHMEM bool ReceiveFileData(File& file, uint32_t len, uint32_t& checksum)
{
    uint32_t bytenum = 0;
    uint8_t byteIn;

    while (bytenum < len)
    {
        if (!SerialAvailabeTimeout())
        {
            SendU16(FailToken);
            CmdChannel->printf("Rec %lu of %lu bytes\n", bytenum, len);
            file.close();
            DiscardCmdInput(len - bytenum, millis(), len - bytenum);
            return false;
        }
        file.write(byteIn = CmdChannel->read());
        checksum -= byteIn;
        bytenum++;
    }  
    file.close();

    checksum &= 0xffff;
    if (checksum != 0)
    {
        SendU16(FailToken);
        CmdChannel->printf("CS Failed! RCS:%lu\n", checksum);        
        return false;
    }
    return true;
}

// Every remote command that mutates storage reports what it wrote here, after
// its response token is on the wire. The rebuild this arms is left to the menu
// rather than done now: LoadDirectory prints to Serial, which is CmdChannel,
// and these commands answer in bare 2-byte tokens.
// FolderGone: FileNamePath was a folder, and has been deleted or renamed.
FLASHMEM void NoteRemoteFileChange(const char FileNamePath[], uint32_t storageType, bool FolderGone = false)
{
    const uint8_t device = LoadedListing::storageDevice(storageType);

#ifdef VM_EXTENSIONS_ENABLED
    if (device == rmtSD) RemoteChangedSDCard = true;
#endif

    if (FolderGone ? LoadedListing::invalidatedWithout(FileNamePath, device, IO1[rWRegCurrMenuWAIT], DriveDirPath)
                   : LoadedListing::invalidatedBy(FileNamePath, device, IO1[rWRegCurrMenuWAIT], DriveDirPath))
        RemoteChangedLoadedDir = true;
}

// Command: 
// Post File to target directory and storage type on TeensyROM.
// Automatically creates target directory if missing.
//
// Workflow:
// Receive <-- Post File Token 0x64BB 
// Send --> AckToken 0x64CC
// Receive <-- Length(4), Checksum(2), SD_nUSB(1) Destination Path(MaxNameLength, null terminator)
// Send --> 0x64CC on Pass,  0x9b7f on Fail 
// Receive <-- File(length)
// Send --> AckToken 0x64CC on Pass,  0x9b7f on Fail
//
// Notes: Once Post File Token Received, responses are 2 bytes in length
FLASHMEM void PostFileCommand()
{
    SendU16(AckToken);

    uint32_t fileLength, checksum, storageType;
    char FileNamePath[MaxNamePathLength];

    if (!GetUInt(&fileLength, 4))
    {
        SendU16(FailToken);
        CmdChannel->println("Error receiving file length value!");
        return;
    }

    if (!GetUInt(&checksum, 2))
    {
        SendU16(FailToken);
        CmdChannel->println("Error receiving checksum value!");
        return;
    }

    if (!GetUInt(&storageType, 1))
    {
        SendU16(FailToken);
        CmdChannel->println("Error receiving storage type value!");
        return;
    }

    if (!GetPathParameter(FileNamePath)) return;

    FS* sourceFS = GetStorageDevice(storageType);

    if (!sourceFS) return;

    if (!EnsureDirectory(FileNamePath, *sourceFS))
    {
        SendU16(FailToken);
        CmdChannel->printf("Failed to ensure directory for: %s\n", FileNamePath);
        return;
    }

    File fileStream;

    if (!GetFileStream(storageType, FileNamePath, sourceFS, fileStream)) return;

    SendU16(AckToken);

    if (!ReceiveFileData(fileStream, fileLength, checksum))
    {
        sourceFS->remove(FileNamePath); //GetFileStream made it, so a retry finds no "File already exists"
        return;
    }

    SendU16(AckToken);

    NoteRemoteFileChange(FileNamePath, storageType);
}

FLASHMEM void SendDirInfo(const char *itemName, const char *directoryPath)
{
    if (NDJSONformat)
    {
       CmdChannel->print(F("{\"type\":\"dir\",\"name\":\""));
       CmdChannel->print(itemName);
       CmdChannel->print(F("\"}\r\n"));
    }
    else
    {
       CmdChannel->print(F("[Dir]{\"Name\":\""));
       CmdChannel->print(itemName);
       CmdChannel->print(F("\",\"Path\":\""));
       CmdChannel->print(directoryPath);
       CmdChannel->print('/');
       CmdChannel->print(itemName);
       CmdChannel->print(F("\"}[/Dir]"));
    }
}

FLASHMEM void SendFileInfo(const char *itemName, const char *directoryPath, uint32_t size)
{
    if (NDJSONformat)
    {
       CmdChannel->print(F("{\"type\":\"file\",\"name\":\""));
       CmdChannel->print(itemName);
       CmdChannel->print(F("\",\"size\":"));
       CmdChannel->print(size);
       CmdChannel->print(F("}\r\n"));
    }
    else
    {
       CmdChannel->print(F("[File]{\"Name\":\""));
       CmdChannel->print(itemName);
       CmdChannel->print(F("\",\"Size\":"));
       CmdChannel->print(size);
       CmdChannel->print(F(",\"Path\":\""));
       CmdChannel->print(directoryPath);
       CmdChannel->print('/');
       CmdChannel->print(itemName);
       CmdChannel->print(F("\"}[/File]"));
    }
}

FLASHMEM void SendTRDirectory(const char *dirName, StructMenuItem *TROMMenu, uint16_t numItems)
{
   //Assumes path will be max 1 dir deep
   for(uint16_t itemNum=0; itemNum < numItems; itemNum++)
   {
      if(TROMMenu[itemNum].ItemType == rtDirectory)
      {
         if(strcmp(TROMMenu[itemNum].Name, UpDirString)!=0) // Skip Up Dir entries
         {
            SendDirInfo(TROMMenu[itemNum].Name, dirName);
            SendTRDirectory(TROMMenu[itemNum].Name, (StructMenuItem*)TROMMenu[itemNum].Code_Image, TROMMenu[itemNum].Size/sizeof(StructMenuItem));
         }
      }
      else
      {
         SendFileInfo(TROMMenu[itemNum].Name, dirName, TROMMenu[itemNum].Size);  //TROMMenu[itemNum].ItemType
      }
   }
}

FLASHMEM bool SendPagedDirectoryContents(FS& fileStream, const char* directoryPath, int skip, int take)
{
    File directory = fileStream.open(directoryPath);

    File directoryItem = directory.openNextFile();

    int currentCount = 0;
    int pageCount = 0;

    while (directoryItem && pageCount < take)
    {
        const char* itemName = directoryItem.name();

        if (IsDotfile(itemName)) // not counted, so skip and take page over what is listed
        {
            directoryItem.close();
            directoryItem = directory.openNextFile();
            continue;
        }

        currentCount++;

        if (currentCount >= skip)
        {
            pageCount++;

            if (directoryItem.isDirectory()) 
            {
               SendDirInfo(itemName, directoryPath);
            }
            else 
            {
               SendFileInfo(itemName, directoryPath, directoryItem.size());
            }
        }
        directoryItem.close();
        directoryItem = directory.openNextFile();
    }

    if (directoryItem) {
        directoryItem.close();
    }
    directory.close();

    return true;
}


// Command: 
// List Directory Contents on TeensyROM given a take and skip value
// to facilitate batch processing.
//
// Workflow: (TR POV)
// Receive <-- List Directory Token 0x64DD/0x64DE
// Send --> AckToken 0x64CC
// Receive <-- Storage Type(1), skip(2), take(2), Destination Path(MaxNameLength, null terminator)
//        Storage Types: (RegMenuTypes)
//           USBDrive  = 0
//           SD        = 1
//           Teensy    = 2
// Send --> AckToken 0x64CC on successful check of directory existence, 0x9b7f on Fail
// Send --> StartDirectoryListToken 0x5A5A or FailToken 0x9b7f
// Send --> Write content as json
// Send --> EndDirectoryListToken 0xA5A5,  0x9b7f on Fail
FLASHMEM void GetDirectoryCommand(bool SetNDJSONformat)
{
    const uint16_t StartDirectoryListToken = 0x5A5A;
    const uint16_t EndDirectoryListToken = 0xA5A5;
    NDJSONformat = SetNDJSONformat;
    
    SendU16(AckToken);

    uint32_t storageType, skip, take;
    char path[MaxNamePathLength];

    if (!GetUInt(&storageType, 1))
    {
        SendU16(FailToken);
        CmdChannel->println("Error receiving storage type value! (Error 1)");
        return;
    }
    if (storageType >= rmtNumTypes)
    {
        SendU16(FailToken);
        CmdChannel->println("Invalid storage type value! (Error 1.5)");
        return;
    }
    if (!GetUInt(&skip, 2))
    {
        SendU16(FailToken);
        CmdChannel->println("Error receiving skip value! (Error 2)");
        return;
    }
    if (!GetUInt(&take, 2))
    {
        SendU16(FailToken);
        CmdChannel->println("Error receiving take value! (Error 3)");
        return;
    }
    if (!GetPathParameter(path))
    {
        SendU16(FailToken);
        CmdChannel->println("Error receiving path value! (Error 4)");
        return;
    }

    if (storageType == rmtTeensy)
    {
       SendU16(AckToken);//Ack the Destination Path (path), regardless; also ignores skip & take
       SendU16(StartDirectoryListToken);
       
       SendTRDirectory("", TeensyROMMenu, sizeof(TeensyROMMenu)/sizeof(TeensyROMMenu[0]));
       
       SendU16(EndDirectoryListToken);
       return;
    }

    FS* sourceFS = GetStorageDevice(storageType);

    if (!sourceFS) return;

    File dir = sourceFS->open(path);

    if (!dir)
    {
        SendU16(FailToken);
        CmdChannel->println("Directory not found. (Error 5)");
        return;
    }
    if (!dir.isDirectory())
    {
        SendU16(FailToken);
        CmdChannel->println("Path is not a directory. (Error 6)");
        dir.close();
        return;
    }
    dir.close();

    SendU16(AckToken);

    SendU16(StartDirectoryListToken);

    if (!SendPagedDirectoryContents(*sourceFS, path, skip, take)) return;

    SendU16(EndDirectoryListToken);
}

FLASHMEM bool CopyFile(const char* sourcePath, const char* destinationPath, FS& fs)
{
    File sourceFile = fs.open(sourcePath, FILE_READ);

    if (!sourceFile)
    {
        SendU16(FailToken);
        CmdChannel->printf("Failed to open source file: %s\n", sourcePath);
        return false;
    }
    fs.remove(destinationPath);
    File destinationFile = fs.open(destinationPath, FILE_WRITE);

    if (!destinationFile)
    {
        SendU16(FailToken);
        CmdChannel->printf("Failed to open destination file: %s\n", destinationPath);
        sourceFile.close();
        return false;
    }
    
    uint8_t buf[4096];
    while (sourceFile.available())
    {
        size_t len = sourceFile.read(buf, sizeof(buf));
        destinationFile.write(buf, len);
    }
    sourceFile.close();
    destinationFile.close();

    return true;
}


// Command: 
// Copies a file from one folder to the other in the USB/SD storage.
// If the file with the same name already exists at the destination, 
// it will be overwritten.
//
// Workflow:
// Receive <-- Post File Token 0x64FF 
// Send --> AckToken 0x64CC
// Receive <-- Source Path(MaxNameLength, null terminator), Destinationn Path(MaxNameLength, null terminator)
// Send --> 0x64CC on Pass,  0x9b7f on Fail 
//
// Notes: Once Copy File Token Received, responses are 2 bytes in length
FLASHMEM void CopyFileCommand()
{
    SendU16(AckToken);

    uint32_t storageType;
    char sourcePath[MaxNamePathLength];
    char destinationPath[MaxNamePathLength];

    if (!GetUInt(&storageType, 1))
    {
        SendU16(FailToken);
        CmdChannel->println("Error receiving storage type value!");
        return;
    }

    if (!GetPathParameter(sourcePath)) return;

    if (!GetPathParameter(destinationPath)) return;

    FS* sourceFS = GetStorageDevice(storageType);

    if (!sourceFS) return;

    if (!EnsureDirectory(destinationPath, *sourceFS))
    {
        SendU16(FailToken);
        CmdChannel->printf("Failed to ensure directory for: %s\n", destinationPath);
        return;
    }

    if (!CopyFile(sourcePath, destinationPath, *sourceFS)) return;

    SendU16(AckToken);

    NoteRemoteFileChange(destinationPath, storageType);
}

FLASHMEM bool DeleteFile(const char* filePath, FS& fileSystem)
{
    if (!fileSystem.exists(filePath))
    {
        SendU16(FailToken);
        CmdChannel->printf("File not found: %s\n", filePath);
        return false;
    }

    if (fileSystem.remove(filePath))
    {
        SendU16(AckToken);
        return true;
    }
    else
    {
        SendU16(FailToken);
        CmdChannel->printf("Failed to delete file: %s\n", filePath);
        return false;
    }
}

// Command: 
// Delete a file from the specified storage device on TeensyROM.
//
// Workflow:
// Receive <-- DeleteFileToken (0x64CF) 
// Send --> AckToken 0x64CC
// Receive <-- SD_nUSB(1), File Path(MaxNameLength, null terminator)
// Send --> 0x64CC on Pass, 0x9b7f on Fail 
//
// Notes: Once Delete File Token Received, responses are 2 bytes in length
FLASHMEM void DeleteFileCommand()
{
    SendU16(AckToken);

    uint32_t storageType;
    char filePath[MaxNamePathLength];

    if (!GetUInt(&storageType, 1))
    {
        SendU16(FailToken);
        CmdChannel->println("Error receiving storage type!");
        return;
    }

    if (!GetPathParameter(filePath))
    {
        SendU16(FailToken);
        CmdChannel->println("Error receiving path!");
        return;
    }

    FS* sourceFS = GetStorageDevice(storageType);

    if (!sourceFS) return;

    if (DeleteFile(filePath, *sourceFS)) NoteRemoteFileChange(filePath, storageType);
}

// Reads a path that isn't wanted any more, which would run as commands. Silent: the FailToken is sent.
FLASHMEM void DiscardPathParameter()
{
    for (uint32_t last = millis(); millis() - last < SerialTimoutMillis; CmdInputPoll())
    {
        if (!CmdChannel->available()) continue;
        if (CmdChannel->read() == 0) return;
        last = millis();
    }
}

// The storage type and one or two paths of a command, then its drive. nullptr after the FailToken is sent.
FLASHMEM FS* GetStorageAndPaths(uint32_t* storageType, char path[], char path2[])
{
    if (!GetUInt(storageType, 1)) return nullptr;
    if (!GetPathParameter(path))
    {
        if (path2) DiscardPathParameter();
        return nullptr;
    }
    if (path2 && !GetPathParameter(path2)) return nullptr;
    return GetStorageDevice(*storageType);
}

FLASHMEM void SendFileOpsResult(bool ok, const char* error)
{
    SendU16(ok ? AckToken : FailToken);
    if (!ok) CmdChannel->printf("%s\n", error);
}

// Command:
// Rename or move a file or folder on one storage device.
//
// Workflow:
// Receive <-- RenameItemToken (0x64CE)
// Send --> AckToken 0x64CC
// Receive <-- SD_nUSB(1), Path(MaxNameLength, null terminator), New Path(MaxNameLength, null terminator)
// Send --> 0x64CC on Pass, 0x9b7f on Fail
//
// Notes: Never replaces a file or folder, and makes no folders.
FLASHMEM void RenameItemCommand()
{
    SendU16(AckToken);

    uint32_t storageType;
    char path[MaxNamePathLength], newPath[MaxNamePathLength], temp[MaxNamePathLength], error[FILEOPS_ERROR_SIZE];
    FS* fs = GetStorageAndPaths(&storageType, path, newPath);
    if (!fs) return;

    const struct FileOpsIO io = {fs, MenuFsScan, MenuFsRemove, MenuFsExists, MenuFsRename};
    const bool ok = FileOpsMove(&io, path, newPath, temp, sizeof newPath, error);
    SendFileOpsResult(ok, error);
    if (ok)
    {
        NoteRemoteFileChange(path, storageType, true);
        NoteRemoteFileChange(newPath, storageType);
    }
}

// Command:
// Delete a folder with everything in it from the specified storage device.
//
// Workflow:
// Receive <-- DeleteFolderToken (0x64CD)
// Send --> AckToken 0x64CC
// Receive <-- SD_nUSB(1), Folder Path(MaxNameLength, null terminator)
// Send --> 0x64CC on Pass, 0x9b7f on Fail
//
// Notes: A failure partway stops there; what was deleted before it stays deleted.
FLASHMEM void DeleteFolderCommand()
{
    SendU16(AckToken);

    uint32_t storageType;
    char path[MaxNamePathLength], error[FILEOPS_ERROR_SIZE];
    bool changed;
    FS* fs = GetStorageAndPaths(&storageType, path, nullptr);
    if (!fs) return;

    const struct FileOpsIO io = {fs, MenuFsScan, MenuFsRemove, MenuFsExists, MenuFsRename};
    const bool ok = FileOpsDeleteFolder(&io, path, sizeof path, &changed, error);
    SendFileOpsResult(ok, error);
    if (changed) NoteRemoteFileChange(path, storageType, true);
}

FLASHMEM bool SendFileData(File& file, uint32_t len) {
    uint32_t bytenum = 0;
    Printf_dbg("[SendFileData] Starting - Total bytes: %lu\n", len);

    uint8_t chunk[64];

    while (bytenum < len) 
    {
        uint32_t bytesToRead = sizeof(chunk);
        if (bytenum + bytesToRead > len) 
        {
            bytesToRead = len - bytenum;
        }
        uint32_t bytesRead = file.read(chunk, bytesToRead);
        
        if (bytesRead == 0) 
        {
            // Treat premature EOF or read error as a failure if len has not been reached
            Printf_dbg("[SendFileData] Error: read returned 0 at %lu/%lu bytes\n", bytenum, len);
            SendU16(FailToken);
            CmdChannel->print("SendFileData: File read error\n");
            return false;
        }

        uint32_t offset = 0;
        uint32_t lastProgressTime = millis();

        // Write with backpressure handling
        while (offset < bytesRead) 
        {
            int available = CmdChannel->availableForWrite();

            if (available > 0) 
            {
                uint32_t toWrite = min((uint32_t)available, bytesRead - offset);
                CmdChannel->write(chunk + offset, toWrite);
                offset += toWrite;
                lastProgressTime = millis();
            } 
            else if (millis() - lastProgressTime > 2000) 
            {
                Printf_dbg("[SendFileData] Timeout - no progress for 2s at %lu/%lu\n", 
                                  bytenum + offset, len);
                SendU16(FailToken);
                CmdChannel->print("SendFileData timeout: no progress for 2s\n");
                return false;
            }
            else CmdInputPoll(); //send buffer drains only while the stack is polled (Kernal Replace masks the PIT, see CmdSendSpan)
        }
        bytenum += bytesRead;

        if (bytenum % 500 == 0) 
        {
            Printf_dbg("[SendFileData] Progress: %lu/%lu bytes\n", bytenum, len);
        }
    }

    Printf_dbg("[SendFileData] Complete - Sent %lu bytes\n", bytenum);
    Printf_dbg("[SendFileData] Flushing output...\n");
    FlushCmdChannel(CmdChannel);
    Printf_dbg("[SendFileData] Flush complete\n");
    return true;
}

FLASHMEM uint32_t CalculateChecksum(File& file) {
    uint32_t checksum = 0;
    while (file.available()) {
        checksum += file.read();
    }
    return checksum & 0xffff;
}

// Command: 
// Retrieve File from specified directory and storage type on TeensyROM.
// 
// Workflow:
// Receive <-- Get File Token (e.g., 0x64B0)
// Send --> AckToken 0x64CC
// Receive <-- SD_nUSB(1) Source Path(MaxNameLength, null terminator)
// Send --> 0x64CC on Pass, 0x9b7f on Fail
// Arduino reads the file from storage
// Send --> File Length(4), Checksum(2)
// Send --> File Data in chunks
// Send --> AckToken 0x64CC on successful check of storage availability, 0x9b7f on Fail
// Send --> AckToken 0x64CC on successful completion, 0x9b7f on Fail
//
// Notes: Once Get File Token is received, initial responses are 2 bytes in length. File data is sent in subsequent operations. Checksum is calculated for file validation.
FLASHMEM void GetFileCommand() {
    SendU16(AckToken);

    uint32_t storageType;
    char filePath[MaxNamePathLength];

    if (!GetUInt(&storageType, 1))
    {
        SendU16(FailToken);
        CmdChannel->println("Error receiving storage type! (Error 1)");
        return;
    }

    if (!GetPathParameter(filePath))
    {
        SendU16(FailToken);
        CmdChannel->println("Error receiving path! (Error 2)");
        return;
    }

    FS* sourceFS = GetStorageDevice(storageType);

    if (sourceFS == nullptr || !sourceFS->exists("/")) 
    {
      SendU16(FailToken);
      CmdChannel->println("Storage device unavailable. (Error 3)");
      return;
    }

    if (!sourceFS->exists(filePath)) 
    {
      SendU16(FailToken);
      CmdChannel->println("File not found. (Error 4)");
      return;
    }

    File fileStream = sourceFS->open(filePath, FILE_READ);
    
    if (!fileStream) 
    {
        SendU16(FailToken);
        CmdChannel->println("Failed to open file. (Error 5)");
        return;
    }
     SendU16(AckToken);

    uint32_t fileLength = fileStream.size();
    SendU32(fileLength);

    uint32_t checksum = CalculateChecksum(fileStream);
    SendU32(checksum);
    fileStream.seek(0);

    if (!SendFileData(fileStream, fileLength)) 
    {
        fileStream.close();
        return;
    }
    fileStream.close();
    
    SendU16(AckToken);
}
