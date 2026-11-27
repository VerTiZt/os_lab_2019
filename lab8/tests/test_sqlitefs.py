#!/usr/bin/env python3
import errno
import os
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import time

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BINARY = os.path.join(REPO_ROOT, "sqlitefs")


class FSTestRunner:
    def __init__(self):
        self.work_dir = tempfile.mkdtemp(prefix="sqlitefs_test_")
        self.mount_dir = os.path.join(self.work_dir, "mnt")
        self.db_path = os.path.join(self.work_dir, "test.db")
        os.makedirs(self.mount_dir, exist_ok=True)
        self.proc = None
        self.passed = 0
        self.failed = 0

    def start_fs(self):
        cmd = [BINARY, self.mount_dir, "-f", "-s", f"--db={self.db_path}"]
        self.proc = subprocess.Popen(
            cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE
        )
        deadline = time.time() + 5.0
        while time.time() < deadline:
            if os.path.ismount(self.mount_dir):
                return
            if self.proc.poll() is not None:
                err = self.proc.stderr.read().decode("utf-8", errors="replace")
                raise RuntimeError(f"sqlitefs exited early: {err}")
            time.sleep(0.05)
        raise TimeoutError("timed out waiting for FUSE mount")

    def stop_fs(self):
        if os.path.ismount(self.mount_dir):
            subprocess.run(
                ["fusermount3", "-u", self.mount_dir],
                check=False,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
        if self.proc is not None:
            try:
                self.proc.wait(timeout=3.0)
            except subprocess.TimeoutExpired:
                self.proc.terminate()
                self.proc.wait(timeout=2.0)
            self.proc = None

    def cleanup(self):
        self.stop_fs()
        shutil.rmtree(self.work_dir, ignore_errors=True)

    def p(self, rel_path):
        rel_path = rel_path.lstrip("/")
        return os.path.join(self.mount_dir, rel_path) if rel_path else self.mount_dir

    def run_test(self, name, fn):
        try:
            fn()
            self.passed += 1
            print(f"[PASS] {name}")
        except Exception as exc:
            self.failed += 1
            print(f"[FAIL] {name}: {exc}")

    def assert_errno(self, expected_err, fn, *args, **kwargs):
        try:
            fn(*args, **kwargs)
        except OSError as exc:
            if exc.errno != expected_err:
                raise AssertionError(
                    f"expected errno {errno.errorcode.get(expected_err)} "
                    f"({expected_err}), got {errno.errorcode.get(exc.errno)} ({exc.errno})"
                )
            return
        raise AssertionError(
            f"expected OSError({errno.errorcode.get(expected_err)}), but call succeeded"
        )

    def test_01_root_stat_and_readdir(self):
        st = os.stat(self.p("/"))
        assert os.path.stat.S_ISDIR(st.st_mode), "root is not a directory"
        entries = os.listdir(self.p("/"))
        assert entries == [], f"expected empty root, got {entries}"

    def test_02_mkdir_and_readdir(self):
        os.mkdir(self.p("/docs"))
        st = os.stat(self.p("/docs"))
        assert os.path.stat.S_ISDIR(st.st_mode)
        assert "docs" in os.listdir(self.p("/"))

    def test_03_nested_directories(self):
        os.mkdir(self.p("/docs/2026"))
        os.mkdir(self.p("/docs/2026/reports"))
        assert os.path.isdir(self.p("/docs/2026/reports"))

    def test_04_duplicate_names_eexist(self):
        self.assert_errno(errno.EEXIST, os.mkdir, self.p("/docs"))
        fd = os.open(self.p("/docs/unique.txt"), os.O_CREAT | os.O_WRONLY, 0o644)
        os.close(fd)
        self.assert_errno(
            errno.EEXIST,
            os.open,
            self.p("/docs/unique.txt"),
            os.O_CREAT | os.O_EXCL | os.O_WRONLY,
            0o644,
        )

    def test_05_create_write_read(self):
        path = self.p("/docs/hello.txt")
        with open(path, "wb") as f:
            f.write(b"hello FUSE\n")
        assert os.stat(path).st_size == 11
        with open(path, "rb") as f:
            assert f.read() == b"hello FUSE\n"

    def test_06_append_and_partial_overwrite(self):
        path = self.p("/docs/hello.txt")
        with open(path, "ab") as f:
            f.write(b"!")
        fd = os.open(path, os.O_WRONLY)
        try:
            os.pwrite(fd, b"HELLO", 0)
        finally:
            os.close(fd)
        with open(path, "rb") as f:
            assert f.read() == b"HELLO FUSE\n!"

    def test_07_sparse_write_offset_beyond_eof(self):
        path = self.p("/sparse.bin")
        fd = os.open(path, os.O_CREAT | os.O_RDWR, 0o644)
        try:
            written = os.pwrite(fd, b"TAIL", 10)
            assert written == 4
        finally:
            os.close(fd)
        assert os.stat(path).st_size == 14
        with open(path, "rb") as f:
            data = f.read()
        assert data == (b"\x00" * 10) + b"TAIL", f"unexpected sparse content: {data!r}"

    def test_08_read_beyond_eof(self):
        path = self.p("/sparse.bin")
        fd = os.open(path, os.O_RDONLY)
        try:
            assert os.pread(fd, 64, 14) == b""
            assert os.pread(fd, 64, 1000) == b""
        finally:
            os.close(fd)

    def test_09_truncate_shrink_expand_zero(self):
        path = self.p("/docs/hello.txt")
        os.truncate(path, 5)
        with open(path, "rb") as f:
            assert f.read() == b"HELLO"
        os.truncate(path, 8)
        with open(path, "rb") as f:
            assert f.read() == b"HELLO\x00\x00\x00"
        os.truncate(path, 0)
        assert os.stat(path).st_size == 0
        with open(path, "rb") as f:
            assert f.read() == b""

    def test_10_invalid_paths_enoent_and_enotdir(self):
        self.assert_errno(errno.ENOENT, os.stat, self.p("/missing_dir/file.txt"))
        self.assert_errno(errno.ENOENT, os.unlink, self.p("/docs/no_such_file.txt"))
        self.assert_errno(errno.ENOTDIR, os.mkdir, self.p("/docs/hello.txt/sub"))

    def test_11_dir_file_type_errors_eisdir(self):
        self.assert_errno(errno.EISDIR, os.open, self.p("/docs"), os.O_WRONLY)
        self.assert_errno(errno.EISDIR, os.unlink, self.p("/docs"))
        fd = os.open(self.p("/docs"), os.O_RDONLY)
        try:
            self.assert_errno(errno.EISDIR, os.read, fd, 16)
        finally:
            os.close(fd)

    def test_12_rmdir_non_empty_enotempty(self):
        self.assert_errno(errno.ENOTEMPTY, os.rmdir, self.p("/docs"))

    def test_13_unlink_and_rmdir_empty(self):
        os.unlink(self.p("/docs/unique.txt"))
        os.unlink(self.p("/docs/hello.txt"))
        os.rmdir(self.p("/docs/2026/reports"))
        os.rmdir(self.p("/docs/2026"))
        os.rmdir(self.p("/docs"))
        assert not os.path.exists(self.p("/docs"))

    def test_14_max_file_size_efbig(self):
        path = self.p("/too_big.bin")
        fd = os.open(path, os.O_CREAT | os.O_WRONLY, 0o644)
        try:
            self.assert_errno(errno.EFBIG, os.pwrite, fd, b"x", 8 * 1024 * 1024)
        finally:
            os.close(fd)
        os.unlink(path)

    def test_15_persistence_after_restart_and_db_integrity(self):
        os.mkdir(self.p("/persist"))
        os.mkdir(self.p("/persist/nested"))
        file_a = self.p("/persist/note.txt")
        file_b = self.p("/persist/nested/blob.bin")
        payload_b = bytes(range(256)) * 16

        with open(file_a, "wb") as f:
            f.write(b"survives restart\n")
        with open(file_b, "wb") as f:
            f.write(payload_b)

        # штатно размонтируем и убеждаемся, что на хосте папка пуста
        self.stop_fs()
        assert os.listdir(self.mount_dir) == [], "mountpoint not empty after unmount"

        # запускаем демон повторно на той же базе данных
        self.start_fs()
        assert os.path.isdir(self.p("/persist/nested"))
        with open(file_a, "rb") as f:
            assert f.read() == b"survives restart\n"
        with open(file_b, "rb") as f:
            assert f.read() == payload_b

        # размонтируем и проверяем целостность sqlite
        self.stop_fs()
        conn = sqlite3.connect(self.db_path)
        try:
            integrity = conn.execute("PRAGMA integrity_check;").fetchone()[0]
            fk_errors = conn.execute("PRAGMA foreign_key_check;").fetchall()
            assert integrity == "ok", f"sqlite integrity_check failed: {integrity}"
            assert fk_errors == [], f"foreign key violations: {fk_errors}"
        finally:
            conn.close()


def main():
    if not os.path.isfile(BINARY):
        print(f"binary not found: {BINARY}. Run 'make' first.", file=sys.stderr)
        return 1

    runner = FSTestRunner()
    tests = [
        ("01. Root getattr and readdir", runner.test_01_root_stat_and_readdir),
        ("02. Create directory and list", runner.test_02_mkdir_and_readdir),
        ("03. Nested directories", runner.test_03_nested_directories),
        ("04. Duplicate name returns EEXIST", runner.test_04_duplicate_names_eexist),
        ("05. Create, write and read file", runner.test_05_create_write_read),
        ("06. Append and partial overwrite", runner.test_06_append_and_partial_overwrite),
        ("07. Sparse write (offset > EOF) zero-fill", runner.test_07_sparse_write_offset_beyond_eof),
        ("08. Read at/beyond EOF returns empty", runner.test_08_read_beyond_eof),
        ("09. Truncate shrink, expand and zero", runner.test_09_truncate_shrink_expand_zero),
        ("10. Invalid paths return ENOENT/ENOTDIR", runner.test_10_invalid_paths_enoent_and_enotdir),
        ("11. Directory misuse returns EISDIR", runner.test_11_dir_file_type_errors_eisdir),
        ("12. Non-empty rmdir returns ENOTEMPTY", runner.test_12_rmdir_non_empty_enotempty),
        ("13. Unlink file and rmdir empty dir", runner.test_13_unlink_and_rmdir_empty),
        ("14. Exceeding 8 MiB limit returns EFBIG", runner.test_14_max_file_size_efbig),
        ("15. Persistence across restart & SQLite integrity", runner.test_15_persistence_after_restart_and_db_integrity),
    ]

    try:
        runner.start_fs()
        for label, fn in tests:
            runner.run_test(label, fn)
    finally:
        runner.cleanup()

    print(f"\nSummary: {runner.passed} passed, {runner.failed} failed")
    return 0 if runner.failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())