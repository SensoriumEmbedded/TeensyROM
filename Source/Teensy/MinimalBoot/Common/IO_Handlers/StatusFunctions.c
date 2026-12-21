// MIT License
//
// Copyright (c) 2026 Travis Smith
//
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software
// and associated documentation files (the "Software"), to deal in the Software without
// restriction, including without limitation the rights to use, copy, modify, merge, publish,
// distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom
// the Software is furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all copies or
// substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING
// BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
// NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
// DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.


// Split out of IOH_TeensyROM.c: functions dispatched via StatusFunction[], plus helpers
// used only by them. Included directly from IOH_TeensyROM.c after the extern block and
// after the few helpers shared with other files (GetCurrentFilePathName, RAM2blocks,
// FindTRMenuItem), which stay there and remain visible here via the same translation unit.
// StatusFunction[] is declared last so every entry above it is already defined --  no
// prototypes needed.

FLASHMEM void SendStrPrintfln(const char *Msg)
{
   SendMsgPrintfln("%s", Msg); //printf style, throws warning if used as callback in EthernetInit
}

FLASHMEM void TerminateSIDRecord(char* Record)
{  //a record written by an older build may carry neither terminator
   Record[MaxPathLength-2] = 0;
   Record[MaxPathLength-1] = 0;
}

FLASHMEM void NetListenInit()
{  //called on main menu start when rpud2TRTCPListen
   NetListenEnable = EthernetInit(SendStrPrintfln);
}

FLASHMEM void ForceEthInit()
{  //called on settings general info
   if(ForceEthernetInit(SendStrPrintfln)) SendMsgPrintfln("Success!\n");
   else SendMsgPrintfln("Failed!\n");
}

