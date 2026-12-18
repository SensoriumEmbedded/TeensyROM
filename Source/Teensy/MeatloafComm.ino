
#include <CRC32.h>

#define MeatloafBaud      2000000   // 115200 460800 2000000
#define ChunkSize              64   //bytes to send in chunk before ack
#define ChunkAckChar          '+'   //char sent to ack chunk

// Meatloaf's console rx (lib/console/Commands/XFERCommands.cpp): "rx <file>", then
// "<size> <crc32 hex>\n" and the data; the board sends one ChunkAckChar per ChunkSize bytes
// (one more for a final partial chunk) as it takes them out of its RX ring, then "0 OK" or
// "<n> Error: ...". Each ack is a credit, so up to MLWindow bytes may be in flight.
#define MLPrompt           "]# "
#define MLWindow             192   // under the board's console RX ring: 256 without PSRAM
#define MLAckTimeoutmS      2500   // over the board's own 2 s receive timeout; a 16 KB SD write has taken 0.8 s
#define MLEchoTimeoutmS     3000
#define MLResultTimeoutmS   5000
#define MLWakeTimeoutmS     1500
#define MLQuietmS             50

FLASHMEM bool HostSerialAvailabeTimeout(uint32_t TimeoutmS)
{
   uint32_t StartTOMillis = millis();
   
   while(!USBHostSerial.available() && (millis() - StartTOMillis) < TimeoutmS); // timeout loop
   
   return (USBHostSerial.available());
}

FLASHMEM bool MLWaitFor(const char *Pattern, uint32_t TimeoutmS)
{
   const size_t Len = strlen(Pattern);
   size_t Matched = 0;
   while (Matched < Len)
   {
      if (!HostSerialAvailabeTimeout(TimeoutmS)) return false;
      char c = USBHostSerial.read();
      if (c == Pattern[Matched]) Matched++;
      else Matched = (c == Pattern[0]) ? 1 : 0;
   }
   return true;
}

FLASHMEM bool MLReadLine(char *Line, size_t Size, uint32_t TimeoutmS)
{
   size_t Len = 0;
   while (HostSerialAvailabeTimeout(TimeoutmS))
   {
      char c = USBHostSerial.read();
      if (c == '\r') continue;
      if (c == '\n')
      {
         if (Len == 0) continue;
         break;
      }
      if (Len < Size - 1) Line[Len++] = c;
   }
   Line[Len] = 0;
   return Len > 0;
}

// USBHostSerial keeps what the board sent after an earlier attempt ended, such as the prompt
// it prints once a failed rx has drained; matched as this attempt's prompt, every reply after it
// would be read one command late.
FLASHMEM void MLDrain()
{
   while (HostSerialAvailabeTimeout(MLQuietmS)) USBHostSerial.read();
}

FLASHMEM bool MLWake()
{
   MLDrain();
   for (uint8_t Try = 0; Try < 5; Try++)
   {
      USBHostSerial.write('\n');
      if (MLWaitFor(PSTR(MLPrompt), MLWakeTimeoutmS)) return true;
   }
   return false;
}

// "iec" lists each device as " #8 : drive     active" (or "inactive"), after any debug lines.
FLASHMEM bool MLDeviceActive(uint8_t Id)
{
   char Line[80], Tag[6];
   bool Active = false;
   
   snprintf(Tag, sizeof Tag, PSTR("#%u "), Id);
   USBHostSerial.print(PSTR("iec\n"));
   while (MLReadLine(Line, sizeof Line, MLWakeTimeoutmS))
   {
      if (strstr(Line, Tag) == NULL) continue;
      Active = strstr(Line, PSTR(" active")) != NULL;
      break;
   }
   MLWaitFor(PSTR(MLPrompt), MLWakeTimeoutmS);
   return Active;
}

// Once the board has answered, its prompt is read here: with TR Control enabled, loop() hands
// whatever USBHostSerial still holds to ServiceSerial(), where the 'e' in "meatloaf[...]# "
// resets the EEPROM settings.
FLASHMEM bool MLSendFile(File &DxxFile, const char *Name, uint32_t FileSize, uint32_t FileCRC32)
{
   char Line[80];
   
   USBHostSerial.printf(PSTR("rx \"%s\"\n"), Name);
   if (!MLReadLine(Line, sizeof Line, MLEchoTimeoutmS))
   {
      SendMsgPrintfln(PSTR("rx not echoed\r"));
      return false;
   }
   USBHostSerial.printf(PSTR("%lu %08lx\n"), FileSize, FileCRC32);

   const uint32_t TotalAcks = (FileSize + ChunkSize - 1) / ChunkSize;
   uint32_t Sent = 0, Acks = 0;
   uint32_t LastAckmS = millis();
   uint8_t buffer[ChunkSize];
   while (Acks < TotalAcks)
   {
      if (Sent < FileSize && Sent - Acks * ChunkSize + ChunkSize <= MLWindow)
      {
         int bytesRead = DxxFile.read(buffer, ChunkSize);
         if (bytesRead <= 0)
         {
            SendMsgPrintfln(PSTR("File read failed at %lu bytes\r"), Sent);
            MLWaitFor(PSTR(MLPrompt), MLAckTimeoutmS);
            return false;
         }
         USBHostSerial.write(buffer, bytesRead);
         Sent += bytesRead;
         continue;
      }
      if (USBHostSerial.available())
      {
         char c = USBHostSerial.read();
         if (c != ChunkAckChar)
         {
            Line[0] = c;
            MLReadLine(Line + 1, sizeof Line - 1, 1000);
            SendMsgPrintfln(PSTR("%s\r"), Line);
            MLWaitFor(PSTR(MLPrompt), MLAckTimeoutmS);
            return false;
         }
         Acks++;
         LastAckmS = millis();
      }
      else if (millis() - LastAckmS > MLAckTimeoutmS)
      {
         SendMsgPrintfln(PSTR("Ack timeout at %lu bytes\r"), Acks * ChunkSize);
         return false;
      }
   }

   if (!MLReadLine(Line, sizeof Line, MLResultTimeoutmS))
   {
      SendMsgPrintfln(PSTR("No result from Meatloaf\r"));
      return false;
   }
   MLWaitFor(PSTR(MLPrompt), MLAckTimeoutmS);
   if (strncmp(Line, PSTR("0 OK"), 4) != 0)
   {
      SendMsgPrintfln(PSTR("%s\r"), Line);
      return false;
   }
   return true;
}

