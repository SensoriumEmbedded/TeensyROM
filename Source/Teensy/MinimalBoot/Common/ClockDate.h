// SPDX-License-Identifier: MIT
// Calendar rules for the RTC: the earliest date it may hold, and moving a date by months.
// The includer provides TimeLib.h and FLASHMEM, so tests/clock_date_harness.cpp can stub both.
#pragma once

//GEOS and the Settings page keep a two-digit year
#define ClockFirstYear   2000
#define ClockLastYear    2099

FLASHMEM uint8_t BuildMonth(const char *Date)
{
   return Date[0] == 'J' ? (Date[1] == 'a' ? 1 : Date[2] == 'n' ? 6 : 7) :
          Date[0] == 'F' ? 2 :
          Date[0] == 'M' ? (Date[2] == 'r' ? 3 : 5) :
          Date[0] == 'A' ? (Date[1] == 'p' ? 4 : 8) :
          Date[0] == 'S' ? 9 :
          Date[0] == 'O' ? 10 :
          Date[0] == 'N' ? 11 : 12;
}

FLASHMEM uint8_t TwoDigits(const char *Text) //__DATE__ pads a one-digit day with a space
{
   return (Text[0] == ' ' ? 0 : Text[0] - '0') * 10 + Text[1] - '0';
}

//Takes __DATE__, "Mmm dd yyyy"
FLASHMEM time_t BuildDateMidnight(const char *Date)
{
   tmElements_t tm = {};
   tm.Day = TwoDigits(Date + 4);
   tm.Month = BuildMonth(Date);
   tm.Year = CalendarYrToTm(TwoDigits(Date + 7) * 100 + TwoDigits(Date + 9));
   return makeTime(tm);
}

//A clock behind the build date is wrong.  The Arduino IDE stamps its builds in local time,
//up to 14 hours ahead of UTC, so a correct clock can be up to a day behind.
FLASHMEM time_t NoEarlierThanBuild(time_t Clock, time_t BuildDate)
{
   return Clock + SECS_PER_DAY < BuildDate ? BuildDate : Clock;
}

FLASHMEM uint8_t DaysInMonth(uint8_t Month, uint16_t Year)
{
   if (Month == 2) return Year % 4 ? 28 : 29; //2000 is a leap year, so every fourth one is in this range
   return 30 + ((Month ^ (Month >> 3)) & 1); //odd months are the long ones, and from August the even ones
}

//Keeps the time of day, and the day unless the new month is too short for it.
//Leaves a date that would go out of range as it was.
FLASHMEM time_t ShiftMonths(time_t Local, int Months)
{
   tmElements_t tm;
   breakTime(Local, tm);
   int Month = tmYearToCalendar(tm.Year) * 12 + tm.Month - 1 + Months;
   int Year = Month / 12;
   if (Year < ClockFirstYear || Year > ClockLastYear) return Local;

   tm.Year = CalendarYrToTm(Year);
   tm.Month = Month % 12 + 1;
   uint8_t LastDay = DaysInMonth(tm.Month, Year);
   if (tm.Day > LastDay) tm.Day = LastDay;
   return makeTime(tm);
}
