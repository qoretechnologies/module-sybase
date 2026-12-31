/*
  encoding_helpers.cpp

  Sybase DB layer for QORE
  uses Sybase OpenClient C library

  Qore Programming language

  Copyright (C) 2007 - 2022 Qore Technologies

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

#include <assert.h>
#include <map>
#include <mutex>

#include <ctpublic.h>

#include "sybase.h"
#include "encoding_helpers.h"
#include "connection.h"

//------------------------------------------------------------------------------
typedef std::map<const QoreEncoding*, const char*> rev_encoding_map_t;

static const_encoding_map_t encoding_map;
static rev_encoding_map_t encoding_rmap;

#ifdef DO_MAP
#  error
#endif

#define DO_MAP(a, b) encoding_map[(a)] = (b); encoding_rmap[(b)] = (a);

// See http://infocenter.sybase.com/help/index.jsp?topic=/com.sybase.dc35823_1500/html/uconfig/X29127.htm
// for supported languages
static bool init_encoding_maps() {
  DO_MAP("utf8",     QCS_UTF8);
  DO_MAP("iso_1",    QCS_ISO_8859_1);   // Western Europe Latin
  DO_MAP("iso88592", QCS_ISO_8859_2);   // Central Europe Latin
  DO_MAP("iso88595", QCS_ISO_8859_5);   // Cyrillic
  DO_MAP("iso88596", QCS_ISO_8859_6);   // Arabic
  DO_MAP("iso88597", QCS_ISO_8859_7);   // Greek
  DO_MAP("iso88598", QCS_ISO_8859_8);   // Hebrew
  DO_MAP("iso88599", QCS_ISO_8859_9);   // Turkish
  DO_MAP("iso15",    QCS_ISO_8859_15);  // latin 1 with euro
  DO_MAP("ascii8",   QCS_USASCII);
  DO_MAP("koi8",     QCS_KOI8_R); // Cyrilic
  return 0;
}
static bool encoding_dummy = init_encoding_maps();

#undef DO_MAP

//------------------------------------------------------------------------------
const QoreEncoding* name_to_QoreEncoding(const char* name) {
   const_encoding_map_t::const_iterator it = encoding_map.find(name);
   if (it != encoding_map.end()) return it->second;
   return QEM.findCreate((char*)name);
}

//------------------------------------------------------------------------------
static const char* ENC_NOT_ASCII = "it is not compatible with ASCII";
static const char* ENC_ASCII_BYTE = "a character can hold a byte of an ASCII character that has a meaning in SQL text";
static const char* ENC_UNKNOWN = "the encoding cannot be converted by iconv on this system";

const char* encoding_reads_as_ascii(const QoreEncoding* enc) {
    if (!enc->isAsciiCompat()) {
        return ENC_NOT_ASCII;
    }
    if (enc == QCS_UTF8 || enc == QCS_USASCII) {
        return nullptr;
    }
    // Qore classes an encoding that iconv does not know as a single-byte encoding
    bool single_byte = !enc->isMultiByte() && enc->getMaxCharWidth() == 1;
    static std::mutex results_mutex;
    static std::map<const QoreEncoding*, const char*> results;
    {
        std::lock_guard<std::mutex> lock(results_mutex);
        auto i = results.find(enc);
        if (i != results.end()) {
            return i->second;
        }
    }
    // returns 1 if the bytes are one character, 0 if they are more, -1 if they cannot be converted
    auto one_char = [enc](unsigned char lead, int next) -> int {
        char buf[2] = { static_cast<char>(lead), static_cast<char>(next) };
        QoreString str(buf, next < 0 ? 1 : 2, enc);
        ExceptionSink xsink;
        TempEncodingHelper utf8(str, QCS_UTF8, &xsink);
        if (!utf8) {
            xsink.clear();
            return -1;
        }
        return utf8->length() == 1 ? 1 : 0;
    };
    // the ASCII bytes that have a meaning when the driver reads or quotes SQL text
    static const char significant[] = "'\"[]%-/*";
    const char* rv = nullptr;
    // an encoding that iconv cannot convert at all is refused: a single byte above 0x7f is a character in a
    // single-byte encoding, and a lead byte followed by 0xa1 is one in every double-byte encoding.  In CP949 (UHC),
    // letters can be the second byte of a character; CP950 is a name of Big5
    bool converted = false;
    if (single_byte) {
        for (unsigned b = 0x80; !converted && b <= 0xff; ++b) {
            converted = one_char(b, -1) >= 0;
        }
    }
    for (unsigned lead = 0x80; !single_byte && !rv && lead <= 0xff; ++lead) {
        if (!converted && one_char(lead, 0xa1) >= 0) {
            converted = true;
        }
        for (const char* p = significant; *p; ++p) {
            int r = one_char(lead, static_cast<unsigned char>(*p));
            if (r >= 0) {
                converted = true;
            }
            // the two bytes are one character: the ASCII byte is part of it
            if (r == 1) {
                rv = ENC_ASCII_BYTE;
                break;
            }
        }
    }
    if (!converted) {
        rv = ENC_UNKNOWN;
    }
    std::lock_guard<std::mutex> lock(results_mutex);
    results[enc] = rv;
    return rv;
}

//------------------------------------------------------------------------------
const char* QoreEncoding_to_SybaseName(const QoreEncoding *enc) {
   rev_encoding_map_t::const_iterator it = encoding_rmap.find(enc);
   if (it != encoding_rmap.end()) return it->second;
   return 0;
}

