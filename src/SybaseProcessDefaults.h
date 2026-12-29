/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file SybaseProcessDefaults.h connections that take no login or target from the process */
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

#ifndef _QORE_SYBASE_PROCESS_DEFAULTS_H
#define _QORE_SYBASE_PROCESS_DEFAULTS_H

#include <qore/Qore.h>
#include <qore/QoreSandboxManager.h>

#include <strings.h>

//! Connections that take no login or server target from the process
/** When restricted, server, port, user, and password come only from the datasource (explicit user, db, host, and
    port are required) and never from the process (such as Kerberos tickets or TDSHOST / TDSPORT / TDSQUERY /
    DSQUERY).  FreeTDS still reads its configuration (freetds.conf, TDSVER) for TLS/encryption settings, instance
    name, protocol version, and its log (administrator settings).

    A connection is restricted if sandboxed code, or code acting for it, configured it, or if the datasource has
    the no-process-defaults option.  Code that no sandbox governs is not limited, also if it is parsed with
    restricting parse options (PO_NO_*).
*/
namespace qore_sybase_defaults {

constexpr const char* NoProcessDefaults = "no-process-defaults";

//! Reads a value of the no-process-defaults option
static inline int parse_no_process_defaults(const QoreValue& v, bool& on, ExceptionSink* xsink) {
    switch (v.getType()) {
        case NT_NOTHING:
            on = false;
            return 0;
        case NT_BOOLEAN:
            on = v.getAsBool();
            return 0;
        case NT_INT: {
            int64 i = v.getAsBigInt();
            if (i == 0 || i == 1) {
                on = i;
                return 0;
            }
            break;
        }
        case NT_STRING: {
            QoreStringDataHelper value(v);
            QoreString str(value.c_str(), value.size(), value.getEncoding());
            str.trim();
            static const char* const on_text[] = {"true", "yes", "on", "1"};
            static const char* const off_text[] = {"false", "no", "off", "0"};
            for (const char* t : on_text) {
                if (!strcasecmp(str.c_str(), t)) {
                    on = true;
                    return 0;
                }
            }
            for (const char* t : off_text) {
                if (!strcasecmp(str.c_str(), t)) {
                    on = false;
                    return 0;
                }
            }
            break;
        }
        default:
            break;
    }
    xsink->raiseException("TDS-OPTION-ERROR", "the value of the '%s' option must be a boolean or one of the "
        "texts true, false, yes, no, on, off, 1 and 0", NoProcessDefaults);
    return -1;
}

//! Determines if the options of a datasource ask for a connection that takes no value from the process
static inline int wants_no_process_defaults(const QoreHashNode* opts, bool& on, ExceptionSink* xsink) {
    on = false;
    if (opts) {
        ConstHashIterator hi(opts);
        while (hi.next()) {
            if (!strcasecmp(hi.getKey(), NoProcessDefaults)) {
                bool value;
                if (parse_no_process_defaults(hi.get(), value, xsink)) {
                    return -1;
                }
                on = on || value;
            }
        }
    }
    return 0;
}

#ifdef _QORE_HAS_DATASOURCE_CHOOSER_CALLER_DOMAINS
//! Returns true if sandboxed code, or code acting for it, made an entry of the record of a datasource
static inline bool is_sandboxed_chooser(const QoreDatasourceConnectChoosers& choosers, size_t i,
        ExceptionSink* xsink) {
    // a record that cannot be read is never a permission
    QoreModuleCommandRestrictions r;
    QoreParseOptions caller;
    if (!choosers.getRestrictions(i, r) || !choosers.getCallerDomainRestrictions(i, caller)
        || !choosers.allowsUncontrolledApis(i)) {
        return true;
    }
    ReferenceHolder<QoreSandboxManager> sm(choosers.getPolicyManagerRef(i), xsink);
    if (!sm) {
        return false;
    }
    QoreParseOptions restricting(PO_NO_EXTERNAL_INFO);
    restricting |= QoreParseOptions(PO_NO_FILESYSTEM);
    return r.hasAny(restricting) || caller.hasAny(restricting);
}
#endif

//! Determines if the connection may use values of the process
static inline int check_chooser(const Datasource* ds, bool& host_values, ExceptionSink* xsink) {
    host_values = false;
    {
        bool on;
        if (wants_no_process_defaults(ds->getConnectOptions(), on, xsink)) {
            return -1;
        }
        if (on) {
            return 0;
        }
    }
#if defined(_QORE_HAS_DATASOURCE_CONNECT_CHOOSERS) && defined(_QORE_HAS_DATASOURCE_CHOOSER_CALLER_DOMAINS)
    QoreDatasourceConnectChoosers choosers;
    if (ds->getConnectChoosers(choosers, xsink)) {
        return -1;
    }
    size_t num = choosers.size();
    for (size_t i = 0; i < num; ++i) {
        if (is_sandboxed_chooser(choosers, i, xsink)) {
            return 0;
        }
    }
    host_values = num > 0;
#elif defined(_QORE_HAS_SANDBOX_UNCONTROLLED_API_POLICY)
    host_values = qore_sandbox_allows_uncontrolled_apis(QoreSandboxManagerHelper::Policy);
#else
    host_values = true;
#endif
    return 0;
}

//! Checks that a connection without values of the process has explicit user, host, port, and database
static inline int check_values(const char* username, const char* dbname, const char* hostname, int port,
        ExceptionSink* xsink) {
    if (!username || !*username) {
        xsink->raiseException("TDS-OPTION-ERROR", "the connection has no 'user' value, which must be given, as "
            "the connection cannot use the defaults of the process");
        return -1;
    }
    if (!dbname || !*dbname) {
        xsink->raiseException("TDS-OPTION-ERROR", "the connection has no 'db' value, which must be given, as "
            "the connection cannot use the defaults of the process");
        return -1;
    }
    if (!hostname || !*hostname) {
        xsink->raiseException("TDS-OPTION-ERROR", "the connection has no 'host' value, which must be given, as "
            "the connection cannot use the defaults of the process");
        return -1;
    }
    if (port <= 0) {
        xsink->raiseException("TDS-OPTION-ERROR", "the connection has no 'port' value, which must be given, as "
            "the connection cannot use the defaults of the process");
        return -1;
    }
    return 0;
}

} // namespace qore_sybase_defaults

#endif // _QORE_SYBASE_PROCESS_DEFAULTS_H