FLASHMEM void MountDxxFile()
{
   char DxxPathFilename[MaxPathLength];
   
   //get/print path+filename
   SelItemFullIdx = MenuIdxFromRegs(IO1[rwRegCursorItemOnPg]);
   IO1[rwRegScratch] = 0; //needed for GetCurrentFilePathName, also indicates success of this function
   const bool PathFits = GetCurrentFilePathName(DxxPathFilename, sizeof DxxPathFilename);
   SendMsgPrintfln("%s\r", DxxPathFilename);
   if (!PathFits)
   {
      SendMsgPrintfln("Path incomplete or too long\r");
      return;
   }
   
   //check for Dxx file type
   if (MenuSource[SelItemFullIdx].ItemType != rtD64 &&
       MenuSource[SelItemFullIdx].ItemType != rtD71 &&
       MenuSource[SelItemFullIdx].ItemType != rtD81)
   {
      SendMsgPrintfln("Invalid File Type (%d)\r", MenuSource[SelItemFullIdx].ItemType);
      return;
   }
   
   //check for Meatloaf enabled in TR setup
   //need to separate Meatloaf from TR Control?
   //if ((IO1[rwRegPwrUpDefaults2] & rpud2TRContEnabled) == 0)
   //{
   //   SendMsgPrintfln("TRCont/Meatloaf not enabled\r");
   //   return;
   //}
   
   //connect/ping meatloaf:
   SendMsgPrintfln("Connecting to Meatloaf");
   USBHostSerial.begin(MeatloafBaud, USBHOST_SERIAL_8N1);
   if (!MLWake())
   {   
      SendMsgPrintfln(" Reset ML and retry");
      return;      
   }
   
   //the C64 loads from device 8 once the file is mounted
   if (!MLDeviceActive(8))
   {
      SendMsgPrintfln(PSTR("Meatloaf device 8 not enabled\r"));
      SendMsgPrintfln(PSTR(" enable 8 on Meatloaf and retry\r"));
      return;
   }
   
   //change to cache dir on ML SD card
   USBHostSerial.print(PSTR("cd ^sd/.cache\n"));
   MLWaitFor(PSTR(MLPrompt), MLWakeTimeoutmS);
   
   //open file
   SendMsgPrintfln("File check");
   char *ptrPathFileName = DxxPathFilename; //pointer to move past SD/USB/TR:
   RegMenuTypes MenuSourceID = RegMenuTypeFromFileName(&ptrPathFileName);
   FS *sourceFS = FSfromSourceID(MenuSourceID);
   File DxxFile = sourceFS->open(ptrPathFileName, FILE_READ);
   if (!DxxFile) 
   {
      SendMsgPrintfln("Error opening file\r");
      return;
   }   
   
   uint32_t FileSize = DxxFile.size(); 
   uint8_t buffer[ChunkSize];
   int bytesRead;
   CRC32 crc;
   
   //calc crc32
   while ((bytesRead = DxxFile.read(buffer, sizeof(buffer))) > 0)
   {
      for (uint16_t bytenum = 0; bytenum < bytesRead; bytenum++) crc.update(buffer[bytenum]);
   }
   DxxFile.seek(0); //back to start
   
   uint32_t FileCRC32 = crc.finalize();
   uint32_t StartmS = millis();
   
   Printf_dbg("\nSending Dxx: %s (%lu bytes, %08x crc32)\n", MenuSource[SelItemFullIdx].Name, FileSize, FileCRC32);
   SendMsgPrintfln("Transferring %lu Bytes", FileSize);
   const bool Sent = MLSendFile(DxxFile, MenuSource[SelItemFullIdx].Name, FileSize, FileCRC32);
   DxxFile.close();
   if (!Sent) return;
   SendMsgPrintfln("Complete in %lu mS", millis()-StartmS );
   
   SendMsgPrintfln("Mounting as dev #8...");
   USBHostSerial.printf(PSTR("mount 8 \"%s\"\n"), MenuSource[SelItemFullIdx].Name);
   MLWaitFor(PSTR(MLPrompt), MLWakeTimeoutmS);
   SendMsgPrintfln(" Finished\r\rLOAD\"*\",8,1 and RUN? (y/n) ");
   IO1[rwRegScratch] = 1; //Success indicator, prompt for load/run
}
