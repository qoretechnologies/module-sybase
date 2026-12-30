#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
"""Unit tests for SybaseTlsOptions.h covering both the sybase and freetds drivers (qore#9898)."""

import os
import subprocess
import tempfile
import unittest

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC_DIR = os.path.join(REPO_ROOT, "src")

HARNESS_CPP = r"""
#include "SybaseTlsOptions.h"

#include <cassert>
#include <cstdlib>
#include <iostream>
#include <string>

static void expect_ok(bool is_sybase, SybaseSslMode mode, const std::string& ca) {
    std::string err = "untouched";
    int rc = sybase_check_tls_options(is_sybase, mode, ca, err);
    if (rc != 0) {
        std::cerr << "FAIL: expected rc=0 for is_sybase=" << is_sybase
                  << " mode=" << static_cast<int>(mode) << " got rc=" << rc
                  << " err=" << err << "\n";
        std::exit(1);
    }
}

static void expect_err(bool is_sybase, SybaseSslMode mode, const std::string& ca,
        const char* must_contain_1, const char* must_contain_2) {
    std::string err;
    int rc = sybase_check_tls_options(is_sybase, mode, ca, err);
    if (rc != -1) {
        std::cerr << "FAIL: expected rc=-1 for is_sybase=" << is_sybase
                  << " mode=" << static_cast<int>(mode) << " ca=" << ca << "\n";
        std::exit(1);
    }
    if (err.find(must_contain_1) == std::string::npos
            || err.find(must_contain_2) == std::string::npos) {
        std::cerr << "FAIL: unexpected err for is_sybase=" << is_sybase
                  << " mode=" << static_cast<int>(mode) << ": " << err << "\n";
        std::exit(1);
    }
    if (err.find("CS_SEC_ENCRYPTION") != std::string::npos) {
        std::cerr << "FAIL: err must not mention CS_SEC_ENCRYPTION: " << err << "\n";
        std::exit(1);
    }
}

int main() {
    // Both drivers allow Unset and Prefer without sslrootcert
    for (bool is_sybase : {false, true}) {
        expect_ok(is_sybase, SybaseSslMode::Unset, "");
        expect_ok(is_sybase, SybaseSslMode::Prefer, "");
    }

    // SAP Open Client (sybase): refuse disable, require, verify-ca, verify-full, and sslrootcert
    // naming the 'ssl' keyword in the server's interfaces/directory entry (and libtcl.cfg)
    // and noting that this requires a datasource without host and port
    for (SybaseSslMode mode : {SybaseSslMode::Disable, SybaseSslMode::Require,
                               SybaseSslMode::VerifyCa, SybaseSslMode::VerifyFull}) {
        expect_err(true, mode, "", sybase_ssl_mode_string(mode), "interfaces/directory");
        expect_err(true, mode, "", "'ssl' keyword", "without host and port");
    }
    for (SybaseSslMode mode : {SybaseSslMode::Unset, SybaseSslMode::Prefer, SybaseSslMode::Require}) {
        expect_err(true, mode, "/etc/ssl/certs/ca-certificates.crt", "sslrootcert", "without host and port");
    }

    // FreeTDS (freetds): refuse disable, require, verify-ca, verify-full, and sslrootcert
    // naming freetds.conf and [global] for host/port datasources
    for (SybaseSslMode mode : {SybaseSslMode::Disable, SybaseSslMode::Require,
                               SybaseSslMode::VerifyCa, SybaseSslMode::VerifyFull}) {
        expect_err(false, mode, "", sybase_ssl_mode_string(mode), "freetds.conf");
        expect_err(false, mode, "", "[global]", "freetds.conf");
    }
    for (SybaseSslMode mode : {SybaseSslMode::Unset, SybaseSslMode::Prefer, SybaseSslMode::Require}) {
        expect_err(false, mode, "/etc/ssl/certs/ca-certificates.crt", "sslrootcert", "[global]");
    }

    std::cout << "OK: all sybase and freetds TLS option matrix checks passed\n";
    return 0;
}
"""


class SybaseTlsOptionsTest(unittest.TestCase):
    def test_both_drivers_refusal_matrix(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            src = os.path.join(tmpdir, "test_tls.cpp")
            exe = os.path.join(tmpdir, "test_tls")
            with open(src, "w", encoding="utf-8") as f:
                f.write(HARNESS_CPP)
            cxx = os.environ.get("CXX", "c++")
            res = subprocess.run(
                [cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", f"-I{SRC_DIR}", src, "-o", exe],
                capture_output=True,
                text=True,
            )
            self.assertEqual(res.returncode, 0, f"compile failed:\n{res.stderr}")
            run = subprocess.run([exe], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, f"test failed:\n{run.stderr}\n{run.stdout}")
            self.assertIn("OK:", run.stdout)


if __name__ == "__main__":
    unittest.main()
