// Preload shim for test/sybase-cancel-callback.qtest: deterministically triggers a sandbox interrupt at an exact
// point during a TDS commit without sleeps.
//
// Environment variables:
//   W_FIFO        - named pipe; shim writes "x\n" when the target point is reached
//   W_ACK_FIFO    - named pipe; shim reads one line so it resumes only after requestInterrupt() has run
//   W_ARM         - path to a marker file; shim does nothing until it exists
//   W_MODE        - "commit_send": inside ct_send() before calling the real CT-Lib function
//                   "commit_results": inside ct_results() before calling the real CT-Lib function
//                   "between_send_results": inside ct_send() right after the real ct_send() returns
//                   "during_results": inside ct_results() before calling the real CT-Lib function
//   W_CANCEL_FILE - optional path; created if ct_cancel() is called after the interrupt was triggered while W_ARM exists
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool done = false;

static void trigger_interrupt() {
    done = true;
    const char* fifo = getenv("W_FIFO");
    const char* ack_fifo = getenv("W_ACK_FIFO");
    if (fifo) {
        int fd = open(fifo, O_WRONLY);
        if (fd >= 0) {
            if (write(fd, "x\n", 2) < 0) {}
            close(fd);
        }
    }
    if (ack_fifo) {
        int fd = open(ack_fifo, O_RDONLY);
        if (fd >= 0) {
            char buf[16];
            if (read(fd, buf, sizeof(buf)) < 0) {}
            close(fd);
        }
    }
}

extern "C" int ct_cancel(void* conn, void* cmd, int type) {
    using fn_t = int (*)(void*, void*, int);
    static fn_t real = reinterpret_cast<fn_t>(dlsym(RTLD_NEXT, "ct_cancel"));
    const char* cancel_file = getenv("W_CANCEL_FILE");
    const char* arm = getenv("W_ARM");
    if (conn && !cmd && done && cancel_file && arm && !access(arm, F_OK)) {
        int fd = open(cancel_file, O_CREAT | O_WRONLY | O_TRUNC, 0600);
        if (fd >= 0) {
            if (write(fd, "cancel\n", 7) < 0) {}
            close(fd);
        }
        const char* mode = getenv("W_MODE");
        if (mode && !strcmp(mode, "commit_send")) {
            // Avoid blocking in FreeTDS ct_cancel() when ct_send() has not yet transmitted the command
            return 1; // CS_SUCCEED
        }
    }
    return real(conn, cmd, type);
}

extern "C" int ct_send(void* cmd) {
    using fn_t = int (*)(void*);
    static fn_t real = reinterpret_cast<fn_t>(dlsym(RTLD_NEXT, "ct_send"));
    const char* mode = getenv("W_MODE");
    const char* arm = getenv("W_ARM");
    bool armed = !done && mode && arm && !access(arm, F_OK);
    if (armed && !strcmp(mode, "commit_send")) {
        trigger_interrupt();
        return real(cmd);
    }
    int rc = real(cmd);
    if (armed && !strcmp(mode, "between_send_results")) {
        trigger_interrupt();
    }
    return rc;
}

extern "C" int ct_results(void* cmd, int* result_type) {
    using fn_t = int (*)(void*, int*);
    static fn_t real = reinterpret_cast<fn_t>(dlsym(RTLD_NEXT, "ct_results"));
    const char* mode = getenv("W_MODE");
    const char* arm = getenv("W_ARM");
    if (!done && mode && arm && (!strcmp(mode, "commit_results") || !strcmp(mode, "during_results"))
            && !access(arm, F_OK)) {
        trigger_interrupt();
    }
    return real(cmd, result_type);
}
