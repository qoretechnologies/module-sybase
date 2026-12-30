"""Exercise lost COMMIT replies against a disposable SQL Server instance.

Set QORE_DB_CONNSTR_FREETDS for a disposable TCP server without TLS. The
account must be able to create and drop tables and procedures.
"""
import os
import secrets
import selectors
import shlex
import socket
import subprocess
import threading
import unittest


PROGRAM = r"""
%modern
%requires freetds
hash<auto> config = parse_datasource(ENV.QORE_DB_CONNSTR_FREETDS);
Datasource observer(config);
config.host = "127.0.0.1";
config.port = int(ENV.PROXY_PORT);
string name = ENV.TEST_TABLE;
observer.exec("create table " + name + " (id int primary key)");
observer.commit();
on_exit {
    observer.exec("drop table " + name);
    observer.commit();
}
string proc = name + "_commit";
if (ENV.TEST_API == "procedure") {
    observer.execRaw("create procedure " + proc + " as begin insert into " + name
        + " values (1); commit transaction; end");
    observer.commit();
}
on_exit {
    if (ENV.TEST_API == "procedure") {
        observer.execRaw("drop procedure " + proc);
        observer.commit();
    }
}
Datasource ds(config);
string insert = "insert into " + name + " values (1)";
if (ENV.TEST_API == "auto") {
    ds.setAutoCommit(True);
} else if (ENV.TEST_API == "refused") {
    ds.execRaw("if @@trancount > 0 rollback transaction");
} else if (ENV.TEST_API == "unchained") {
    ds.execRaw("if @@trancount > 0 rollback transaction");
    ds.execRaw(ENV.TEST_SETTING);
} else if (ENV.TEST_API != "insert" && ENV.TEST_API != "batch" && ENV.TEST_API != "procedure") {
    ds.exec(insert);
}
try {
    if (ENV.TEST_API == "batch" || ENV.TEST_API == "procedure" || ENV.TEST_API == "unchained") {
        ds.execRaw(ENV.CUT_COMMAND);
    } else if (ENV.TEST_API == "raw") {
        ds.execRaw(" -- heading\n/* outer /* nested */ */ cOmMiT TRANSACTION");
    } else if (ENV.TEST_API == "refused") {
        ds.execRaw("commit transaction");
    } else if (ENV.TEST_API == "exec") {
        ds.exec("commit");
    } else if (ENV.TEST_API == "statement") {
        AbstractSQLStatement stmt = ds.getSQLStatement();
        stmt.prepare("commit");
        stmt.exec();
    } else if (ENV.TEST_API == "auto" || ENV.TEST_API == "insert") {
        ds.exec(insert);
    } else if (ENV.CUT_COMMAND == "ROLLBACK") {
        ds.rollback();
    } else {
        ds.commit();
    }
    printf("success\n");
} catch (hash<ExceptionInfo> ex) {
    int marker = exists ex.arg.commit_outcome_unknown
        ? (ex.arg.commit_outcome_unknown === True ? 1 : -1) : 0;
    printf("%s %d\n", ex.err, marker);
    try { ds.rollback(); } catch (hash<ExceptionInfo> ignored) {}
}
printf("rows %d\n", observer.selectRow("select count(*) as n from " + name).n);
observer.commit();
"""


def read_exact(sock, size):
    data = bytearray()
    while len(data) < size:
        chunk = sock.recv(size - len(data))
        if not chunk:
            raise EOFError
        data.extend(chunk)
    return bytes(data)


def packet(sock):
    header = read_exact(sock, 8)
    return header + read_exact(sock, int.from_bytes(header[2:4], "big") - 8)


