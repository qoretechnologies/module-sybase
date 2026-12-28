/*
  conversions.h

  Sybase DB layer for QORE
  uses Sybase OpenClient C library

  Qore Programming language

  Copyright (C) 2022 Qore Technologies sro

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

#ifndef SYBASE_CONVERSIONS_H_
#define SYBASE_CONVERSIONS_H_

// Conversions between some Sybase and Qore types.

#include <ctpublic.h>

#include "qore/DateTime.h"
#include "qore/DateTimeNode.h"

namespace ss {
class Conversions {
public:
    DLLLOCAL static int DateTime_to_DATETIME(const DateTime* dt, CS_DATETIME& out, const AbstractQoreZoneInfo* tz,
        ExceptionSink* xsink);

    //! writes an absolute date as text with its UTC offset, as the server takes it for a datetimeoffset value
    DLLLOCAL static void DateTime_to_offset_text(const DateTime& dt, QoreString& str);

    DLLLOCAL static DateTimeNode *TIME_to_DateTime(CS_DATETIME &dt, const AbstractQoreZoneInfo *tz);

    DLLLOCAL static DateTimeNode* DATETIME_to_DateTime(CS_DATETIME& dt, const AbstractQoreZoneInfo *tz);

    DLLLOCAL static DateTimeNode* DATETIME4_to_DateTime(CS_DATETIME4& dt, const AbstractQoreZoneInfo* tz);

    DLLLOCAL static DateTimeNode* BIGDATETIME_to_DateTime(uint64_t dt, const AbstractQoreZoneInfo *tz = nullptr);

    //! returns the date for a value in UTC, shown in the given time zone
    DLLLOCAL static DateTimeNode* BIGDATETIME_UTC_to_DateTime(uint64_t dt, const AbstractQoreZoneInfo* tz = nullptr);

    //! returns the local time of the date in the given time zone for CS_BIGDATETIME; no time zone means UTC
    DLLLOCAL static uint64_t DateTime_to_BIGDATETIME(const DateTime& dt, const AbstractQoreZoneInfo* tz);

    DLLLOCAL static DateTimeNode* BIGTIME_to_DateTime(uint64_t dt, const AbstractQoreZoneInfo *tz = nullptr);

    DLLLOCAL static DateTimeNode* DATE_to_DateTime(int32_t dt, const AbstractQoreZoneInfo *tz = nullptr);
};
} // namespace ss

#endif

// EOF

