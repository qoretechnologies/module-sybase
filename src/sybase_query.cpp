/*
    sybase_query.cpp

    Sybase DB layer for QORE
    uses Sybase OpenClient C library

    Qore Programming language

    Copyright (C) 2007 - 2026 Qore Technologies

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
#include <ctype.h>
#include <string.h>
#include <strings.h>

#include "sybase.h"
#include "sybase_query.h"

// issue #4710: append a T-SQL Unicode (nvarchar) string literal for the given value
// to "out", using the encoding of the SQL text.
//
// Security: the ONLY metacharacter in a T-SQL single-quoted string literal is the
// single quote, escaped by doubling (' -> '').  T-SQL has no backslash escaping and
// single-quoted literals are unaffected by SET QUOTED_IDENTIFIER, so this single,
// total transformation fully neutralizes SQL injection.  The escaper operates on the
// exact byte buffer (size(), not strlen()) so an embedded NUL cannot be used to
// smuggle unescaped content; a value containing a raw NUL (which cannot appear in a
// T-SQL literal at all) is reported so the caller falls back to parameter binding.
//
// returns: 0 = literal appended; 1 = embedded NUL, caller must bind as a parameter;
//          -1 = exception raised
static int append_tsql_nvarchar_literal(QoreString& out, const QoreValue& v,
        const QoreEncoding* enc, ExceptionSink* xsink) {
    QoreStringValueHelper sv(v);
    // emit the literal in the same character encoding as the SQL text
    TempEncodingHelper str(*sv, enc, xsink);
    if (!str) {
        return -1;
    }
    const char* buf = str->c_str();
    size_t len = str->size();
    if (memchr(buf, 0, len)) {
        return 1;
    }
    out.concat("N'");
    for (size_t i = 0; i < len; ++i) {
        char c = buf[i];
        if (c == '\'') {
            out.concat("''");
        } else {
            out.concat(c);
        }
    }
    out.concat('\'');
    return 0;
}

// Skips a delimited token whose closing delimiter is escaped by doubling it, as T-SQL single-quoted strings,
// double-quoted identifiers and strings, and bracketed identifiers are; "s" points after the opening delimiter.
// Returns false if the token is not terminated.
static bool skip_delimited(const char*& s, char close) {
    while (*s) {
        if (*s++ == close) {
            if (*s != close) {
                return true;
            }
            // the delimiter is doubled: it is part of the token
            ++s;
        }
    }
    return false;
}

// The first character has already been consumed. Block comments nest in T-SQL.
// Sets *unterminated to true if a block comment reaches the end of input unclosed.
static bool skip_comment(char ch, const char*& s, bool* unterminated = nullptr) {
    if (ch == '-' && *s == '-') {
        s += strcspn(s, "\r\n");
        return true;
    }
    if (ch != '/' || *s != '*') {
        return false;
    }
    ++s;
    unsigned depth = 1;
    while (*s && depth) {
        if (*s == '/' && s[1] == '*') {
            ++depth;
            s += 2;
        } else if (*s == '*' && s[1] == '/') {
            --depth;
            s += 2;
        } else {
            ++s;
        }
    }
    if (depth && unterminated) {
        *unterminated = true;
    }
    return true;
}

static bool is_name_char(char c) {
    return isalnum(static_cast<unsigned char>(c)) || c == '_';
}

// Return one upper-case word or punctuation character. Do not interpret keywords in
// comments, quoted values or delimited identifiers as transaction control statements.
static std::string next_batch_token(const char*& s) {
    while (*s) {
        char ch = *s++;
        if (isspace(static_cast<unsigned char>(ch))) {
            continue;
        }
        bool unterminated = false;
        if (skip_comment(ch, s, &unterminated)) {
            if (unterminated) {
                return "!";
            }
            continue;
        }
        if (ch == '\'' || ch == '"' || ch == '[') {
            return skip_delimited(s, ch == '[' ? ']' : ch) ? std::string(1, ch) : "!";
        }
        if (!is_name_char(ch)) {
            return std::string(1, ch);
        }
        std::string word;
        word += toupper(static_cast<unsigned char>(ch));
        while (is_name_char(*s)) {
            word += toupper(static_cast<unsigned char>(*s++));
        }
        return word;
    }
    return {};
}

// A session can change the setting even if a later statement fails. Scan the batch
// only if it mentions the option. Keep the uncertainty until connection setup runs again.
bool sybase_query::mayChangeChaining() const {
    for (const char* s = buff(); (s = strpbrk(s, "IiCcAa")); ++s) {
        if (!strncasecmp(s, "implicit_transactions", 21) || !strncasecmp(s, "chained", 7)
                || !strncasecmp(s, "ansi_defaults", 13)) {
            const char* p = buff();
            while (*p) {
                std::string word = next_batch_token(p);
                if (word == "IMPLICIT_TRANSACTIONS" || word == "CHAINED" || word == "ANSI_DEFAULTS") {
                    return true;
                }
            }
            break;
        }
    }
    return false;
}

// The loss path only needs a small positive grammar. Do not guess whether an
// unconsumed word is an alias, a clause or the start of another statement.
namespace {
class SingleStatement {
public:
    explicit SingleStatement(const char* sql) : s(sql), word(next_batch_token(s)) {
    }

    bool nonCommitting(bool chained) {
        while (take(";")) {
        }
        if (!statement(chained)) {
            return false;
        }
        while (take(";")) {
        }
        return word.empty();
    }

    bool isOnlyCommit() {
        while (take(";")) {
        }
        if (!take("COMMIT")) {
            return false;
        }
        if (take("TRAN") || take("TRANSACTION")) {
            if (!word.empty() && word != ";" && !name()) {
                return false;
            }
        } else {
            take("WORK");
        }
        while (take(";")) {
        }
        return word.empty();
    }

private:
    const char* s;
    std::string word;

    bool take(const char* text) {
        if (word != text) {
            return false;
        }
        word = next_batch_token(s);
        return true;
    }

    bool name() {
        if (word.empty() || !(isalpha(static_cast<unsigned char>(word[0])) || word[0] == '_'
                || word == "[" || word == "\"")) {
            return false;
        }
        word = next_batch_token(s);
        return true;
    }

    bool column() {
        if (!name()) {
            return false;
        }
        while (take(".")) {
            if (!name()) {
                return false;
            }
        }
        return true;
    }

    bool number() {
        if (word.empty() || word.find_first_not_of("0123456789") != std::string::npos) {
            return false;
        }
        word = next_batch_token(s);
        return true;
    }

    bool value() {
        if (take("N")) {
            return take("'");
        }
        if (take("'") || take("NULL") || take("DEFAULT")) {
            return true;
        }
        take("-");
        return number() && (!take(".") || number());
    }

    bool values() {
        if (!take("(")) {
            return false;
        }
        do {
            if (!value()) {
                return false;
            }
        } while (take(","));
        return take(")");
    }

    bool assignments() {
        if (!take("SET")) {
            return false;
        }
        do {
            if (!column() || !take("=") || !(value() || column())) {
                return false;
            }
        } while (take(","));
        return true;
    }

    bool where() {
        return !take("WHERE") || (column() && take("=") && value());
    }

    bool statement(bool chained) {
        if (take("SELECT")) {
            // A general SELECT (joins, aggregates, ORDER BY, LIKE, multi-predicate WHERE, etc.) cannot
            // commit unless it contains INTO, a committing/DML/DDL/control keyword, FOR (e.g. FOR UPDATE,
            // treated conservatively as may-commit), or another statement after ';'.
            bool saw_semi = false;
            while (!word.empty()) {
                if (word == ";") {
                    saw_semi = true;
                } else {
                    if (saw_semi) {
                        return false;
                    }
                    if (word == "INTO" || word == "COMMIT" || word == "ROLLBACK" || word == "BEGIN"
                            || word == "EXEC" || word == "EXECUTE" || word == "CALL" || word == "SET"
                            || word == "CREATE" || word == "ALTER" || word == "DROP" || word == "TRUNCATE"
                            || word == "INSERT" || word == "UPDATE" || word == "DELETE" || word == "MERGE"
                            || word == "GRANT" || word == "REVOKE" || word == "DECLARE" || word == "IF"
                            || word == "WHILE" || word == "FOR" || word == "!") {
                        return false;
                    }
                }
                word = next_batch_token(s);
            }
            return true;
        }
        if (take("SET")) {
            return (take("NOCOUNT") || take("XACT_ABORT") || take("ANSI_NULLS")
                || take("ANSI_WARNINGS") || take("QUOTED_IDENTIFIER")) && (take("ON") || take("OFF"));
        }
        if (take("SAVE")) {
            return (take("TRAN") || take("TRANSACTION")) && name();
        }
        if (take("ROLLBACK")) {
            if (take("TRAN") || take("TRANSACTION")) {
                // A following word could start a new statement. Only consume delimited names.
                return word.empty() || word == ";" || take("[") || take("\"");
            }
            take("WORK");
            return true;
        }
        if (!chained) {
            return false;
        }
        if (take("INSERT")) {
            take("INTO");
            if (!column()) {
                return false;
            }
            if (take("(")) {
                do {
                    if (!name()) {
                        return false;
                    }
                } while (take(","));
                if (!take(")")) {
                    return false;
                }
            }
            if (!take("VALUES")) {
                return false;
            }
            do {
                if (!values()) {
                    return false;
                }
            } while (take(","));
            return true;
        }
        if (take("UPDATE")) {
            return column() && assignments() && where();
        }
        if (take("DELETE")) {
            take("FROM");
            return column() && where();
        }
        if (take("MERGE")) {
            take("INTO");
            return column() && take("USING") && column() && take("ON") && column() && take("=") && column()
                && take("WHEN") && take("MATCHED") && take("THEN")
                && (take("DELETE") || (take("UPDATE") && assignments())) && take(";");
        }
        return false;
    }
};
}

bool sybase_query::mayCommit(bool chained) const {
    return !SingleStatement(buff()).nonCommitting(chained);
}

bool sybase_query::isOnlyCommit() const {
    return SingleStatement(buff()).isOnlyCommit();
}

// returns 0=OK, -1=error (exception raised)
// The SQL text is read as T-SQL: placeholders are not recognized in single-quoted strings, double-quoted strings and
// identifiers, bracketed identifiers ([name]) and comments (-- to the end of the line, and /* */, which nest), a
// "::" scope qualifier (as in "schema::name" or "geometry::Point()") is not a placeholder, nor is a ':' that is not
// followed by a name (as after a label), and a '%' that is not followed by a letter is the modulo operator.
int sybase_query::init(const QoreString *cmd_text,
        const QoreListNode *args,
        bool mssql,
        ExceptionSink *xsink)
{
   m_cmd = *cmd_text;

   const char* s = m_cmd.getBuffer();
   // the text of a %s or %d value is pasted into the SQL text, so it is made in the encoding of the text, which is
   // the encoding of the connection: a character without a place there raises an exception before anything is sent
   QoreString tmp(m_cmd.getEncoding());
   while (*s) {
       char ch = *s++;

       if (skip_comment(ch, s)) {
           continue;
       }
       // skip single-quoted strings, double-quoted strings and identifiers, and bracketed identifiers; a doubled
       // closing delimiter is part of the token
       if (ch == '\'' || ch == '"' || ch == '[') {
           if (!skip_delimited(s, ch == '[' ? ']' : ch)) {
               // unterminated string or identifier - return without error; the DB will report it
               return 0;
           }
           continue;
       }

       if (ch == '%') {
           // a '%' that is not followed by a letter is the modulo operator
           if (!isalpha(static_cast<unsigned char>(*s))) {
               continue;
           }
           int offset = s - m_cmd.getBuffer() - 1;
           ch = *s++;
           if (ch == 'v') {
               // issue #4710: with FreeTDS ct-lib there is no parameter type that
               // sends a native NVARCHAR value, so string arguments are converted to
               // the server's single-byte code page and characters outside it are
               // lost/rejected.  For MS SQL Server, inline string values into the SQL
               // text as escaped Unicode N'...' literals instead: the query batch is
               // transmitted as UCS-2 (TDS 7+), so any Unicode value reaches NCHAR/
               // NVARCHAR/NTEXT columns losslessly regardless of the database's
               // default collation, and MS SQL implicitly converts to non-Unicode
               // columns as needed.
               QoreValue pv = args ? args->retrieveEntry(param_list.size()) : QoreValue();
               if (mssql && pv.getType() == NT_STRING) {
                   tmp.clear();
                   int rc = append_tsql_nvarchar_literal(tmp, pv, m_cmd.getEncoding(), xsink);
                   if (rc < 0) {
                       return -1;
                   }
                   if (rc == 0) {
                       // inlined as a literal; mark 'd' so it is not bound as a param
                       param_list.push_back('d');
                       m_cmd.replace(offset, 2, tmp.c_str());
                       s = m_cmd.getBuffer() + offset + tmp.strlen();
                       goto next;
                   }
                   // rc == 1: embedded NUL - fall through to parameter binding
               }

               param_list.push_back('v');
               //param_list.resize(count + 1);
               //param_list[count++].set(PN_VALUE);

               tmp.clear();
               tmp.sprintf("@par%zu", param_list.size());
               m_cmd.replace(offset, 2, tmp.c_str());
               s = m_cmd.getBuffer() + offset + tmp.strlen();
           } else if (ch == 'd') {
               QoreValue v = args ? args->retrieveEntry(param_list.size()) : QoreValue();
               tmp.clear();
               DBI_concat_numeric(&tmp, v);
               m_cmd.replace(offset, 2, tmp.c_str());
               s = m_cmd.getBuffer() + offset + tmp.strlen();

               param_list.push_back('d');
               //param_list.resize(count + 1);
               //param_list[count++].set(PN_NUMERIC);
           } else if (ch == 's') {
               QoreValue v = args ? args->retrieveEntry(param_list.size()) : QoreValue();
               tmp.clear();
               if (DBI_concat_string(&tmp, v, xsink))
                   return -1;
               // all of the value's bytes (text with a zero byte is refused in connection::setupCommand())
               m_cmd.replace(offset, 2, &tmp, xsink);
               if (*xsink) {
                   return -1;
               }
               s = m_cmd.getBuffer() + offset + tmp.size();

               // mark it with a 'd' to ensure it gets skipped
               param_list.push_back('d');
               //param_list.resize(count + 1);
               //param_list[count++].set(PN_NUMERIC);
           } else {
               xsink->raiseException("DBI-EXEC-EXCEPTION",
                       "Only %%v or %%d expected in parameter list");
               return -1;
           }
       } else if (ch == ':') {
           // "::" is a T-SQL scope qualifier, as in "schema::name" or "geometry::Point()", not a placeholder
           if (*s == ':') {
               while (*s == ':') {
                   ++s;
               }
               continue;
           }
           // a ':' that is not followed by a name, such as after a label, is not a placeholder
           if (!is_name_char(*s)) {
               continue;
           }
           // read placeholder name
           int offset = s - m_cmd.getBuffer() - 1;

           const char* placeholder_start = s;
           while (is_name_char(*s)) ++s;
           m_cmd.replace(offset, 1, "@");

           //param_list.resize(count + 1);
           //param_list[count++].set(placeholder_start, s - placeholder_start);

           // is this creating a std::string and then copying it and creating another in the vector?
           //placeholder_list.add(placeholder_start, s - placeholder_start);

           std::string ph(placeholder_start, s - placeholder_start);
           placeholders.push_back(ph);
       }
next:
       ;
   } // while

   //printd(5, "size=%d, m_cmd=%s\n", param_list.size(), m_cmd.getBuffer());
   return 0;
}

