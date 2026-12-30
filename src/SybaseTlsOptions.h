/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file SybaseTlsOptions.h TLS option enforcement checks for sybase and freetds drivers */
/*
    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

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
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
*/

#ifndef _QORE_SYBASE_TLS_OPTIONS_H
#define _QORE_SYBASE_TLS_OPTIONS_H

#include <string>

//! TLS mode requested for a TDS connection (qore#9898)
enum class SybaseSslMode {
    Unset,
    Disable,
    Prefer,
    Require,
    VerifyCa,
    VerifyFull,
};

inline const char* sybase_ssl_mode_string(SybaseSslMode mode) {
    switch (mode) {
        case SybaseSslMode::Disable:    return "disable";
        case SybaseSslMode::Prefer:     return "prefer";
        case SybaseSslMode::Require:    return "require";
        case SybaseSslMode::VerifyCa:   return "verify-ca";
        case SybaseSslMode::VerifyFull: return "verify-full";
        case SybaseSslMode::Unset:
        default:                        return nullptr;
    }
}

//! Validates sslmode and sslrootcert before ct_connect() (qore#9898).
/** This driver does not enforce transport-layer TLS per connection (CS_SEC_ENCRYPTION in SAP Open Client encrypts
    only the login password, not the TDS data stream, and is a no-op in FreeTDS).  Both drivers therefore fail closed
    with TDS-OPTION-ERROR for any mode other than Unset/Prefer and for sslrootcert (a CA file without enforced TLS
    would mislead callers).

    @param is_sybase true for the SAP Open Client ("sybase") driver, false for the FreeTDS ("freetds") driver
    @param mode parsed sslmode value
    @param ssl_root_cert parsed sslrootcert path (empty if unset)
    @param err_msg receives the TDS-OPTION-ERROR description when -1 is returned
    @return 0 if the connection may proceed, -1 if the options must be refused before connecting
*/
inline int sybase_check_tls_options(bool is_sybase, SybaseSslMode mode, const std::string& ssl_root_cert,
        std::string& err_msg) {
    if (!ssl_root_cert.empty()) {
        if (is_sybase) {
            err_msg = "the 'sslrootcert' option cannot be enforced without guaranteed TLS on the Sybase driver; "
                "configure TLS via the 'ssl' keyword in the server's interfaces/directory entry (and libtcl.cfg) "
                "using a datasource without host and port (whose db name is the server's entry)";
        } else {
            err_msg = "the 'sslrootcert' option cannot be enforced by the FreeTDS driver; configure 'cafile' and "
                "TLS in freetds.conf (with host and port, only [global] is certain to apply)";
        }
        return -1;
    }

    switch (mode) {
        case SybaseSslMode::Unset:
        case SybaseSslMode::Prefer:
            return 0;

        case SybaseSslMode::Disable:
        case SybaseSslMode::Require:
        case SybaseSslMode::VerifyCa:
        case SybaseSslMode::VerifyFull: {
            const char* mode_str = sybase_ssl_mode_string(mode);
            if (is_sybase) {
                err_msg = std::string("sslmode '") + mode_str + "' cannot be enforced by the Sybase driver; "
                    "configure TLS via the 'ssl' keyword in the server's interfaces/directory entry (and libtcl.cfg) "
                    "using a datasource without host and port (whose db name is the server's entry)";
            } else {
                err_msg = std::string("sslmode '") + mode_str + "' cannot be enforced by the FreeTDS driver; "
                    "configure TLS in freetds.conf (with host and port, only [global] is certain to apply)";
            }
            return -1;
        }
    }

    return 0;
}

#endif
