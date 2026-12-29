// SPDX-License-Identifier: MIT
// clock_date_harness: runs the firmware's ClockDate.h on the host. Times are UTC seconds.
//   build <__DATE__>      the build date's midnight
//   floor <clock> <build> the clock after the build-date minimum
//   shift <clock> <n>     the clock moved by n months
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define FLASHMEM
// TimeLib.h's names, over the host's own calendar
#define SECS_PER_DAY 86400
#define tmYearToCalendar(Y) ((Y) + 1970)
#define CalendarYrToTm(Y)   ((Y) - 1970)
typedef struct { uint8_t Second, Minute, Hour, Wday, Day, Month, Year; } tmElements_t;

static void breakTime(time_t Time, tmElements_t &Out)
{
   struct tm Host;
   gmtime_r(&Time, &Host);
   Out = { (uint8_t)Host.tm_sec, (uint8_t)Host.tm_min, (uint8_t)Host.tm_hour, (uint8_t)(Host.tm_wday + 1),
           (uint8_t)Host.tm_mday, (uint8_t)(Host.tm_mon + 1), (uint8_t)(Host.tm_year - 70) };
}

static time_t makeTime(const tmElements_t &In)
{
   struct tm Host = {};
   Host.tm_sec = In.Second;
   Host.tm_min = In.Minute;
   Host.tm_hour = In.Hour;
   Host.tm_mday = In.Day;
   Host.tm_mon = In.Month - 1;
   Host.tm_year = In.Year + 70;
   return timegm(&Host);
}

#include "../MinimalBoot/Common/ClockDate.h"

int main(int argc, char **argv)
{
   time_t Result;
   if (argc == 3 && !strcmp(argv[1], "build")) Result = BuildDateMidnight(argv[2]);
   else if (argc == 4 && !strcmp(argv[1], "floor")) Result = NoEarlierThanBuild(atoll(argv[2]), atoll(argv[3]));
   else if (argc == 4 && !strcmp(argv[1], "shift")) Result = ShiftMonths(atoll(argv[2]), atoi(argv[3]));
   else return 1;
   printf("%lld\n", (long long)Result);
   return 0;
}