FLASHMEM void SetRTCfromNet()
{
   //called from TR Startup or settings with messaging

   if (EthernetInit(SendStrPrintfln))
   {
      IPAddress ip = Ethernet.localIP();
      SendMsgPrintfln("My IP: %d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);

      unsigned int localPort = 8888;       // local port to listen for UDP packets
      const char timeServer[] = "us.pool.ntp.org"; // time.nist.gov     NTP server

      udp.begin(localPort);

      const int NTP_PACKET_SIZE = 48; // NTP time stamp is in the first 48 bytes of the message
      byte packetBuffer[NTP_PACKET_SIZE]; //buffer to hold incoming and outgoing packets

      SendMsgPrintfln("Updating time from: %s", timeServer);
      while (udp.parsePacket() > 0) ; // discard any previously received packets

      // send an NTP request to the time server at the given address
      // set all bytes in the buffer to 0
      memset(packetBuffer, 0, NTP_PACKET_SIZE);
      // Initialize values needed to form NTP request
      packetBuffer[0] = 0b11100011;   // LI, Version, Mode
      packetBuffer[1] = 0;     // Stratum, or type of clock
      packetBuffer[2] = 6;     // Polling Interval
      packetBuffer[3] = 0xEC;  // Peer Clock Precision
      // 8 bytes of zero for Root Delay & Root Dispersion
      packetBuffer[12]  = 49;
      packetBuffer[13]  = 0x4E;
      packetBuffer[14]  = 49;
      packetBuffer[15]  = 52;
      // all NTP fields have been given values, now send a packet requesting a timestamp:
      udp.beginPacket(timeServer, 123); // NTP requests are to port 123
      udp.write(packetBuffer, NTP_PACKET_SIZE);
      udp.endPacket();

      uint32_t beginWait = millis();
      while (millis() - beginWait < 2500)
      {
         int size = udp.parsePacket();
         if (size >= NTP_PACKET_SIZE)
         {
            udp.read(packetBuffer, NTP_PACKET_SIZE);  // read packet into the buffer
            uint32_t secsSince1900;
            // convert four bytes starting at location 40 to a long integer
            secsSince1900 =  (unsigned long)packetBuffer[40] << 24;
            secsSince1900 |= (unsigned long)packetBuffer[41] << 16;
            secsSince1900 |= (unsigned long)packetBuffer[42] << 8;
            secsSince1900 |= (unsigned long)packetBuffer[43];
            SendMsgPrintfln("Received NTP Response in %d mS", (millis() - beginWait));

            //time_t t = secsSince1900 - 2208988800UL + (int8_t)IO1[rwRegTimezone] * SECS_PER_HOUR/2; //timezone in 30 min increments
            time_t t = secsSince1900 - 2208988800UL; //sec since 1970, leave RTC at UTC for now, adjust when C64 asks for time
            Teensy3Clock.set(t); // set the RTC

            //setTime(t); //set/update the local time system (Not used)
            tmElements_t tm;  // time elements
            breakTime(t, tm); // break seconds down to elements
            SendMsgPrintfln("RTC Set to %d/%02d/%02d at %d:%02d:%02d UTC",tmYearToCalendar(tm.Year),tm.Month,tm.Day,tm.Hour,tm.Minute,tm.Second);

            return;
         }
      }
      SendMsgPrintfln("NTP Response timeout!");
   }
   SendMsgPrintfln("RTC not updated");
}

FLASHMEM void C64TODfromRTC()
{  //Get RTC time and update IO1 regs using CIA TOD Reg format

   //method #1, many constants used elsewhere...
   //uint32_t secsSince1970 = (uint32_t)Teensy3Clock.get(); //read the RTC time
   //IO1[rRegLastSecBCD] = DecToBCD(secsSince1970 % 60);
   //secsSince1970 = secsSince1970/60 + 30*(int8_t)IO1[rwRegTimezone]; //to  minutes, offset timezone (30 min increments)
   //IO1[rRegLastMinBCD] = DecToBCD(secsSince1970 % 60);
   //secsSince1970 = (secsSince1970/60) % 24; //to hours
   //if (secsSince1970 >= 12) IO1[rRegLastHourBCD] = 0x80 | DecToBCD(secsSince1970-12); //change to 0 based 12 hour and add pm flag
   //else IO1[rRegLastHourBCD] =DecToBCD(secsSince1970); //default to AM (bit 7 == 0)

   //better, uses existing code...
   int8_t tz = (int8_t)IO1[rwRegTimezone]; //time zone to signed
   time_t t = Teensy3Clock.get() + (int16_t)tz*30*60; //read the RTC time, offset timezone (sign extended, 30 min increments)
   tmElements_t tm;  // time elements
   breakTime(t, tm); // break seconds down to elements
   IO1[rRegLastSecBCD] = DecToBCD(tm.Second);
   IO1[rRegLastMinBCD] = DecToBCD(tm.Minute);
   if (tm.Hour >= 12) IO1[rRegLastHourBCD] = 0x80 | DecToBCD(tm.Hour-12); //change to 0 based 12 hour and add pm flag
   else IO1[rRegLastHourBCD] =DecToBCD(tm.Hour); //default to AM (bit 7 == 0)
   //Serial.printf("RTC read %d/%02d/%02d at %d:%02d:%02d (local)\n",tmYearToCalendar(tm.Year),tm.Month,tm.Day,tm.Hour,tm.Minute,tm.Second);

   //SendMsgPrintfln (not here in case of tz change)
   Printf_dbg ("TOD Time: %02x:%02x:%02x %sm\n", (IO1[rRegLastHourBCD] & 0x7f) , IO1[rRegLastMinBCD], IO1[rRegLastSecBCD], (IO1[rRegLastHourBCD] & 0x80) ? "p" : "a");
}

FLASHMEM void RTCAdjust()
{
   //Adjust RTC up/down manually

   time_t adj = 0; //default to no adjustment

   switch (IO1[wRegControl])
   {
      case rCtlRTCAdj_Hrs_Up_WAIT:
         adj = SECS_PER_HOUR;
         break;
      case rCtlRTCAdj_Hrs_Dn_WAIT:
         adj = -SECS_PER_HOUR;
         break;
      case rCtlRTCAdj_Min_Up_WAIT:
         adj = SECS_PER_MIN;
         break;
      case rCtlRTCAdj_Min_Dn_WAIT:
         adj = -SECS_PER_MIN;
         break;
      case rCtlRTCAdj_Sec_Up_WAIT:
         adj = 1;
         break;
      case rCtlRTCAdj_Sec_Dn_WAIT:
         adj = -1;
         break;
   }

   time_t t = Teensy3Clock.get() + adj; //read the RTC time, add adjustment
   Teensy3Clock.set(t); // set the RTC
   C64TODfromRTC(); //also update IO1 current time regs
}

FLASHMEM void WriteEEPROM()
{
   Printf_dbg("Wrote $%02x to EEP addr %d\n", eepDataToWrite, eepAddrToWrite);
   EEPROM.write(eepAddrToWrite, eepDataToWrite);
}

//A handler whose string the C64 reads through the pre-selected contract ends here: what
//it just built is left selected and rewound.  PrintFileName jumps into
//PrintSerialStringLoaded, which reads whichever source was selected last from wherever
//that read stopped, so a handler reached that way has to leave its own string selected.
//One copy, because the two lines are the contract rather than an implementation detail
//of any one handler.
//
//All three handlers behind an rCtlMake*StrWAIT call it, and in none of them is it
//defense in depth for a hypothetical future caller -- it is what the caller on the other
//side of the wait is already relying on.  Pg_InfoOther.asm used to open-code the select
//for the build info row, exactly as Pg_InstalledExt.asm did for MakeExtHostStr; both
//pages now reach the row through PrintFileName, which selects nothing.  Take this call
//out of any one of them and that page's row prints the tail of whatever was read last.
//
//It is a main-loop write to state the ISR reads, which is a real window -- and not a new
//one: MakeFilenameStr has closed this way for as long as it has existed, on the path that
//serves most of PrintFileName's call sites.  That is why it belongs only on the C64's own
//path, where the C64 has just asked for this string and is waiting on it.  Anywhere else
//it redirects whatever read the C64 has in progress -- a menu item name, a path -- to
//offset 0 of a string it never asked for.
FLASHMEM void SelectSerialStringBuf()
{
   ptrSerialString = SerialStringBuf;
   StringOffset = 0;
}

//The Teensy cannot sense its RTC cell while it runs: the backup domain is fed from 3.3V
//then, with a cell or without.  What it can know is whether that domain kept power
//through the last power-off: SNVS_LPGPR0 lives there, so a magic left in it is still
//there at the next power-on only with a working cell.
//A USB flash ends in the same reset cause as a power-on, so a word in RAM2 tells the two
//apart: RAM keeps it through any reset and loses it with the power.  A flash that follows
//something overwriting that word (a heap grown to the top of RAM2, an extension lent all
//of it) is taken for a power-on, and reads OK with no cell.
#define RTCBackupMagic      0x52544300u //the verdict goes in the low byte
#define RTCBackupRAMWord    (*(volatile uint32_t *)0x2027FF40) //a cache line of its own, directly below the extension fail record (VMHostABI.h)
//The check runs about 5 seconds after startup.c restarts a clock whose backup was lost.
//Shorter than that and a lost backup reads as untested, as it does whenever main first
//starts later than this after power-on (MinimalBoot ran an autolaunched cartridge first).
//Longer, and this firmware's first start reads as lost on a board whose backup domain
//first got power that recently.
#define RTCBackupFreshSecs  60
enum {rtcbUntested, rtcbHeld, rtcbLost};
uint8_t RTCBackupState;

FLASHMEM void RTCBackupCheck()
{
   uint32_t Kept = SNVS_LPGPR0;

   if ((Kept & 0xffffff00) == RTCBackupMagic)
   {
      if ((SRC_SRSR & SRC_SRSR_IPP_RESET_B) && RTCBackupRAMWord != RTCBackupMagic) RTCBackupState = rtcbHeld;
      else RTCBackupState = Kept & 0xff; //a reset with the power on says nothing new
   }
   //No magic: lost with the power, or never left (this firmware's first start, whatever the
   //reset).  Only a backup lost on this boot has its clock just restarted, at startup.c's default.
   else if (Teensy3Clock.get() - 1546300800u < RTCBackupFreshSecs) RTCBackupState = rtcbLost;

   if (Kept != (RTCBackupMagic | RTCBackupState))
   {
      SNVS_LPCR |= SNVS_LPCR_GPR_Z_DIS; //SNVS_LPGPR0 reads back 0 without it
      delay(2); //the bit crosses into the 32kHz backup domain, as SRTC_ENV does in the core's rtc_set
      SNVS_LPGPR0 = RTCBackupMagic | RTCBackupState;
   }
   //Cleared so a later reset with the power on is not taken for a power-on.  Bit 8 alone
   //clears on a 0; CrashReport's print reads it and bits 1-7 after this.
   SRC_SRSR = (SRC_SRSR & SRC_SRSR_TEMPSENSE_RST_B) | SRC_SRSR_IPP_RESET_B;
   RTCBackupRAMWord = RTCBackupMagic;
   arm_dcache_flush((void *)&RTCBackupRAMWord, sizeof(uint32_t)); //RAM2 is cached, and a reset drops what has not been written through
}

//Builds into the caller's buffer.  The C64 reads SerialStringBuf one byte per access
//from the ISR -- directory names are copied into it for that -- so a caller reached
//from USB, asynchronously to the C64, must not build there: VersionInfoToken did, and a
//companion app's version query landed in the middle of the file names on screen.
FLASHMEM void MakeBuildInfo(char *Buf, size_t Size)
{
   snprintf(Buf, Size, "  FW: %s\r\n      %s, %s\r\n  Teensy: %luMHz  %.1fC  UID: %lu\r\n%s\r", strVersionNumber, __DATE__, __TIME__, (F_CPU_ACTUAL/1000000), tempmonGetTemp(), TR_ChipSerialNum(),
      RTCBackupState == rtcbHeld ? PSTR("  RTC Batt: OK") : RTCBackupState == rtcbLost ? PSTR("  RTC Batt: not detected") : PSTR("  RTC Batt: cycle power to test"));

   //No clamp here, unlike MakeExtHostStr: this string is deliberately multi-line and
   //prints at column 0, so a 37 character cut would take most of it away.
}

//rsMakeBuildCPUInfoStr: the C64 asked for the build info, so build it where the C64
//reads and leave it selected.
FLASHMEM void MakeBuildInfoStr()
{
   MakeBuildInfo(SerialStringBuf, sizeof SerialStringBuf);
   SelectSerialStringBuf();
}

FLASHMEM void MakeIPSSBfromIP(IPAddress ip)
{
   sprintf(SerialStringBuf, "%d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
}

FLASHMEM void MakeIPSSBfromEEPAddr(uint32_t EEPAddress)
{
   uint32_t ip32;
   EEPROM.get(EEPAddress, ip32);
   MakeIPSSBfromIP(ip32);
}

FLASHMEM void MakeFilenameStr()
{
   //Get filename/value from EEPROM (selected in IO1[wRegControl])
   uint16_t invalU16;

   switch (IO1[wRegControl])
   {
      case rCtlMakeKernalStrWAIT:
         EEPreadStr(eepAdKERNALBinName, SerialStringBuf);
         break;
      case rCtlMakeREUStrWAIT:
         EEPreadStr(eepAdREUFilename, SerialStringBuf);
         break;
      case rCtlMakeSIDStrWAIT:
      {
         char SIDSourcePathName[MaxPathLength];
         EEPreadNBuf(eepAdDefaultSID, (uint8_t*)SIDSourcePathName, MaxPathLength); //load the source/path/name from EEPROM
         TerminateSIDRecord(SIDSourcePathName);
         char* SIDName = SIDSourcePathName+strlen(SIDSourcePathName+1)+2;

         snprintf(SerialStringBuf, sizeof SerialStringBuf, "%s:/%s/%s",
            (SIDSourcePathName[0] == rmtUSBDrive ? "USB" : (SIDSourcePathName[0] == rmtSD ? "SD" : "TR")),
            SIDSourcePathName+1, SIDName);
      }
         break;
      case rCtlMakeAutoLStrWAIT:
         EEPreadStr(eepAdAutolaunchName, SerialStringBuf);
         break;
      case rCtlMakeHotKey1WAIT...rCtlMakeHotKey5WAIT:
         EEPreadStr(eepAdHotKeyPaths + (IO1[wRegControl]-rCtlMakeHotKey1WAIT)*MaxPathLength , SerialStringBuf);
         break;

      case rCtlMakeEthMACWAIT:
      {
         uint8_t  mac[6];
         EEPreadNBuf(eepAdMyMAC, mac, 6);
         sprintf(SerialStringBuf, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
      }
         break;
      case rCtlMakeEthIPAcqTypeWAIT:
         if (EEPROM.read(eepAdDHCPEnabled)) sprintf(SerialStringBuf, "DHCP");
         else sprintf(SerialStringBuf, "Static");
         break;
      case rCtlMakeEthDHCPTOWAIT:
         EEPROM.get(eepAdDHCPTimeout, invalU16);
         sprintf(SerialStringBuf, "%dmS", invalU16);
         break;
      case rCtlMakeEthDHCPRespTOWAIT:
         EEPROM.get(eepAdDHCPRespTO, invalU16);
         sprintf(SerialStringBuf, "%dmS", invalU16);
         break;
      case rCtlMakeEthStatIPWAIT:
         MakeIPSSBfromEEPAddr(eepAdMyIP);
         break;
      case rCtlMakeEthStatDNSIPWAIT:
         MakeIPSSBfromEEPAddr(eepAdDNSIP);
         break;
      case rCtlMakeEthStatGatewWAIT:
         MakeIPSSBfromEEPAddr(eepAdGtwyIP);
         break;
      case rCtlMakeEthStatSubMskWAIT:
         MakeIPSSBfromEEPAddr(eepAdMaskIP);
         break;
       case rCtlMakeEthLocalIPWAIT:
         MakeIPSSBfromIP(Ethernet.localIP());
         break;
       case rCtlMakeEthLocalSubMskWAIT:
         MakeIPSSBfromIP(Ethernet.subnetMask());
         break;
       case rCtlMakeEthLocalGatewWAIT:
         MakeIPSSBfromIP(Ethernet.gatewayIP());
         break;
      default:
         //*SerialStringBuf = 0; //default blank
         strcpy(SerialStringBuf, "Error");
         break;
   }
   //Create printable filename for C64 display in SerialStringBuf
   const uint16_t MaxLength = 37; //  allow for indent (2) and 1 space at the end
   const uint8_t  SourceLength = 3; //first x chars for source info
   const uint8_t  SeparateLength = 3; //Num of chars in string separator

   uint16_t Length = strlen(SerialStringBuf);
   if (Length>MaxLength)
   {  //assume it's a filename if more than MaxLength
      uint16_t CharNum = SourceLength;
      //while (CharNum<SourceLength+SeparateLength) SerialStringBuf[CharNum++] = '.'; //add "..." after source media
      //SerialStringBuf[CharNum++] = '}'; //string sep char #1  |-
      //SerialStringBuf[CharNum++] = '{'; //string sep char #2  -|
      SerialStringBuf[CharNum++] = '<';
      SerialStringBuf[CharNum++] = '.';
      SerialStringBuf[CharNum++] = '>';
      uint16_t StartChar = Length+SourceLength+SeparateLength-MaxLength;
      //CharNum == SourceLength+SeparateLength
      while (StartChar<=Length) //include the term
      {
         SerialStringBuf[CharNum++] = SerialStringBuf[StartChar++];
      }
   }

   if (Length == 0) strcpy(SerialStringBuf, "<none selected>");

   //Serial.printf("\nx%sx\n", SerialStringBuf);
   //set print buffer for PrintSerialString and reset counter
   SelectSerialStringBuf();
}

FLASHMEM void UpDirectory()
{
   //non-root of Teensy, SD or USB drive only
   if(PathIsRoot()) return;

   if(IO1[rWRegCurrMenuWAIT] == rmtTeensy) MenuChange(); //back to root, only 1 dir level
   else
   {
      char * LastSlash = strrchr(DriveDirPath, '/'); //find last slash
      if (LastSlash == NULL) return;
      LastSlash[0] = 0;  //terminate it there
      if (IO1[rWRegCurrMenuWAIT] == rmtSD) LoadDirectory(&SD);
      else LoadDirectory(&firstPartition);
      IO1[rwRegCursorItemOnPg] = 0;
      IO1[rwRegPageNumber]     = 1;
   }
}

FLASHMEM void SetCursorToItemNum(uint16_t ItemNum)
{
   IO1[rwRegPageNumber] = ItemNum/MaxItemsPerPage +1;
   IO1[rwRegCursorItemOnPg] = ItemNum % MaxItemsPerPage;
   IO1[rRegNumItemsOnPage] = (NumItemsFull > IO1[rwRegPageNumber]*MaxItemsPerPage ? MaxItemsPerPage : NumItemsFull-(IO1[rwRegPageNumber]-1)*MaxItemsPerPage);
}

FLASHMEM void NextFileType(uint8_t FileType1, uint8_t FileType2)
{
   SelItemFullIdx = MenuIdxFromRegs(IO1[rwRegCursorItemOnPg]);
   uint16_t InitItemNum = SelItemFullIdx;
   do
   {
      if (++SelItemFullIdx >= NumItemsFull) SelItemFullIdx = 0;
      if (MenuSource[SelItemFullIdx].ItemType == FileType1 ||
          MenuSource[SelItemFullIdx].ItemType == FileType2)
      {
         SetCursorToItemNum(SelItemFullIdx);
         return;
      }
   } while (SelItemFullIdx != InitItemNum); //just 1 time through, but should stop on same initial one unless changed externally
}

FLASHMEM void LastFileType(uint8_t FileType1, uint8_t FileType2)
{
   SelItemFullIdx = MenuIdxFromRegs(IO1[rwRegCursorItemOnPg]);
   uint16_t InitItemNum = SelItemFullIdx;

   do
   {
      if (SelItemFullIdx == 0) SelItemFullIdx = NumItemsFull-1;
      else SelItemFullIdx--;

      if (MenuSource[SelItemFullIdx].ItemType == FileType1 ||
          MenuSource[SelItemFullIdx].ItemType == FileType2)
      {
         SetCursorToItemNum(SelItemFullIdx);
         return;
      }
   } while (SelItemFullIdx != InitItemNum); //just 1 time through, but should stop on same initial one unless changed externally
}

FLASHMEM void NextTextFile()
{
   NextFileType(rtFileTxt, rtFilePETSCII);
}

FLASHMEM void LastTextFile()
{
   LastFileType(rtFileTxt, rtFilePETSCII);
}

FLASHMEM void NextPicture()
{
   NextFileType(rtFileKla, rtFileArt);
}

FLASHMEM void LastPicture()
{
   LastFileType(rtFileKla, rtFileArt);
}

FLASHMEM void SearchForLetter()
{
   uint16_t ItemNum = 0;
   uint8_t SearchFor = IO1[wRegSearchLetterWAIT];

   //ascii upper case (toupper) matches petscii lower case ('a'=65)
   while (ItemNum < NumItemsFull)
   {
      if (toupper(MenuSource[ItemNum].Name[0]) >= SearchFor)
      {
         SetCursorToItemNum(ItemNum);
         return;
      }
      ItemNum++;
   }
}

//The selected item is an SD file a /VMS package claims (MarkVmClaimed).  Its type stays rtUnknown, which
//   IsStorableLaunchType turns away, but it is safe to store: the launch goes through the menu to
//   VmLaunch::tryFile, and the host's return leaves VM_BOOT_FROM_MIN, which never re-runs the autolaunch.
FLASHMEM bool IsVmClaimedSelection()
{
#if defined(VM_EXTENSIONS_ENABLED) && !defined(MinimumBuild)
   return IO1[rWRegCurrMenuWAIT] == rmtSD && IsVmClaimedItem(SelItemFullIdx);
#else
   return false;
#endif
}

FLASHMEM void WriteNFCTagCheck()
{
   //IO1[rwRegScratch] 1=rand dir, 0=single file
   IO1[rRegLastHourBCD] = 0; //using this reg as scratch to communicate outcome

   if (nfcState != nfcStateEnabled)
   {
      SendMsgPrintfln(" NFC not enabled/found\r");
      return;
   }

   SelItemFullIdx = MenuIdxFromRegs(IO1[rwRegCursorItemOnPg]);

   if (!IO1[rwRegScratch] && !IsStorableLaunchType(MenuSource[SelItemFullIdx].ItemType) && !IsVmClaimedSelection()) //single file, not storable
   {
      SendMsgPrintfln(" Invalid File Type (%d)\r", MenuSource[SelItemFullIdx].ItemType);
      return;
   }

   char PathMsg[MaxPathLength];
   const bool PathFits = GetCurrentFilePathName(PathMsg, sizeof PathMsg);
   SendMsgPrintfln("File Selected:\r%s\r", PathMsg);
   if (!PathFits)
   {
      SendMsgPrintfln(" Path incomplete or too long\r");
      return;
   }

   nfcState |= nfcStateBitDisabled; //keep if from triggering if re-using prev programmed tag
   IO1[rRegLastHourBCD] = 0xff; //checks look good!
}

FLASHMEM void WriteNFCTag()
{
   //checks have been done, ready to write tag
   //nfc polling not Enabled here

   char PathMsg[MaxPathLength];
   (void)GetCurrentFilePathName(PathMsg, sizeof PathMsg); //WriteNFCTagCheck refused one that does not fit

   SendMsgPrintfln("Preparing...");
   //Serial.printf("WriteNFCTag: %s\n", PathMsg);

   nfcWriteTag(PathMsg);

   //pause for removal (in assy)
}

FLASHMEM void NFCReEnable()
{
   // nfc not currently enabled (just wrote a tag)
   nfcInit(); //this should pass, was enabled/initialized previously...
}

FLASHMEM void HotKeySetLaunch()
{
   uint8_t HotKeyNumSL = IO1[rwRegScratch];  //zero based HK num + bit 7 high = set HK, low = launch

   if (HotKeyNumSL & 0x80)
   {
      //set
      char PathFilename[MaxPathLength];

      HotKeyNumSL &= 0x7f;  // strip SL bit
      //get/print path+filename
      SelItemFullIdx = MenuIdxFromRegs(IO1[rwRegCursorItemOnPg]);
      IO1[rwRegScratch] = 0; //needed for GetCurrentFilePathName, also indicates success of this function
      const bool PathFits = GetCurrentFilePathName(PathFilename, sizeof PathFilename);
      SendMsgPrintfln("\rSet Hot Key #%d to this file:\r%s\r", HotKeyNumSL+1, PathFilename);

      if(!IsStorableLaunchType(MenuSource[SelItemFullIdx].ItemType) && !IsVmClaimedSelection())
      {
         SendMsgPrintfln("Invalid File Type (%d)\r\rHot Key *not* updated\r", MenuSource[SelItemFullIdx].ItemType);
         return;
      }

      if (!PathFits)
      {
         SendMsgPrintfln("Path incomplete or too long\r\rHot Key *not* updated\r");
         return;
      }
      EEPwriteStr(eepAdHotKeyPaths+HotKeyNumSL*MaxPathLength, PathFilename);  //set autolaunch in EEPROM:
      SendMsgPrintfln("Hot Key updated\r");
   }
   else
   {
      //launch, no messaging/not waiting...
      EEPRemoteLaunch(eepAdHotKeyPaths+HotKeyNumSL*MaxPathLength);
   }
}

FLASHMEM void KERNALPreStart()
{
   //called before BASIC init and program load/launch
#ifdef Fab04_KernalReplace

#ifdef Fab04_GlobalKernalReplace
   //check if enabled?
   InitHndlr_KERNALReplace_PreStart(); //separate function so it doesn't get called twice
#else

   //If kernal replace is selected for Special IO
   //   and not overridden by Teensy Menu:
   //Serial.println("Hi from KERNALPreStart");
   //Which IO Handler will be started?
   uint8_t NextIOHndlr = IO1[rwRegNextIOHndlr];
   if (IO1[rWRegCurrMenuWAIT] == rmtTeensy && MenuSource[SelItemFullIdx].IOHndlrAssoc != IOH_None)
   {
      //Serial.println("IO Handler set by Teensy Menu\n");
      NextIOHndlr = MenuSource[SelItemFullIdx].IOHndlrAssoc;
   }

   if (NextIOHndlr == IOH_KernalReplace)
   {
      InitHndlr_KERNALReplace_PreStart(); //separate function so it doesn't get called twice
      //Serial.println("Bye from KERNALPreStart");
   }
   //else
   //{
   //   Serial.printf("Kernal replace not enabled (%d)\n", NextIOHndlr);
   //   delay(250);
   //}
#endif
#endif
}

FLASHMEM void TRPlusOnlyMsg()
{
   SendMsgPrintfln("\rThis feature is only\r  available on TeensyROM+\r");
}

FLASHMEM void SetREUFile()
{
   SendMsgPrintfln("Set REU File to preload\r  and/or uniquely save\r");
   SelItemFullIdx = MenuIdxFromRegs(IO1[rwRegCursorItemOnPg]);

   char PathMsg[MaxPathLength];
   IO1[rwRegScratch] = 0;
   const bool PathFits = GetCurrentFilePathName(PathMsg, sizeof PathMsg);
   SendMsgPrintfln("File Selected:\r%s\r", PathMsg);

#ifdef Fab04_REU
   //check for source=teensy (not supported)
   if (IO1[rWRegCurrMenuWAIT] == rmtTeensy)
   {
      SendMsgPrintfln("Select file from SD or USB only\r");
      return;
   }

   if (MenuSource[SelItemFullIdx].ItemType == rtDirectory)
   {
      SendMsgPrintfln("Invalid File Type\r");
      return;
   }

   //.Size isn't populated for SD/USB
   //if (MenuSource[SelItemFullIdx].Size != 8192)
   //{
   //   SendMsgPrintfln("Wrong Size (%lu), expecting 8192 Bytes\r", MenuSource[SelItemFullIdx].Size);
   //   return;
   //}

   if (!PathFits)
   {
      SendMsgPrintfln("Path incomplete or too long\r  *not* updated\r");
      return;
   }

   SendMsgPrintfln("REU File selection updated.\r");

   EEPwriteStr(eepAdREUFilename, PathMsg);  //set REU path/file in EEPROM

#else
   (void)PathFits; //nothing stored on this build
   TRPlusOnlyMsg();
#endif
}

FLASHMEM void SetKERNALBin()
{
   SendMsgPrintfln("Set KERNAL Replace Binary\r");

   SelItemFullIdx = MenuIdxFromRegs(IO1[rwRegCursorItemOnPg]);

   char PathMsg[MaxPathLength];
   IO1[rwRegScratch] = 0;
   const bool PathFits = GetCurrentFilePathName(PathMsg, sizeof PathMsg);
   SendMsgPrintfln("File Selected:\r%s\r", PathMsg);

#ifdef Fab04_KernalReplace
   //check for source=teensy (not supported)
   if (IO1[rWRegCurrMenuWAIT] == rmtTeensy)
   {
      SendMsgPrintfln("Select file from SD or USB only\r");
      return;
   }

   if (MenuSource[SelItemFullIdx].ItemType == rtDirectory)
   {
      SendMsgPrintfln("Invalid File Type\r");
      return;
   }

   //.Size isn't populated for SD/USB
   //if (MenuSource[SelItemFullIdx].Size != 8192)
   //{
   //   SendMsgPrintfln("Wrong Size (%lu), expecting 8192 Bytes\r", MenuSource[SelItemFullIdx].Size);
   //   return;
   //}

   if (!PathFits)
   {
      SendMsgPrintfln("Path incomplete or too long\r  *not* updated\r");
      return;
   }

   SendMsgPrintfln("KERNAL Binary selection updated:\r  * Enable via Settings menu/Special IO\r");

   EEPwriteStr(eepAdKERNALBinName, PathMsg);  //set Kernal path in EEPROM

#else
   (void)PathFits; //nothing stored on this build
   TRPlusOnlyMsg();
#endif
}

FLASHMEM void SetAutoLaunch()
{
   SelItemFullIdx = MenuIdxFromRegs(IO1[rwRegCursorItemOnPg]);

   char PathMsg[MaxPathLength];
   IO1[rwRegScratch] = 0;
   const bool PathFits = GetCurrentFilePathName(PathMsg, sizeof PathMsg);
   SendMsgPrintfln("File Selected:\r%s\r", PathMsg);

   if(!IsStorableLaunchType(MenuSource[SelItemFullIdx].ItemType) && !IsVmClaimedSelection())
   {
      SendMsgPrintfln("Invalid File Type (%d)\r\rAuto Launch *not* updated\r", MenuSource[SelItemFullIdx].ItemType);
      return;
   }

   if (!PathFits)
   {
      SendMsgPrintfln("Path incomplete or too long\r\rAuto Launch *not* updated\r");
      return;
   }

   SendMsgPrintfln("Auto Launch file updated\r  * Currently %sabled\r  * See Settings menu to enable/disable\r", ((EEPROM.read(eepAdPwrUpDefaults2) & rpud2TRAutoLaunch) ? "En":"Dis"));

   EEPwriteStr(eepAdAutolaunchName, PathMsg);  //set autolaunch filename in EEPROM:

}

FLASHMEM void ClearAutoLaunch()
{  //no longer used (old settings menu)
   uint newval = EEPROM.read(eepAdPwrUpDefaults2) & ~rpud2TRAutoLaunch;  //disable auto Launch
   EEPROM.write(eepAdPwrUpDefaults2, newval);
}

FLASHMEM void SetBackgroundSID()
{
   if (LatestSIDLoaded[0] == SIDRecordUnstorable)
   {
      SendMsgPrintfln("SID path too long,\r  background SID *not* set\r");
      return;
   }
   EEPwriteNBuf(eepAdDefaultSID, (uint8_t*)LatestSIDLoaded, MaxPathLength); //write the source/path/name to EEPROM
}

FLASHMEM void LoadMainSIDforXfer()
{
   //Load EEPROM default SID into TR RAM and prep for transfer
   //if missing, load default
   //Set XferImage and XferSize

   EEPreadNBuf(eepAdDefaultSID, (uint8_t*)LatestSIDLoaded, MaxPathLength); //load the source/path/name from EEPROM
   TerminateSIDRecord(LatestSIDLoaded);
   char* LatestSIDName = LatestSIDLoaded+strlen(LatestSIDLoaded+1)+2;
   Printf_dbg("Sel SID: %d %s / %s\n", LatestSIDLoaded[0], LatestSIDLoaded+1, LatestSIDName);

   if (LatestSIDLoaded[0] != rmtTeensy) // SD or USB
   {
      StructMenuItem MyMenuItem;
      FS *sourceFS = &firstPartition;
      if(LatestSIDLoaded[0] == rmtSD)
      {
         sourceFS = &SD;
         SDFullInit(); // SD.begin(BUILTIN_SDCARD); with retry if presence detected
      }
      else USBFileSystemWait(); //wait up to 1.5 sec in case USB drive just changed or powered up

      MyMenuItem.Name = LatestSIDName;
      MyMenuItem.ItemType = rtFileSID;

      if(!LoadFile(sourceFS, LatestSIDLoaded+1, &MyMenuItem))
      { //error, load default from TR
         Printf_dbg("Ld Err, Default SID\n");
         LatestSIDLoaded[0] = DefSIDSource;
         strcpy(LatestSIDLoaded+1, DefSIDPath);
         LatestSIDName = LatestSIDLoaded+strlen(DefSIDPath)+2;
         strcpy(LatestSIDName, DefSIDName);
      }
      else
      {
         XferSize = MyMenuItem.Size;
      }
   }

   if (LatestSIDLoaded[0] == rmtTeensy)
   {
      int16_t MenuNum;
      StructMenuItem* DefSIDTRMenu = TeensyROMMenu;  //default to root menu
      uint16_t NumMenuItems = sizeof(TeensyROMMenu)/sizeof(StructMenuItem);

      if(strcmp(LatestSIDLoaded+1, "/") !=0 )
      {//find dir menu
         MenuNum = FindTRMenuItem(DefSIDTRMenu, NumMenuItems, LatestSIDLoaded+1);
         if(MenuNum<0)
         {
            Printf_dbg("No SID Dir\n");
            //empty fields????  Shouldn't happen unless compile change
            return;
         }
         DefSIDTRMenu = (StructMenuItem*)TeensyROMMenu[MenuNum].Code_Image;
         NumMenuItems = TeensyROMMenu[MenuNum].Size/sizeof(StructMenuItem);
      }
      //Printf_dbg("SID Dir#%d, %d items\n", MenuNum, NumMenuItems);

      //find SID name
      MenuNum = FindTRMenuItem(DefSIDTRMenu, NumMenuItems, LatestSIDName);
      if(MenuNum<0)
      {
         Printf_dbg("No SID Name\n");
         //empty fields????  Shouldn't happen unless compile change
         return;
      }
      //Printf_dbg("SID #%d\n", MenuNum);
      XferSize = DefSIDTRMenu[MenuNum].Size;
      memcpy(RAM_Image, DefSIDTRMenu[MenuNum].Code_Image, XferSize);
   }

   //Printf_dbg("Load SID: %d %s / %s\n", LatestSIDLoaded[0], LatestSIDLoaded+1, LatestSIDName);
   XferImage = RAM_Image;
   ParseSIDHeader(LatestSIDName);
}

#ifdef Fab04_FullDMACapable
#define TestPageSize   256

//One transfer and its release, for the on-screen DMA tests: false means it did not happen,
//and the line naming it is already on the screen. Every value these tests report is read
//through here or through TestDMAPattern's own check, so none of them can report the stale
//contents of its own buffer as C64 memory.
//Both causes named, neither claimed: PerformDMA returns one bool and WaitForDMAState does
//not report which of its bounds fired, so a clocking bus that timed out reaches here too.
//Kept inside 40 columns -- these land on the C64 screen; serial gets only the stage that failed.
FLASHMEM bool ScreenDMA(DMA_Trans_RnW RnW, uint16_t Address, uint8_t *Buffer, uint32_t Length)
{
   if (PerformDMA(RnW, Address, Buffer, Length, DMA_ADDR_INCREMENT) && CloseDMA()) return true;
   SendMsgPrintfln(" No %s at $%04x: no clock or timeout", RnW == DMA_READ ? "read" : "write", Address);
   return false;
}

FLASHMEM bool TestDMAPage(uint16_t Address, uint8_t BytePat)
{
   uint8_t PageBuf[TestPageSize];

   //SendMsgPrintfln(" Testing $%02xxx w/ $%02x", (Address >> 8), BytePat);
   //PerformDMA(DMA_Trans_RnW RnW, uint16_t StartAddr, uint8_t *Buffer, uint32_t Length, DMA_Addr_Mode FixC64Addr)
   //Read back into its own buffer, and check that both transfers happened. Reading into
   //PageBuf made an abort indistinguishable from a pass: the buffer still held the pattern
   //memset put there, so every byte compared equal and the page was reported good with
   //nothing read from the C64 at all. A test that cannot fail is worse than no test.
   uint8_t ReadBuf[TestPageSize];

   memset(PageBuf, BytePat, TestPageSize);
   memset(ReadBuf, (uint8_t)~BytePat, TestPageSize);

   if (!ScreenDMA(DMA_WRITE, Address, PageBuf, TestPageSize)) return false;
   if (!ScreenDMA(DMA_READ, Address, ReadBuf, TestPageSize)) return false;

   for(uint16_t ByteNum=0; ByteNum<TestPageSize; ByteNum++)
      if (ReadBuf[ByteNum] != BytePat)
      {
         SendMsgPrintfln(" Miscompare at $%04x: Exp $%02x, Rd $%02x", Address+ByteNum, BytePat, ReadBuf[ByteNum]);
         return false;
      }
   //SendMsgPrintf(" OK");
   return true;
}

//A stalled transfer follows the same channel rule as the rest of TestDMAPattern's output.
//The screen half is gated on ToScreen, because the serial sweep ('z' in SerUSBIO.ino) runs
//with the C64 busy elsewhere: there SendMsgPrintfln waits out the full 3-second
//rsC64Message handshake nobody is going to answer, per transfer, and then prints
//"Sout Timeout!" over the sweep's own output. Serial always gets the line.
FLASHMEM void ReportPatternStall(bool ToScreen, uint16_t Pass, const char *Stage)
{
   //Inside 40 columns, and it leaves the cause to serial -- the on-screen caller follows a
   //false return with " Failed, additional details on serial".
   if(ToScreen) SendMsgPrintfln(" No %s, pass %u", Stage, Pass);
   //Neither bound is distinguishable from here: PerformDMA returns one bool and
   //WaitForDMAState does not report which of its ceilings fired, so name both.
   Serial.printf("\n  no %s on pass %u: C64 bus not clocking, or DMA timed out\n", Stage, Pass);
}

FLASHMEM bool TestDMAPattern(uint16_t Address, uint8_t PriorVal, uint8_t ValA, uint8_t ValB, uint16_t Passes, bool ToScreen)
{
   //Alternating ValA/ValB swings the data bus between DMA cycles, which a uniform fill never does.
   //   Pre-filling with PriorVal is what makes a dropped write visible - TestDMAPage() writing $ff
   //   over a page already holding $ff verifies clean either way.  PriorVal==ValA==ValB is a control.
   //Three buffers, and they stay three: PageBuf is what was written, PriorBuf is what the
   //page held before the pattern write, ReadBuf is what came back after it. "Unchanged"
   //below is ReadBuf against PriorBuf, so reading back over either of the other two makes
   //that comparison answer itself instead of the page.
   uint8_t PageBuf[TestPageSize], PriorBuf[TestPageSize], ReadBuf[TestPageSize];
   uint32_t BadBytes = 0, WorstPass = 0, Unchanged = 0, PrefillBad = 0;
   uint32_t BitFell[8] = {0}, BitRose[8] = {0};
   uint32_t PrefillFell = 0, PrefillRose = 0;
   uint8_t XorMask = 0, PrefillXor = 0;

   for(uint16_t Pass = 0; Pass < Passes; Pass++)
   {
      memset(PageBuf, PriorVal, TestPageSize);
      if (!PerformDMA(DMA_WRITE, Address, PageBuf, TestPageSize, DMA_ADDR_INCREMENT) || !CloseDMA())
      {
         ReportPatternStall(ToScreen, Pass, "prefill write");
         return false;
      }
      if (!PerformDMA(DMA_READ, Address, PriorBuf, TestPageSize, DMA_ADDR_INCREMENT) || !CloseDMA()) //what the page really holds now
      {
         ReportPatternStall(ToScreen, Pass, "prefill read");
         return false;
      }
      //the prefill is a full-swing write too - $00 over $ff and back - so it needs the same
      //   partial-byte vs whole-byte detail as the pattern write, not just a count
      for(uint16_t ByteNum = 0; ByteNum < TestPageSize; ByteNum++)
      {
         uint8_t Diff = PriorBuf[ByteNum] ^ PriorVal;
         if(Diff == 0) continue;
         PrefillBad++;
         PrefillXor |= Diff;
         for(uint8_t Bit = 0; Bit < 8; Bit++)
         {
            if(!(Diff & (1<<Bit))) continue;
            if(PriorVal & (1<<Bit)) PrefillFell++;
            else PrefillRose++;
         }
      }

      for(uint16_t ByteNum = 0; ByteNum < TestPageSize; ByteNum++)
         PageBuf[ByteNum] = (ByteNum & 1) ? ValB : ValA;
      if (!PerformDMA(DMA_WRITE, Address, PageBuf, TestPageSize, DMA_ADDR_INCREMENT) || !CloseDMA())
      {
         ReportPatternStall(ToScreen, Pass, "pattern write");
         return false;
      }
      //Into ReadBuf: not back over PageBuf, which already holds the expected pattern and
      //would make an aborted read compare equal on every byte, and not over PriorBuf, which
      //the Unchanged test below needs still holding the pre-write contents.
      if (!PerformDMA(DMA_READ, Address, ReadBuf, TestPageSize, DMA_ADDR_INCREMENT) || !CloseDMA())
      {
         ReportPatternStall(ToScreen, Pass, "read");
         return false;
      }

      uint32_t PassBad = 0;
      for(uint16_t ByteNum = 0; ByteNum < TestPageSize; ByteNum++)
      {
         uint8_t Expected = (ByteNum & 1) ? ValB : ValA;
         uint8_t Diff = ReadBuf[ByteNum] ^ Expected;
         if(Diff == 0) continue;
         PassBad++;
         XorMask |= Diff;
         if(ReadBuf[ByteNum] == PriorBuf[ByteNum]) Unchanged++; //write never landed, vs a partial byte that landed mid-settle
         for(uint8_t Bit = 0; Bit < 8; Bit++)
         {
            if(!(Diff & (1<<Bit))) continue;
            if(Expected & (1<<Bit)) BitFell[Bit]++;
            else BitRose[Bit]++;
         }
      }
      BadBytes += PassBad;
      if(PassBad > WorstPass) WorstPass = PassBad;
   }

   uint32_t TotalBytes = (uint32_t)Passes * TestPageSize;
   uint32_t Fell = 0, Rose = 0;
   for(uint8_t Bit = 0; Bit < 8; Bit++) { Fell += BitFell[Bit]; Rose += BitRose[Bit]; }

   //40-column summary for the menu-driven self-test - the bit-direction table below is serial-only,
   //   it doesn't fit a C64/128 screen and isn't much use condensed
   if(ToScreen)
   {
      bool Clean = (BadBytes == 0 && PrefillBad == 0);
      if(ValA == ValB) SendMsgPrintfln(" $%02x: %lu/%lu%s", ValA, BadBytes, TotalBytes, Clean ? " OK" : " Failed");
      else SendMsgPrintfln(" $%02x/$%02x: %lu/%lu%s", ValA, ValB, BadBytes, TotalBytes, Clean ? " OK" : " Failed");
      //pre-fill and pattern failures are independent - a clean pattern write can still follow a
      //   corrupted pre-fill, so report each only when its own bad count is nonzero, not on !Clean
      if(PrefillBad) SendMsgPrintfln("  pre-fill $%02x bad %lu", PrefillXor, PrefillBad);
      //unchanged discriminates the two failure modes: 0 -> marginal/partial-byte, high -> cycle-overrun/whole-byte
      if(BadBytes) SendMsgPrintfln("  xor $%02x unch %lu", XorMask, Unchanged);
   }

   if(ValA == ValB) Serial.printf("$%02x", ValA);
   else Serial.printf("$%02x/$%02x alt", ValA, ValB);
   Serial.printf(" over $%02x @ $%04x: %lu bad of %lu bytes", PriorVal, Address, BadBytes, TotalBytes);
   if(PrefillBad) Serial.printf(", pre-fill %lu bad", PrefillBad);
   if(BadBytes == 0 && PrefillBad == 0)
   {
      Serial.printf("  CLEAN\n");
      return true;
   }
   Serial.printf("\n");
   if(PrefillBad)
      Serial.printf("  pre-fill: xor mask $%02x, 1->0: %lu, 0->1: %lu\n",
         PrefillXor, PrefillFell, PrefillRose);
   if(BadBytes)
   {
      Serial.printf("  worst page: %lu, unchanged: %lu, xor mask $%02x, 1->0: %lu, 0->1: %lu\n",
         WorstPass, Unchanged, XorMask, Fell, Rose);
      //Not a drive-strength measure - a uniform pattern forces every failing bit into one column
      Serial.printf("  bit:  ");
      for(int8_t Bit = 7; Bit >= 0; Bit--) Serial.printf("%8d", Bit);
      Serial.printf("\n  1->0: ");
      for(int8_t Bit = 7; Bit >= 0; Bit--) Serial.printf("%8lu", BitFell[Bit]);
      Serial.printf("\n  0->1: ");
      for(int8_t Bit = 7; Bit >= 0; Bit--) Serial.printf("%8lu", BitRose[Bit]);
      Serial.printf("\n");
   }
   return false;
}
#endif

#ifdef Fab04_FullDMACapable
//The Teensy's half: a return before the end is a fail, in the stage *Stage names
FLASHMEM static void ExpPortDMATests(const char **Stage)
{
   NVIC_DISABLE_IRQ(IRQ_ENET); //disable ethernet interrupt when testing expansion port
   NVIC_DISABLE_IRQ(IRQ_PIT);
   //left off on every exit path (pass, fail, or early return) - restored by SetUpMainMenuROM()
   //   when returning to the menu, not re-enabled here

//Walking ones
   SendMsgPrintfln("%s", *Stage = PSTR("Walking ones address Test"));
   //tests addresses 0002,0004,0008,
   //           0010,0020,0040,0080,
   //           0100,0200,0400,0800,
   //           1000,2000,4000,8000,
   uint8_t OrigValues[16]; //Place to store RAM values for restoration later
   uint8_t FirstAddrBit =1; //skipping A0 as $0001 is CPU ROM switch control and not reliable as RAM
   //read/store original values:
   //a failed read here returns before anything is written, so the restores below never
   //   write back a value that was not read
   for(uint8_t AddrBit=FirstAddrBit; AddrBit<16; AddrBit++)
   {
      if (!ScreenDMA(DMA_READ, (1<<AddrBit), &OrigValues[AddrBit], 1)) return;  //Read back
   }
   //write address bit num as data:
   for(uint8_t AddrBit=FirstAddrBit; AddrBit<16; AddrBit++)
   //for(uint8_t AddrBit=15; AddrBit>=FirstAddrBit; AddrBit--)
   {
      if (!ScreenDMA(DMA_WRITE, (1<<AddrBit), &AddrBit, 1)) return; //Write the buffer
   }
   //read back for errors:
   for(uint8_t AddrBit=FirstAddrBit; AddrBit<16; AddrBit++)
   {
      uint8_t ReadVal;
      if (!ScreenDMA(DMA_READ, (1<<AddrBit), &ReadVal, 1)) return;  //Read back
      if (ReadVal != AddrBit)
      {
         //write back original values
         for(uint8_t AddrBitA=0; AddrBitA<16; AddrBitA++)
         {
            if (!ScreenDMA(DMA_WRITE, (1<<AddrBitA), &OrigValues[AddrBitA], 1)) break; //Write the buffer
         }
         SendMsgPrintfln(" Miscompare at $%04x: Exp $%02x, Rd $%02x", (1<<AddrBit), AddrBit, ReadVal);
         return;
      }
      //causes miscompare at $0400 (screen memory) if text scrolls (Walking Ones only)
      //SendMsgPrintfln(" $%04x(A%02d): $%02x", (1<<AddrBit), AddrBit, AddrBit);
   }
   //write back original values
   for(uint8_t AddrBit=FirstAddrBit; AddrBit<16; AddrBit++)
   {
      if (!ScreenDMA(DMA_WRITE, (1<<AddrBit), &OrigValues[AddrBit], 1)) return; //Write the buffer
   }
   SendMsgPrintf(" OK");


//Cascading ones
   SendMsgPrintfln("%s", *Stage = PSTR("Cascading ones address Test"));
   //tests addresses 0003,0007,000f,
   //           001f,003f,007f,00ff,
   //           01ff,03ff,07ff,0fff,
   //           1fff,3fff,7fff

   FirstAddrBit =2; //skipping A0 as $0001 is CPU ROM switch control and not reliable as RAM
   //read/store original values:
   //a failed read here returns before anything is written, so the restores below never
   //   write back a value that was not read
   for(uint8_t AddrBit=FirstAddrBit; AddrBit<16; AddrBit++)
   {
      if (!ScreenDMA(DMA_READ, (1<<AddrBit)-1, &OrigValues[AddrBit], 1)) return;  //Read back
   }
   //write address bit num as data:
   for(uint8_t AddrBit=FirstAddrBit; AddrBit<16; AddrBit++)
   //for(uint8_t AddrBit=15; AddrBit>=FirstAddrBit; AddrBit--)
   {
      if (!ScreenDMA(DMA_WRITE, (1<<AddrBit)-1, &AddrBit, 1)) return; //Write the buffer
   }
   //read back for errors:
   for(uint8_t AddrBit=FirstAddrBit; AddrBit<16; AddrBit++)
   {
      uint8_t ReadVal;
      if (!ScreenDMA(DMA_READ, (1<<AddrBit)-1, &ReadVal, 1)) return;  //Read back
      if (ReadVal != AddrBit)
      {
         //write back original values
         for(uint8_t AddrBitA=0; AddrBitA<16; AddrBitA++)
         {
            if (!ScreenDMA(DMA_WRITE, (1<<AddrBitA)-1, &OrigValues[AddrBitA], 1)) break; //Write the buffer
         }
         SendMsgPrintfln(" Miscompare at $%04x: Exp $%02x, Rd $%02x", (1<<AddrBit)-1, AddrBit, ReadVal);
         return;
      }
      //SendMsgPrintfln(" $%04x(A%02d): $%02x", (1<<AddrBit)-1, AddrBit, AddrBit);
   }
   //write back original values
   for(uint8_t AddrBit=FirstAddrBit; AddrBit<16; AddrBit++)
   {
      if (!ScreenDMA(DMA_WRITE, (1<<AddrBit)-1, &OrigValues[AddrBit], 1)) return; //Write the buffer
   }
   SendMsgPrintf(" OK");


//DMA Page R/W
   SendMsgPrintfln("%s", *Stage = PSTR("DMA Page Read/Write Tests"));
   if (!TestDMAPage(0xc000, 0x55)) return;
   if (!TestDMAPage(0xc000, 0xaa)) return;
   if (!TestDMAPage(0xc000, 0x00)) return;
   if (!TestDMAPage(0xc000, 0xff)) return;

   if (!TestDMAPage(0x4000, 0xc3)) return;
   if (!TestDMAPage(0x4000, 0x3c)) return;
   if (!TestDMAPage(0x5000, 0x4b)) return;
   if (!TestDMAPage(0x6000, 0xb4)) return;
   if (!TestDMAPage(0x7000, 0x77)) return;
   if (!TestDMAPage(0x8000, 0x88)) return;

   if (!TestDMAPage(0x3f00, 0xaa)) return;
   if (!TestDMAPage(0x3f00, 0x55)) return;
   if (!TestDMAPage(0x3f00, 0xff)) return;
   if (!TestDMAPage(0x3f00, 0x00)) return;
   SendMsgPrintf(" OK");


//DMA bit transitions
   SendMsgPrintfln("%s", *Stage = PSTR("DMA Bit Transition Tests"));
   //Unlike the uniform fills above, these set the prior page contents so the data lines actually move
   if (!TestDMAPattern(0xc000, 0xff, 0xff, 0xff, 16, true) || //control: nothing has to change
       !TestDMAPattern(0xc000, 0x00, 0xff, 0xff, 64, true) || //uniform, over the opposite value
       !TestDMAPattern(0xc000, 0xff, 0x00, 0x00, 64, true) ||
       !TestDMAPattern(0xc000, 0x00, 0x00, 0xff, 64, true) || //alternating: bus swings each cycle
       !TestDMAPattern(0xc000, 0xff, 0x55, 0xaa, 64, true))
   {
      SendMsgPrintfln(" Failed, additional details on serial");
      return;
   }
   //SendMsgPrintf(" OK");


//IRQ
   SendMsgPrintfln("%s", *Stage = PSTR("IRQ Test"));
   IO1[wRegIRQNMITest] = 0;
   uint32_t StartMillis = millis();
   SetIRQAssert;
   while (IO1[wRegIRQNMITest] != 1)
      if (millis() - StartMillis > 250) //Wait for IRQ detection w/timeout
      {
         SetIRQDeassert;
         SendMsgPrintfln(" IRQ not detected");
         return;
      }
   SetIRQDeassert;
   SendMsgPrintf(" OK");


//NMI
   SendMsgPrintfln("%s", *Stage = PSTR("NMI Test"));
   IO1[wRegIRQNMITest] = 0;
   StartMillis = millis();
   SetNMIAssert;
   while (IO1[wRegIRQNMITest] != 2)
      if (millis() - StartMillis > 250) //Wait for NMI detection w/timeout
      {
         SetNMIDeassert;
         SendMsgPrintfln(" NMI not detected");
         return;
      }
   SetNMIDeassert;
   SendMsgPrintf(" OK");


   IO1[rwRegScratch] = 1; //passed all TR+ sourced tests

//Set up ROMs for HIROM/LOROM/GAME/EXROM test...
   for(uint16_t ByteNum=0; ByteNum<256; ByteNum++) RAM_Image[ByteNum] = 0x55;
   for(uint16_t ByteNum=0; ByteNum<256; ByteNum++) RAM_Image[ByteNum+0x2000] = 0xaa;
   LOROM_Image = RAM_Image;
   HIROM_Image = RAM_Image+0x2000;
}
#endif

//TReadmill's mfg test matches this test's serial line word for word, up to the stage
//(treadmill/mfg.py XPT_HALF_LINE), and takes a hex for one that sends it by its
//"Expansion Port test, Teensy half: " (hexinfo.py XPT_STATUS_MARK): reword it in both.
FLASHMEM void ExpPortDMA()
{
   IO1[rwRegScratch] = 0; //default fail

#ifdef Fab04_FullDMACapable
   const char *Stage;
   ExpPortDMATests(&Stage);
   if (IO1[rwRegScratch])
   {
      //Read back by the C64's IO1 Read Test through rwRegSerialString, the path every message
      //takes and the slowest IO1 read: $20-$7e drive every data bit both ways and none maps to
      //0. Its length is ExpansionPortTest.asm's StrTestLen. No message uses the buffer before.
      for (uint8_t Char = 0x20; Char < 0x7f; Char++) SerialStringBuf[Char - 0x20] = Char;
      SerialStringBuf[0x7f - 0x20] = 0;
      Serial.printf(PSTR("Expansion Port test, Teensy half: PASS\n"));
   }
   else Serial.printf(PSTR("Expansion Port test, Teensy half: FAIL at %s\n"), Stage);
#else
   SendMsgPrintfln("For TR+ Only");
#endif
}

//A test bench with no video reads this test's progress from serial, sent once the C64 has the
//screen line. TReadmill's mfg test matches its FAIL line up to the reason and the MENU wait
//line word for word (treadmill/mfg.py EPC_FAIL_LINE, EPC_WAITING), and takes a hex for one
//that sends them by the wait line (hexinfo.py EPC_STATUS_MARK): reword them in both.
FLASHMEM static void ExtPortFail(const char *Reason)
{
   SendMsgPrintfln("%s", Reason);
   Serial.printf(PSTR("External Ports test: FAIL %s\n"), Reason);
}

FLASHMEM void ExtPortCheck()
{
   //SendMsgPrintfln("\r\rExternal Port check started");
   IO1[rwRegScratch] = 0; //default fail

//Ethernet Init:
   if (!EthernetInit(SendStrPrintfln))
   {
      ExtPortFail(PSTR("Could not init Ethernet"));
      return;
   }

//SD/SD Card:
   if (!SDFullInit())
   {
      ExtPortFail(PSTR("Could not init SD"));
      return;
   }
   File dir = SD.open("/");
   const char *filename;
   File entry = dir.openNextFile();
   if (!entry)
   {
      ExtPortFail(PSTR("Couldn't open SD file"));
      return;
   }
   filename = entry.name();
   entry.close();
   if (filename[0] == 0)
   {
      ExtPortFail(PSTR("No SD filename"));
      return;
   }
   SendMsgPrintfln("\r1st SD file: %s", filename);

//USB Host/thumb drive:
   if (!USBFileSystemWait())
   {
      ExtPortFail(PSTR("Could not init USB"));
      return;
   }
   dir = firstPartition.open("/");
   entry = dir.openNextFile();
   if (!entry)
   {
      ExtPortFail(PSTR("Couldn't open USB file"));
      return;
   }
   filename = entry.name();
   entry.close();
   if (filename[0] == 0)
   {
      ExtPortFail(PSTR("No USB filename"));
      return;
   }
   SendMsgPrintfln("1st USB file: %s", filename);

//Menu button:
   SendMsgPrintfln("\rPress and release the TR Menu Button");
   SendMsgPrintfln("  Waiting for press..");
   //a press from here on is taken; one before it ends the test
   Serial.printf(PSTR("External Ports test: waiting for MENU button\n"));
   while(ReadButton);
   delay(10); //debounce
   BtnPressed = false; //force off so SendMsgPrintf doesn't abort wait
   SendMsgPrintf("detected");
   SendMsgPrintfln("  Waiting for release..");
   while(!ReadButton);
   delay(10); //debounce
   BtnPressed = false; //force off so SendMsgPrintf doesn't abort wait
   SendMsgPrintf("detected");

//Alt Button: (TR+ Only)
   #ifdef Fab04_SpecialButton

   SendMsgPrintfln("\rPress and release the Alt Button");
   SendMsgPrintfln("  Waiting for press..");
   while (1)
   {
      if (SpecialBtnBounce.update())
      {  //Special button Change (rise or fall)
         if (!SpecialBtnBounce.read()) break;
      }
   }
   SendMsgPrintf("detected");
   SendMsgPrintfln("  Waiting for release..");
   while (1)
   {
      if (SpecialBtnBounce.update())
      {  //Special button Change (rise or fall)
         if (SpecialBtnBounce.read()) break;
      }
   }
   SendMsgPrintf("detected");

   #endif

//USB Device
   C64TODfromRTC();
   char TimeStr[100];
   sprintf(TimeStr, "Hello from TR at: %02x:%02x:%02x %sm\n", (IO1[rRegLastHourBCD] & 0x7f) , IO1[rRegLastMinBCD], IO1[rRegLastSecBCD], (IO1[rRegLastHourBCD] & 0x80) ? "p" : "a");
   Serial.println();
   Serial.println(TimeStr);
   SendMsgPrintfln("\rSent to USB Serial:\r   %s", TimeStr);

   IO1[rwRegScratch] = 1; //passed
   //SendMsgPrintfln("External Port check finished");
   BtnPressed = false;  //in case of re-trigger/debounce
}

#if defined(VM_EXTENSIONS_ENABLED)
// Defined in FlashUpdate.ino and DriveDirLoad.ino. Written out because the sketch
// preprocessor puts its generated prototypes after the includes, and this file arrives
// through one -- ahead of the registry DriveDirLoad.ino includes.
void DoHostUninstall();
void ShowVmPackages();
#endif

// These three are compiled into every main image, with or without the loader, because
// StatusFunction[] below is indexed by status code and PollingHndlr_TeensyROM only
// range-checks it: an entry left out would shift every later one, or leave a null at
// the end to be called. The minimal image has neither, since this file comes in
// through IOH_TeensyROM.c, which it does not build. Without the loader they say why
// there is nothing here: a TR+ built without it, or a TR, which cannot host one
// (VM_EXTENSIONS_ENABLED requires the Fab 0.4 features, Common_Defs.h).
FLASHMEM void MakeExtHostStr()
{
   //No arm ends its line with \r, because this string is printed through
   //PrintFileName like every other dynamic settings row, and MakeFilenameStr -- which
   //serves most of PrintFileName's call sites -- does not end in one
   //either. PrintFileName places the row with SetCursor and leaves the cursor
   //wherever the text stops, so a return here moves the cursor a caller may not be
   //expecting to have moved. It used to move the uninstall prompt itself, on the arms
   //that carried one; Pg_InstalledExt.asm now places that prompt with SetCursor, so
   //this is a convention the rows share rather than the thing holding the prompt up.
#if defined(VM_EXTENSIONS_ENABLED)
   VmHostId id{};
   //"Not blank" is what an install that failed part way leaves: no host, but bytes in
   //the slot that uninstalling clears. See VmBootImage::blank().
   if (!VmBootImage::installed())
      strcpy(SerialStringBuf, VmBootImage::blank() ? "None installed." : "None installed; slot not blank.");
   else if (VmBootImage::identity(id))
   {
      char Name[VmBootImage::nameBytes];
      VmBootImage::displayName(Name, sizeof Name, &id);
      //ABI and services come from the host itself, so a host from elsewhere
      //describes itself here rather than being described by this firmware -- which
      //is also why the write is bounded: the only variable-length part of this line
      //is 12 bytes of third-party descriptor.
      snprintf(SerialStringBuf, sizeof SerialStringBuf, "%s  ABI %lu  services $%04lx",
               Name, (unsigned long)id.abi, (unsigned long)id.services);
   }
   else strcpy(SerialStringBuf, "Installed, no descriptor.");
#elif defined(Fab04_Features)
   strcpy(SerialStringBuf, "No extension loader in this firmware.");
#else
   strcpy(SerialStringBuf, "Only supported on TR+.");
#endif
   //displayName bounds the name to twelve drawn bytes, but abi and services are
   //uint32 fields the host writes about itself, so the line can still reach 48
   //characters. The row starts at column 3 of a 40 column screen, so it has 37 --
   //the same bound MakeFilenameStr uses -- and a wider one spills its last 11
   //characters onto the row below. That row is blank on both screens that draw this
   //line: row 6 on the settings page, where the uninstall option is row 7, and row 7
   //on the confirmation screen. So what the clamp buys is a line that stays on its
   //own row, not a collision with something already drawn. The prompt below it no
   //longer moves with this length either: Pg_InstalledExt.asm places it with
   //SetCursor, because a 37 character line ends in the last column and the screen
   //editor wraps the cursor there by itself, which a clamp measured in columns cannot
   //prevent.
   const uint16_t MaxLength = 37;
   if (strlen(SerialStringBuf) > MaxLength)
   {  //Mark the cut rather than making it silently. What runs off the end is the
      //tail of "services $%04lx", so a quiet truncation reads as a valid, smaller
      //bitmask -- wrong in the direction nobody checks, and services is what decides
      //whether a module's requirements are met. MakeFilenameStr marks its own
      //elision with "..>" mid-string; one '>' is the end-of-row version of that.
      //strlen > MaxLength, so both indices are inside the string.
      SerialStringBuf[MaxLength-1] = '>';
      SerialStringBuf[MaxLength] = 0;
   }

   SelectSerialStringBuf();
}

FLASHMEM void UninstallExtHost()
{
#if defined(VM_EXTENSIONS_ENABLED)
   DoHostUninstall(); //does not return if there was a host to remove
#elif defined(Fab04_Features)
   SendMsgPrintfln("No extension loader in this firmware.");
#else
   SendMsgPrintfln("Only supported on TR+.");
#endif
}

//The rows under the Installed Extension page's package header, one message each:
//Pg_InstalledExt.asm waits with the cursor at the header and no dots, and each
//message's leading return puts its row on the next line. Every build answers with at
//least one row, so the header never stands alone.
FLASHMEM void ShowExtPackages()
{
#if defined(VM_EXTENSIONS_ENABLED)
   ShowVmPackages();
#elif defined(Fab04_Features)
   SendMsgPrintfln(" No extension loader in this firmware.");
#else
   SendMsgPrintfln(" Only supported on TR+.");
#endif
}

// Delete the highlighted file or folder, from the main menu's INST/DEL key, and show its info page, from
// Shift+I, where N renames it and INST/DEL deletes it.
// Delete is two steps, like the NFC tag pair: the check shows the item and answers in rwRegScratch whether it
// can go, the C64 asks the user, and the delete runs only on a yes. A folder goes with everything in it
// (FileOps/FileOps.h); the check counts what that is first, and refuses one too deep or long for the walk, so
// a refusal leaves everything in place. Rename is three: the check shows the item and starts the name editor
// with its current name, each key goes to RenameKey, which keeps the name and says what the C64 should print,
// and Return renames. rwRegScratch stays zero on a refusal or a failure, and the message says which.
// Every message here is PSTR(): a bare literal lands in .rodata, which the linker script places in DTCM, and
// the menu's own messages already fill enough of it.

static char RenameTyped[FILEOPS_MAX_TYPED + 1];  // the name editor's line, from RenameCheck to RenameSelected

FLASHMEM static bool MenuFsScan(void *Ctx, const char *Dir, bool (*Each)(void *Arg, const char *Name, bool IsDir),
                                void *Arg)
{
   File Folder = ((FS *)Ctx)->open(Dir);
   if (!Folder) return false;
   if (!Folder.isDirectory())
   {
      Folder.close();
      return false;
   }
   // Each entry is closed before Each sees its name, since Each may remove it; the copy is on the RAM2 heap,
   // not the stack, as one level of the walk is open for each folder deep it goes
   char *Name = (char *)malloc(MaxItemNameLength + 156);  // FAT's longest name, 255, and its terminator
   if (!Name)
   {
      Folder.close();
      return false;
   }
   while (File Entry = Folder.openNextFile())
   {
      snprintf(Name, MaxItemNameLength + 156, PSTR("%s"), Entry.name());
      const bool IsDir = Entry.isDirectory();
      Entry.close();
      if (!Each(Arg, Name, IsDir)) break;
   }
   free(Name);
   Folder.close();
   return true;
}

FLASHMEM static bool MenuFsRemove(void *Ctx, const char *Path, bool IsDir)
{
   return IsDir ? ((FS *)Ctx)->rmdir(Path) : ((FS *)Ctx)->remove(Path);
}

FLASHMEM static bool MenuFsExists(void *Ctx, const char *Path)
{
   return ((FS *)Ctx)->exists(Path);
}

FLASHMEM static bool MenuFsRename(void *Ctx, const char *From, const char *To)
{
   return ((FS *)Ctx)->rename(From, To);
}

FLASHMEM static FS *SelectedFS()
{
   return IO1[rWRegCurrMenuWAIT] == rmtSD ? (FS *)&SD : (FS *)&firstPartition;
}

// The highlighted item's own name on the drive; a folder's listing name starts with '/'
FLASHMEM static const char *SelectedDriveName()
{
   const StructMenuItem *Item = &MenuSource[SelItemFullIdx];
   return Item->ItemType == rtDirectory ? Item->Name + 1 : Item->Name;
}

FLASHMEM static bool SelectedIsFolder()
{
   return MenuSource[SelItemFullIdx].ItemType == rtDirectory;
}

// Colours inside these pages' messages. The C64's PrintSerialString takes $01 and then a colour ref's digit,
// which picks that ref's colour from the user's menu colour settings, or + or - for reverse on or off.
#define MsgText  "\x01" "5"                 // EscSourcesColor: general text and descriptions
#define MsgValue "\x01" "6"                 // EscNameColor: file names and values
#define MsgKey   "\x01" "4" "\x01" "+"      // EscOptionColor, reversed: a key to press
#define MsgKeyEnd "\x01" "-" MsgText        // back to plain text after a key
static_assert(EscOptionColor == 4 && EscSourcesColor == 5 && EscNameColor == 6,
              "the colour digits in MsgText, MsgValue and MsgKey follow ColorRefOffsets");

// Shows the highlighted item under Header and says whether it is one this can act on: a file or folder on
// SD or USB, outside a disk image, and not the up-dir entry or <Empty>. Path gets its full drive path.
FLASHMEM static bool ShowDriveSelection(const char *Header, char *Path, size_t Size)
{
   SelItemFullIdx = MenuIdxFromRegs(IO1[rwRegCursorItemOnPg]);
   IO1[rwRegScratch] = 0;  //the answer until proven otherwise
   if (IO1[rWRegCurrMenuWAIT] == rmtTeensy)
   {
      SendMsgPrintfln(PSTR(MsgText "%s\r\rSelect a file or folder\ron SD or USB\r"), Header);
      return false;
   }

   const StructMenuItem *Item = &MenuSource[SelItemFullIdx];
   const size_t DirLen = strlen(DriveDirPath);
   if ((DirLen && DriveDirPath[DirLen-1] == '*') ||  //a disk image's entries, not files on the drive
       Item->ItemType == rtNone || strcmp(Item->Name, UpDirString) == 0)
   {
      SendMsgPrintfln(PSTR(MsgText "%s\r\rSelect a file or folder\ron SD or USB\r"), Header);
      return false;
   }

   const bool Fits = FileOpsJoin(Path, Size, DriveDirPath, SelectedDriveName());
   SendMsgPrintfln(PSTR(MsgText "%s\r" MsgValue "%s:%s\r" MsgText), Header,
                   IO1[rWRegCurrMenuWAIT] == rmtSD ? PSTR("SD") : PSTR("USB"), Fits ? Path : SelectedDriveName());
   if (!Fits)
   {
      SendMsgPrintfln(PSTR("Path too long\r"));
      return false;
   }
   return true;
}

FLASHMEM static void InitMenuFsIO(struct FileOpsIO *IO)
{
   IO->Ctx = SelectedFS();
   IO->Scan = MenuFsScan;
   IO->Remove = MenuFsRemove;
   IO->Exists = MenuFsExists;
   IO->Rename = MenuFsRename;
}

FLASHMEM void DeleteFileCheck()
{
   char Path[MaxNamePathLength];
   SelItemFullIdx = MenuIdxFromRegs(IO1[rwRegCursorItemOnPg]);
   const bool Folder = SelectedIsFolder();
   if (!ShowDriveSelection(Folder ? PSTR("Delete Folder:") : PSTR("Delete File:"), Path, sizeof Path)) return;

   if (!Folder)
   {
      SendMsgPrintfln(PSTR("Delete this file? " MsgKey "y" MsgKeyEnd "/" MsgKey "n" MsgKeyEnd));
      IO1[rwRegScratch] = 1;
      return;
   }

   struct FileOpsIO IO;
   InitMenuFsIO(&IO);
   uint32_t Files, Folders;
   bool Capped;
   char Error[FILEOPS_ERROR_SIZE];
   if (!FileOpsCount(&IO, Path, sizeof Path, &Files, &Folders, &Capped, Error))
   {
      SendMsgPrintfln(PSTR("%s\r"), Error);
      return;
   }
   if (Files + Folders == 0) SendMsgPrintfln(PSTR("Delete this empty folder? " MsgKey "y" MsgKeyEnd "/" MsgKey "n" MsgKeyEnd));
   else
   {
      SendMsgPrintfln(PSTR("It holds " MsgValue "%s%lu file%s and %lu folder%s" MsgText ".\r"), Capped ? PSTR("over ") : PSTR(""),
                      (unsigned long)Files, Files == 1 ? PSTR("") : PSTR("s"), (unsigned long)Folders, Folders == 1 ? PSTR("") : PSTR("s"));
      SendMsgPrintfln(PSTR("Delete it and everything in it? " MsgKey "y" MsgKeyEnd "/" MsgKey "n" MsgKeyEnd));
   }
   IO1[rwRegScratch] = 1;
}

FLASHMEM void DeleteSelectedFile()
{
   char Path[MaxNamePathLength];
   SelItemFullIdx = MenuIdxFromRegs(IO1[rwRegCursorItemOnPg]);
   IO1[rwRegScratch] = 0;
   const bool Folder = SelectedIsFolder();
   //the cursor hasn't moved since the check, so this repeats its answer without a second header
   const size_t DirLen = strlen(DriveDirPath);
   if (IO1[rWRegCurrMenuWAIT] == rmtTeensy || (DirLen && DriveDirPath[DirLen-1] == '*') ||
       MenuSource[SelItemFullIdx].ItemType == rtNone || strcmp(MenuSource[SelItemFullIdx].Name, UpDirString) == 0 ||
       !FileOpsJoin(Path, sizeof Path, DriveDirPath, SelectedDriveName()))
   {
      SendMsgPrintfln(PSTR("Delete failed\r"));
      return;
   }

   FS *sourceFS = SelectedFS();
   if (Folder)
   {
      struct FileOpsIO IO;
      InitMenuFsIO(&IO);
      uint32_t Files, Folders;
      char Error[FILEOPS_ERROR_SIZE];
      if (!FileOpsDeleteTree(&IO, Path, sizeof Path, &Files, &Folders, Error))
      {
         SendMsgPrintfln(PSTR("%s\r"), Error);
         if (Files + Folders) SendMsgPrintfln(PSTR("%lu file%s and %lu folder%s inside\rwere already deleted\r"),
                                              (unsigned long)Files, Files == 1 ? PSTR("") : PSTR("s"),
                                              (unsigned long)Folders, Folders == 1 ? PSTR("") : PSTR("s"));
         return;
      }
   }
   else if (!sourceFS->remove(Path))
   {
      SendMsgPrintfln(PSTR("Delete failed\r"));
      return;
   }

   //LoadDirectory's SetMenu starts the page over; put the cursor back where the item was
   const uint16_t Idx = SelItemFullIdx;
   LoadDirectory(sourceFS);
   SetCursorToItemNum(Idx < NumItemsFull ? Idx : NumItemsFull-1);
   IO1[rwRegScratch] = 1;
}

FLASHMEM static void ShowFileTime(const char *Label, bool Have, const DateTimeFields &Time)
{
   if (!Have) return;  //a drive that keeps no time for it
   char Text[FILEOPS_TIME_TEXT];
   FileOpsTimeText(Text, 1900u + Time.year, Time.mon + 1u, Time.mday, Time.hour, Time.min, Time.sec);
   SendMsgPrintfln(PSTR(MsgText "%s" MsgValue "%s"), Label, Text);
}

FLASHMEM static void ShowFileSize(uint64_t Bytes)
{
   char BytesText[FILEOPS_SIZE_TEXT], BlocksText[FILEOPS_SIZE_TEXT];
   FileOpsBytesText(BytesText, Bytes);
   FileOpsBlocksText(BlocksText, Bytes);
   SendMsgPrintfln(PSTR(MsgText "Size:     " MsgValue "%s\r          %s"), BytesText, BlocksText);
}

// The info page for an item in the Teensy's own flash menu: what it is and how big. Nothing there can be
// renamed or deleted, so rwRegScratch says 2: the page is up, and any key goes back.
FLASHMEM static void TeensyItemInfo()
{
   const StructMenuItem *Item = &MenuSource[SelItemFullIdx];
   if (Item->ItemType == rtNone || strcmp(Item->Name, UpDirString) == 0)
   {
      SendMsgPrintfln(PSTR(MsgText "File Info:\r\rSelect a file or folder\r"));
      return;
   }

   //the flash menu is one level deep: the root, or one of its folders, each named "/Name"
   const char *Folder = PSTR("");
   if (MenuSource != TeensyROMMenu)
      for (size_t Num = 0; Num < sizeof(TeensyROMMenu) / sizeof(TeensyROMMenu[0]); Num++)
         if (MenuSource == (StructMenuItem *)TeensyROMMenu[Num].Code_Image) Folder = TeensyROMMenu[Num].Name;
   const bool IsFolder = Item->ItemType == rtDirectory;
   SendMsgPrintfln(PSTR(MsgText "File Info:\r" MsgValue "TR:%s/%s\r"), Folder, IsFolder ? Item->Name + 1 : Item->Name);

   SendMsgPrintfln(PSTR(MsgText "Type:     " MsgValue "%s"), FileOpsTypeWord(Item->ItemType));
   if (IsFolder)
   {
      //its Size is its own table of entries, the first of them the up-dir entry
      const unsigned long Entries = Item->Size / sizeof(StructMenuItem);
      SendMsgPrintfln(PSTR(MsgText "Holds:    " MsgValue "%lu item%s"), Entries ? Entries - 1 : 0,
                      Entries == 2 ? PSTR("") : PSTR("s"));
   }
   else ShowFileSize(Item->Size);

   SendMsgPrintfln(PSTR(MsgText "\rPress any key to go back"));
   IO1[rwRegScratch] = 2;
}

// The info page for a file inside a D64, D71 or D81: its name, type and size, the blocks its directory entry
// gives at 256 bytes each. Nothing in an image can be renamed or deleted here, so rwRegScratch says 2.
FLASHMEM static void DiskImageItemInfo()
{
   const StructMenuItem *Item = &MenuSource[SelItemFullIdx];
   if (Item->ItemType == rtNone || strcmp(Item->Name, UpDirString) == 0)
   {
      SendMsgPrintfln(PSTR(MsgText "File Info:\r\rSelect a file\r"));
      return;
   }
   const int ImageLen = (int)strlen(DriveDirPath) - 1;  //without the '*' that marks a disk image
   SendMsgPrintfln(PSTR(MsgText "File Info:\r" MsgValue "%s:%.*s\r"),
                   IO1[rWRegCurrMenuWAIT] == rmtSD ? PSTR("SD") : PSTR("USB"), ImageLen, DriveDirPath);
   SendMsgPrintfln(PSTR(MsgText "Name:     " MsgValue "%s"), Item->Name);
   SendMsgPrintfln(PSTR(MsgText "Type:     " MsgValue "%s"), FileOpsTypeWord(Item->ItemType));
   ShowFileSize(Item->Size);
   SendMsgPrintfln(PSTR(MsgText "\rPress any key to go back"));
   IO1[rwRegScratch] = 2;
}

// The info page: what the item is, its size, and its times where the drive keeps them (FAT and exFAT do).
// rwRegScratch is 1 when the page is up and N or DEL can act on the item, 2 when it's up for a look only
// (Teensy memory, and files inside disk images).
FLASHMEM void FileInfo()
{
   char Path[MaxNamePathLength];
   SelItemFullIdx = MenuIdxFromRegs(IO1[rwRegCursorItemOnPg]);
   IO1[rwRegScratch] = 0;
   if (IO1[rWRegCurrMenuWAIT] == rmtTeensy)
   {
      TeensyItemInfo();
      return;
   }
   const size_t DirLen = strlen(DriveDirPath);
   if (DirLen && DriveDirPath[DirLen-1] == '*')  //inside a disk image
   {
      DiskImageItemInfo();
      return;
   }
   if (!ShowDriveSelection(PSTR("File Info:"), Path, sizeof Path)) return;

   const bool Folder = SelectedIsFolder();
   SendMsgPrintfln(PSTR(MsgText "Name:     " MsgValue "%s"), SelectedDriveName());
   File Item = SelectedFS()->open(Path);
   if (!Item)
   {
      SendMsgPrintfln(PSTR(MsgText "Couldn't open it\r"));
      return;
   }
   DateTimeFields Created, Modified;
   const bool HaveCreated = Item.getCreateTime(Created), HaveModified = Item.getModifyTime(Modified);
   const uint64_t Bytes = Item.size();
   Item.close();

   SendMsgPrintfln(PSTR(MsgText "Type:     " MsgValue "%s"),
                   FileOpsTypeWord(Folder ? rtDirectory : MenuSource[SelItemFullIdx].ItemType));
   if (Folder)
   {
      struct FileOpsIO IO;
      InitMenuFsIO(&IO);
      uint32_t Files, Folders;
      bool Capped;
      char Error[FILEOPS_ERROR_SIZE];
      if (FileOpsCount(&IO, Path, sizeof Path, &Files, &Folders, &Capped, Error))
         SendMsgPrintfln(PSTR(MsgText "Holds:    " MsgValue "%s%lu file%s, %lu folder%s"),
                         Capped ? PSTR("over ") : PSTR(""), (unsigned long)Files, Files == 1 ? PSTR("") : PSTR("s"),
                         (unsigned long)Folders, Folders == 1 ? PSTR("") : PSTR("s"));
      else SendMsgPrintfln(PSTR(MsgText "Holds:    " MsgValue "%s"), Error);
   }
   else ShowFileSize(Bytes);
   ShowFileTime(PSTR("Created:  "), HaveCreated, Created);
   ShowFileTime(PSTR("Modified: "), HaveModified, Modified);

   SendMsgPrintfln(PSTR("\r" MsgKey "N" MsgKeyEnd "   Rename\r" MsgKey "DEL" MsgKeyEnd " Delete\r"
                        "Any other key to go back"));
   IO1[rwRegScratch] = 1;
}

FLASHMEM void RenameCheck()
{
   char Path[MaxNamePathLength];
   if (!ShowDriveSelection(PSTR("Rename:"), Path, sizeof Path)) return;
   FileOpsStartTyping(RenameTyped, SelectedDriveName());
   //no line break after the name: the C64's cursor is left at its end, where the editor starts
   SendMsgPrintfln(PSTR(MsgKey "RETURN" MsgKeyEnd " renames, " MsgKey "STOP" MsgKeyEnd " cancels\r\rNew name:\r" MsgValue "%s"),
                   RenameTyped);
   IO1[rwRegScratch] = 1;
}

FLASHMEM void RenameKey()
{
   IO1[rwRegScratch] = FileOpsTypeKey(RenameTyped, IO1[rwRegScratch]);
}

FLASHMEM void RenameSelected()
{
   char From[MaxNamePathLength], To[MaxNamePathLength];
   SelItemFullIdx = MenuIdxFromRegs(IO1[rwRegCursorItemOnPg]);
   IO1[rwRegScratch] = 0;
   const StructMenuItem *Item = &MenuSource[SelItemFullIdx];
   const size_t DirLen = strlen(DriveDirPath);
   if (IO1[rWRegCurrMenuWAIT] == rmtTeensy || (DirLen && DriveDirPath[DirLen-1] == '*') ||
       Item->ItemType == rtNone || strcmp(Item->Name, UpDirString) == 0)
   {
      SendMsgPrintfln(PSTR("Rename failed\r"));
      return;
   }

   const bool Folder = SelectedIsFolder();
   struct FileOpsIO IO;
   InitMenuFsIO(&IO);
   char Error[FILEOPS_ERROR_SIZE];
   switch (FileOpsRename(&IO, DriveDirPath, SelectedDriveName(), RenameTyped, From, To, sizeof From, Error))
   {
      case FileOpsRenameUnchanged:
         IO1[rwRegScratch] = 1;  //nothing to do, straight back to the listing
         return;
      case FileOpsRenameFailed:
         SendMsgPrintfln(PSTR("%s\r"), Error);
         return;
      case FileOpsRenameDone:
         break;
   }

   //the listing is sorted by name, so find the item again under its new one
   const uint16_t Idx = SelItemFullIdx;
   LoadDirectory(SelectedFS());
   uint16_t Found = Idx < NumItemsFull ? Idx : NumItemsFull-1;
   for (uint16_t Num = 0; Num < NumItemsFull; Num++)
   {
      const bool IsFolder = MenuSource[Num].ItemType == rtDirectory;
      if (IsFolder == Folder && strcmp(MenuSource[Num].Name + (IsFolder ? 1 : 0), RenameTyped) == 0)
      {
         Found = Num;
         break;
      }
   }
   SetCursorToItemNum(Found);
   IO1[rwRegScratch] = 1;
}

// The menu's Shift+S on a .sid from the SD card: play it in the installed SIDHost extension
// instead of the built-in player. The host is never installed from here; with none, or
// another one, in the slot, launchInHost says so and nothing reboots.
#if defined(VM_EXTENSIONS_ENABLED)
// Defined in VMLaunch.h, which reaches the main image through DriveDirLoad.ino: later in the
// sketch than this file, which IOHandlers.h includes before any of the sketch's own .ino files.
namespace VmLaunch { static FLASHMEM bool launchInHost(uint8_t source, const char *directory, const char *name, bool *badFile); }
#endif

FLASHMEM void PlaySidInHost()
{
   if (MenuSource[SelItemFullIdx].ItemType != rtFileSID)
   {
      SendMsgPrintfln(PSTR("Select a .sid file"));
      return;
   }
#if defined(VM_EXTENSIONS_ENABLED)
   const size_t PathLen = strlen(DriveDirPath);
   bool BadFile = false;
   if (IO1[rWRegCurrMenuWAIT] != rmtSD)
      SendMsgPrintfln(PSTR("Only SD .sid files play in the extension"));
   else if (PathLen && DriveDirPath[PathLen-1] == '*') //a disk image's entries, not files on the drive
      SendMsgPrintfln(PSTR("Can't play from inside a disk image"));
   else if (!VmLaunch::launchInHost(rmtSD, DriveDirPath, MenuSource[SelItemFullIdx].Name, &BadFile))
   {
      SendMsgPrintfln(PSTR("Select a .sid file"));
      return;
   }
   if (BadFile) return; //the built-in player would refuse it too
#elif defined(Fab04_Features)
   SendMsgPrintfln(PSTR("No extension loader in this firmware."));
#else
   SendMsgPrintfln(PSTR("Only supported on TR+."));
#endif
   SendMsgPrintfln(PSTR("Return plays it in the built-in player"));
}

//Unsized so the static_assert below can compare its length against rsNumStatusTypes
void (*StatusFunction[])() = //match RegStatusTypes order
{
   &MenuChange,          // rsChangeMenu
   &HandleExecution,     // rsStartItem
   &SetRTCfromNet,       // rsSetRTCfromNet
   &C64TODfromRTC,       // rsC64TODfromRTC
   &IOHandlerSelectInit, // rsIOHWSelInit
   &WriteEEPROM,         // rsWriteEEPROM
   &MakeBuildInfoStr,    // rsMakeBuildCPUInfoStr
   &UpDirectory,         // rsUpDirectory
   &SearchForLetter,     // rsSearchForLetter
   &LoadMainSIDforXfer,  // rsLoadSIDforXfer
   &NextPicture,         // rsNextPicture
   &LastPicture,         // rsLastPicture
   &WriteNFCTagCheck,    // rsWriteNFCTagCheck
   &WriteNFCTag,         // rsWriteNFCTag
   &NFCReEnable,         // rsNFCReEnable
   &SetBackgroundSID,    // rsSetBackgroundSID
   &SetAutoLaunch,       // rsSetAutoLaunch
   &ClearAutoLaunch,     // rsClearAutoLaunch
   &NextTextFile,        // rsNextTextFile
   &LastTextFile,        // rsLastTextFile
   &IOHandlerNextInit,   // rsIOHWNextInit, no longer used...
   &MountDxxFile,        // rsMountDxxFile
   &HotKeySetLaunch,     // rsHotKeySetLaunch
   &NetListenInit,       // rsNetListenInit
   &SetKERNALBin,        // rsSetKERNALBin
   &KERNALPreStart,      // rsKERNALPreStart
   &SetREUFile,          // rsSetREUFile
   &MakeFilenameStr,     // rsMakeFilenameStr
   &RTCAdjust,           // rsRTCAdjust
   &ForceEthInit,        // rsForceEthInit
   &ExtPortCheck,        // rsExtPortCheck
   &ExpPortDMA,          // rsExpPortDMA
   &MakeExtHostStr,      // rsMakeExtHostStr
   &UninstallExtHost,    // rsUninstallExtHost
   &ShowExtPackages,     // rsShowExtPackages
   &DeleteFileCheck,     // rsDeleteFileCheck
   &DeleteSelectedFile,  // rsDeleteFile
   &PlaySidInHost,       // rsOpenInHost
   &RenameCheck,         // rsRenameCheck
   &RenameKey,           // rsRenameKey
   &RenameSelected,      // rsRename
   &FileInfo,            // rsFileInfo
};
static_assert(sizeof(StatusFunction) / sizeof(StatusFunction[0]) == rsNumStatusTypes,
              "StatusFunction[] / RegStatusTypes count mismatch");
