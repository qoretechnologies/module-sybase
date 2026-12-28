/*
    conversions.cpp

    Sybase DB layer for QORE
    uses Sybase OpenClient C library

    Qore Programming language

    Copyright (C) 2007 - 2022 Qore Technologies, s.r.o.

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Lesser General Public
    License as published by the Free Software Foundation; either
    version 2.1 of the License, or (at your option) any later version.

    This library is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
    Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public
    License along with this library; if not, write to the Free Software
    Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
*/

#include <cstypes.h>
#include <ctpublic.h>
#include <assert.h>

#include <string>

#include <cmath>
#include <stdint.h>

#include "sybase.h"
#include "connection.h"
#include "conversions.h"

namespace ss {

// Sybase dates (so the "Sybase epoch") start from 1900-01-01
// 25567 days from 1900-01-01 to 1970-01-01, the start of the Qore 64-bit epoch
static const uint32_t SYB_DAYS_TO_EPOCH = 25567;
static const uint32_t SYB_SECS_TO_EPOCH = (SYB_DAYS_TO_EPOCH * 86400LL);

// number of seconds before the UNIX epoch of 0000-01-01 for CS_BIGDATETIME
/** this value was determined empirically (rather than calculated) from retrieving date 1970-01-01 00:00:00 +00:00
    from MS SQL Server
*/
static const int64_t YEAR_ZERO_SECS = -62167219200;

DateTimeNode* Conversions::TIME_to_DateTime(CS_DATETIME& dt, const AbstractQoreZoneInfo* tz) {
    int64 secs = dt.dttime / 300;

    // use floating point to get more accurate 1/3 s
    double ts = round((double)(dt.dttime - (secs * 300)) * 3.3333333);
    // the value is a local time of the server's time zone (qore#10350)
    return DateTimeNode::makeAbsoluteLocal(tz, secs, (int)ts * 1000);
}

DateTimeNode* Conversions::DATETIME_to_DateTime(CS_DATETIME& dt, const AbstractQoreZoneInfo* tz) {
    int64 secs = dt.dttime / 300;
    // use floating point to get more accurate 1/3 s
    double ts = round((double)(dt.dttime - (secs * 300)) * 3.3333333);
    // the value is a local time of the server's time zone (qore#10350)
    return DateTimeNode::makeAbsoluteLocal(tz, secs + dt.dtdays * 86400ll - SYB_SECS_TO_EPOCH, (int)ts * 1000);
}

DateTimeNode* Conversions::BIGDATETIME_to_DateTime(uint64_t dt, const AbstractQoreZoneInfo* tz) {
    // get seconds
    uint64_t secs = dt / 1000000;
    // get microseconds
    int us = dt - (secs * 1000000);
    // get seconds from the UNIX epoch
    secs += YEAR_ZERO_SECS;
    // we return a time in the local time zone; not in UTC
    return DateTimeNode::makeAbsoluteLocal(tz, secs, us);
}

DateTimeNode* Conversions::BIGDATETIME_UTC_to_DateTime(uint64_t dt, const AbstractQoreZoneInfo* tz) {
    // the value is an instant, given in the time zone of the server
    return DateTimeNode::makeAbsolute(tz, (int64)(dt / 1000000) + YEAR_ZERO_SECS, (int)(dt % 1000000));
}

void Conversions::DateTime_to_offset_text(const DateTime& dt, QoreString& str) {
    qore_tm info;
    dt.getInfo(info);
    // the server has offsets of whole minutes up to 14 hours; a date with another one is written in UTC
    if ((info.utc_secs_east % 60) || info.utc_secs_east > 14 * 3600 || info.utc_secs_east < -14 * 3600) {
        dt.getInfo(nullptr, info);
    }
    int offset = info.utc_secs_east / 60;
    char sign = '+';
    if (offset < 0) {
        sign = '-';
        offset = -offset;
    }
    str.sprintf("%04d-%02d-%02dT%02d:%02d:%02d.%06d%c%02d:%02d", info.year, info.month, info.day, info.hour,
        info.minute, info.second, info.us, sign, offset / 60, offset % 60);
}

uint64_t Conversions::DateTime_to_BIGDATETIME(const DateTime& dt, const AbstractQoreZoneInfo* tz) {
    qore_tm info;
    dt.getInfo(tz, info);
    return (uint64_t)(dt.getEpochSecondsUTC() + info.utc_secs_east - YEAR_ZERO_SECS) * 1000000 + info.us;
}

DateTimeNode* Conversions::BIGTIME_to_DateTime(uint64_t dt, const AbstractQoreZoneInfo* tz) {
    // get seconds
    uint64_t secs = dt / 1000000;
    // get microseconds
    int us = dt - (secs * 1000000);
    // we return a time in the local time zone; not in UTC
    return DateTimeNode::makeAbsoluteLocal(tz, secs, us);
}

DateTimeNode* Conversions::DATE_to_DateTime(int32_t dt, const AbstractQoreZoneInfo* tz) {
    // the number of days is negative before 1900
    int64 secs = dt * 86400ll - SYB_SECS_TO_EPOCH;
    return DateTimeNode::makeAbsoluteLocal(tz, secs, 0);
}

// 9999-12-31 23:59:59 as an epoch offset in seconds
static constexpr int64 SYB_MAX_EPOCH = 253402300799ll;

static int check_epoch(int64 secs, const DateTime &dt, ExceptionSink *xsink) {
    if (secs > SYB_MAX_EPOCH) {
        QoreStringNode *desc = new QoreStringNode("maximum sybase datetime value is 9999-12-31, date passed: ");
        dt.format(*desc, "YYYY-MM-DD");
        xsink->raiseException("TDS-DATE-ERROR", desc);
        return -1;
    }
    // 1753-01-01 00:00:00 has an eopch offset of: -6847804800 seconds
    if (secs < -6847804800ll) {
        QoreStringNode *desc = new QoreStringNode("minumum sybase datetime value is 1753-01-01, date passed: ");
        dt.format(*desc, "YYYY-MM-DD");
        xsink->raiseException("TDS-DATE-ERROR", desc);
        return -1;
    }
    return 0;
}

int Conversions::DateTime_to_DATETIME(const DateTime* dt, CS_DATETIME &out, const AbstractQoreZoneInfo* tz,
        ExceptionSink* xsink) {
    if (dt->isRelative()) {
        xsink->raiseException("TDS-DATE-ERROR", "relative date passed for binding as absolute date");
        return -1;
    }
    // the value is written as a local time of the server's time zone, as it is read (qore#10350)
    DateTime local(*dt);
    local.setZone(tz);
    int64 secs = local.getEpochSeconds();

    if (check_epoch(secs, *dt, xsink)) {
        return -1;
    }

    // the time of day is in units of 1/300 s
#ifdef _QORE_HAS_TIME_ZONES
    int ticks = (int)round((double)dt->getMicrosecond() / 3333.3333333);
#else
    int ticks = (int)round((double)dt->getMillisecond() / 3.3333333);
#endif
    if (ticks >= 300) {
        // rounded up to the next second, which can be on the next day; the last second of the range has no next one
        if (secs < SYB_MAX_EPOCH) {
            ++secs;
            ticks = 0;
        } else {
            ticks = 299;
        }
    }

    // days are rounded down also before 1970, so that the time of day is never negative
    int64 days = secs / 86400;
    if (secs % 86400 < 0) {
        --days;
    }
    out.dtdays = (CS_INT)(days + SYB_DAYS_TO_EPOCH);
    out.dttime = (CS_INT)((secs - days * 86400) * 300 + ticks);

    return 0;
}

DateTimeNode* Conversions::DATETIME4_to_DateTime(CS_DATETIME4& dt, const AbstractQoreZoneInfo* tz) {
    int64 secs = dt.minutes * 60LL + dt.days * 86400LL - SYB_SECS_TO_EPOCH;
    return DateTimeNode::makeAbsoluteLocal(tz, secs, 0);
}

} // namespace ss