def relay(listener, target, command, cut, events):
    """Relay login traffic unchanged and intercept one short TDS SQL batch."""
    try:
        client, _ = listener.accept()
        # A failed transaction can prompt a reconnect during cleanup. Never leave it in the accept queue.
        listener.close()
        with client, socket.create_connection(target, timeout=15) as server, selectors.DefaultSelector() as sel:
            client.settimeout(15)
            sel.register(client, selectors.EVENT_READ, server)
            sel.register(server, selectors.EVENT_READ, client)
            while True:
                ready = sel.select(15)
                if not ready:
                    raise TimeoutError
                for key, _ in ready:
                    sock = key.fileobj
                    if sock is client and sock.recv(1, socket.MSG_PEEK) == b"\x01":
                        data = packet(client)
                        if data[8:].upper().endswith(command):
                            events.append("request")
                            if cut == "before":
                                return
                            server.sendall(data)
                            packets = [packet(server)]
                            while not packets[-1][1] & 1:
                                packets.append(packet(server))
                            reply = packets[-1]
                            if reply[0] != 4 or reply[-13] not in (0xfd, 0xfe):
                                raise ValueError("expected DONE")
                            events.append("error" if reply[-12] & 2 else "ok")
                            if cut == "after":
                                return
                            client.sendall(b"".join(packets))
                            continue
                    else:
                        data = sock.recv(65536)
                        if not data:
                            return
                    key.data.sendall(data)
    except EOFError:
        pass
    except Exception as exc:
        events.append(type(exc).__name__)


@unittest.skipUnless(os.getenv("QORE_DB_CONNSTR_FREETDS"), "requires a disposable SQL Server server")
class CommitOutcomeTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.qore = shlex.split(os.environ.get("QORE_TEST_COMMAND", "qore")) + ["-b", "--enable-debug", "-"]
        code = r"""
%modern
hash<auto> config = parse_datasource(ENV.QORE_DB_CONNSTR_FREETDS);
printf("%s\n%d\n", config.host, config.port ?? 1433);
"""
        endpoint = subprocess.run(cls.qore, input=code, capture_output=True, text=True, timeout=30, check=True)
        host, port = endpoint.stdout.splitlines()
        cls.target = (host, int(port))

    def check(self, cut, rows, command="COMMIT", api="dbi", unknown=None, setting="SET IMPLICIT_TRANSACTIONS OFF"):
        events = []
        with socket.socket() as listener:
            listener.bind(("127.0.0.1", 0))
            listener.listen()
            listener.settimeout(15)
            env = dict(os.environ, PROXY_PORT=str(listener.getsockname()[1]), CUT_COMMAND=command, TEST_API=api,
                       TEST_SETTING=setting,
                       TEST_TABLE="commit_test_" + secrets.token_hex(8))
            if "{table}" in command:
                command = command.format(table=env["TEST_TABLE"])
                env["CUT_COMMAND"] = command
            if api == "insert":
                command = "INSERT INTO " + env["TEST_TABLE"].upper() + " VALUES (1)"
            args = (listener, self.target, command.upper().encode("utf-16le"), cut, events)
            worker = threading.Thread(target=relay, args=args)
            worker.start()
            try:
                result = subprocess.run(self.qore, input=PROGRAM, text=True,
                                        capture_output=True, env=env, timeout=45)
            finally:
                worker.join(20)
            self.assertFalse(worker.is_alive())
        self.assertEqual(0, result.returncode)
        self.assertEqual(0, len(result.stderr), "unexpected Qore diagnostics")
        expected = ["request"]
        if cut != "before":
            expected.append("error" if cut == "refused" else "ok")
        self.assertEqual(expected, events)
        status, observed = result.stdout.splitlines()
        self.assertEqual("rows " + str(rows), observed)
        if cut == "none":
            self.assertEqual("success", status)
            return
        error, marker = status.split()
        self.assertTrue(error.startswith("TDS-"), error)
        if unknown is None:
            unknown = api not in ("insert", "refused") and command != "ROLLBACK"
        self.assertEqual("1" if unknown else "0", marker)

    def test_connection_refused_before_send(self):
        # Reserve a port without listening, so no client can send a SQL batch.
        with socket.socket() as unused:
            unused.bind(("127.0.0.1", 0))
            env = dict(os.environ, PROXY_PORT=str(unused.getsockname()[1]))
            code = r"""
%modern
%requires freetds
hash<auto> config = parse_datasource(ENV.QORE_DB_CONNSTR_FREETDS);
config.host = "127.0.0.1";
config.port = int(ENV.PROXY_PORT);
try {
    Datasource ds(config);
    ds.execRaw("commit");
} catch (hash<ExceptionInfo> ex) {
    printf("%d\n", exists ex.arg.commit_outcome_unknown);
}
"""
            result = subprocess.run(self.qore, input=code, text=True, capture_output=True, env=env, timeout=30)
        self.assertEqual(0, result.returncode)
        self.assertTrue(result.stdout.strip() == "0")

    def test_before_commit(self):
        self.check("before", 0)

    def test_after_commit(self):
        self.check("after", 1)

    def test_server_refusal(self):
        self.check("refused", 0, "COMMIT TRANSACTION", "refused")

    def test_rollback(self):
        self.check("after", 0, "ROLLBACK")

    def test_sql_commit(self):
        for api in ("raw", "exec", "statement"):
            command = " -- HEADING\n/* OUTER /* NESTED */ */ COMMIT TRANSACTION" if api == "raw" else "COMMIT"
            for cut, rows in (("before", 0), ("after", 1)):
                with self.subTest(api=api, cut=cut):
                    self.check(cut, rows, command, api)

    def test_autocommit(self):
        self.check("after", 1, api="auto")

    def test_uncommitted_insert(self):
        self.check("after", 0, api="insert")

    def test_commit_in_batch(self):
        for suffix in ("; COMMIT", " IF @@TRANCOUNT > 0 COMMIT", " /* comment */ COMMIT"):
            with self.subTest(suffix=suffix):
                self.check("after", 1, "INSERT INTO {table} VALUES (1)" + suffix, "batch")

    def test_procedure(self):
        self.check("after", 1, "EXEC {table}_commit", "procedure")

    def test_disabled_chaining(self):
        self.check("after", 1, "INSERT INTO {table} VALUES (1)", "unchained")

    def test_ansi_defaults(self):
        for state, rows in (("OFF", 1), ("ON", 0)):
            with self.subTest(state=state):
                self.check("after", rows, "INSERT INTO {table} VALUES (1)", "unchained",
                           setting="SET ANSI_DEFAULTS " + state)

    def test_scoped_setting(self):
        # A SET in dynamic SQL is restored when EXEC returns on SQL Server.
        self.check("after", 0, "INSERT INTO {table} VALUES (1)", "unchained", False,
                   "EXEC ('SET IMPLICIT_TRANSACTIONS OFF')")

    def test_batch_classification(self):
        for sql in ("SELECT 'COMMIT; INTO'", "/* COMMIT */ SELECT [INTO] FROM T", "UPDATE T SET I=1",
                    "MERGE T USING S ON T.I=S.I WHEN MATCHED THEN UPDATE SET I=1;",
                    "INSERT INTO T VALUES ('SET IMPLICIT_TRANSACTIONS OFF')",
                    "DELETE FROM T", "SELECT 1; -- PRINT 2", "SELECT * FROM T WHERE I = 1",
                    "SELECT COUNT(*) FROM T A JOIN T B ON A.I = B.I WHERE A.I > 0 ORDER BY 1",
                    "UPDATE T SET I=1 WHERE K=2", "SET NOCOUNT ON", "SAVE TRANSACTION S", "ROLLBACK TRANSACTION"):
            with self.subTest(sql=sql):
                self.check("before", 0, sql, "batch", False)
        for sql in ("SELECT 1 INTO T", "SELECT 1; SELECT 2", "BEGIN TRANSACTION", "DROP TABLE T",
                    "SET IMPLICIT_TRANSACTIONS OFF", "SET CHAINED OFF", "SET ANSI_DEFAULTS ON",
                    "SET ANSI_DEFAULTS OFF", "EXEC P", "SELECT 1 COMMIT", "SELECT 1 EXEC P",
                    "UPDATE T SET I=1 PRINT 2", "SET NOCOUNT ON PRINT 2", "DELETE FROM T PRINT 2",
                    "INSERT INTO T VALUES (1) PRINT 2", "SAVE TRAN S PRINT 2", "ROLLBACK PRINT 2",
                    "MERGE T USING S ON T.I=S.I WHEN MATCHED THEN DELETE; PRINT 2",
                    "SELECT 'unterminated", "SELECT \"unterminated", "SELECT [unterminated",
                    "SELECT /* unterminated"):
            with self.subTest(sql=sql):
                self.check("before", 0, sql, "batch", True)

    def test_success(self):
        self.check("none", 1)


if __name__ == "__main__":
    unittest.main()
