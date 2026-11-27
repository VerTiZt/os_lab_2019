#!/usr/bin/env python3
import csv
import datetime
import errno
import math
import os
import random
import shutil
import statistics
import subprocess
import sys
import time

import boto3
from botocore.config import Config
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import pandas as pd

ENDPOINT = "http://127.0.0.1:9000"
BUCKET = "lab-bucket"
ACCESS_KEY = "labadmin"
SECRET_KEY = os.environ.get("MINIO_ROOT_PASSWORD", "change-this-local-secret-12345")

S3FS_MNT = os.path.expanduser("~/mnt/s3fs")
S3FS_CACHE = "/tmp/s3fs_cache"
GOOFYS_MNT = os.path.expanduser("~/mnt/goofys")

REPO_LAB8 = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RESULTS_DIR = os.path.join(REPO_LAB8, "results")

LARGE_SIZE = 16 * 1024 * 1024   # 16 MiB
SMALL_SIZE = 4 * 1024           # 4 KiB
SMALL_COUNT = 200
RAND_READ_OPS = 100
RAND_WRITE_OPS = 15
REPEATS = 5


def now_iso():
    return datetime.datetime.now(datetime.timezone.utc).isoformat()


def percentile(values, q):
    if not values:
        return float("nan")
    s = sorted(values)
    k = (len(s) - 1) * (q / 100.0)
    f = math.floor(k)
    c = math.ceil(k)
    if f == c:
        return s[int(k)]
    return s[f] * (c - k) + s[c] * (k - f)


def make_s3_client():
    return boto3.client(
        "s3",
        endpoint_url=ENDPOINT,
        aws_access_key_id=ACCESS_KEY,
        aws_secret_access_key=SECRET_KEY,
        region_name="us-east-1",
        config=Config(signature_version="s3v4", s3={"addressing_style": "path"}),
    )


def remount_s3fs(clear_cache=True):
    subprocess.run(["fusermount3", "-uz", S3FS_MNT], check=False, stderr=subprocess.DEVNULL)
    time.sleep(0.2)
    if clear_cache:
        shutil.rmtree(S3FS_CACHE, ignore_errors=True)
        os.makedirs(S3FS_CACHE, exist_ok=True)
    os.makedirs(S3FS_MNT, exist_ok=True)
    subprocess.run([
        "s3fs", BUCKET, S3FS_MNT,
        "-o", f"passwd_file={os.path.expanduser('~/.passwd-s3fs')}",
        "-o", f"url={ENDPOINT}",
        "-o", "use_path_request_style",
        "-o", f"use_cache={S3FS_CACHE}",
    ], check=True)


def remount_goofys():
    subprocess.run(["fusermount3", "-uz", GOOFYS_MNT], check=False, stderr=subprocess.DEVNULL)
    time.sleep(0.2)
    os.makedirs(GOOFYS_MNT, exist_ok=True)
    env = os.environ.copy()
    env["AWS_ACCESS_KEY_ID"] = ACCESS_KEY
    env["AWS_SECRET_ACCESS_KEY"] = SECRET_KEY
    subprocess.run([
        "goofys", "--endpoint", ENDPOINT,
        "--stat-cache-ttl", "10m", "--type-cache-ttl", "10m",
        BUCKET, GOOFYS_MNT,
    ], env=env, check=True)


def cleanup_s3_prefix(s3, prefix="bench/"):
    paginator = s3.get_paginator("list_objects_v2")
    for page in paginator.paginate(Bucket=BUCKET, Prefix=prefix):
        objs = [{"Key": obj["Key"]} for obj in page.get("Contents", [])]
        if objs:
            s3.delete_objects(Bucket=BUCKET, Delete={"Objects": objs})


def add_row(rows, tool, workload, run, cache_state, size_bytes, latency_ms, success, error=""):
    rows.append([
        tool, workload, run, cache_state, 1, size_bytes,
        round(latency_ms, 3) if not math.isnan(latency_ms) else "",
        1 if success else 0, error, now_iso()
    ])


def bench_boto3(s3, rows):
    print("[1/3] Running Native S3 API (boto3)...")
    large_buf = os.urandom(LARGE_SIZE)
    small_bufs = [os.urandom(SMALL_SIZE) for _ in range(SMALL_COUNT)]
    patch_4k = os.urandom(SMALL_SIZE)

    # warmup
    s3.put_object(Bucket=BUCKET, Key="bench/api/warmup.bin", Body=b"warmup")
    s3.get_object(Bucket=BUCKET, Key="bench/api/warmup.bin")["Body"].read()

    # B1: Sequential write (16 MiB x 5)
    for i in range(REPEATS):
        key = f"bench/api/large_{i}.bin"
        t0 = time.perf_counter()
        s3.put_object(Bucket=BUCKET, Key=key, Body=large_buf)
        dt = (time.perf_counter() - t0) * 1000.0
        add_row(rows, "boto3", "B1_SeqWrite", i + 1, "none", LARGE_SIZE, dt, True)

    # B2: Sequential read cold & warm (16 MiB x 5)
    for state in ("cold", "warm"):
        for i in range(REPEATS):
            key = f"bench/api/large_{i}.bin"
            t0 = time.perf_counter()
            data = s3.get_object(Bucket=BUCKET, Key=key)["Body"].read()
            dt = (time.perf_counter() - t0) * 1000.0
            assert len(data) == LARGE_SIZE
            add_row(rows, "boto3", "B2_SeqRead", i + 1, state, LARGE_SIZE, dt, True)

    # B3: Small-file create (200 x 4 KiB)
    for i in range(SMALL_COUNT):
        key = f"bench/api/small/f_{i:04d}.bin"
        t0 = time.perf_counter()
        s3.put_object(Bucket=BUCKET, Key=key, Body=small_bufs[i])
        dt = (time.perf_counter() - t0) * 1000.0
        add_row(rows, "boto3", "B3_SmallCreate", i + 1, "none", SMALL_SIZE, dt, True)

    # B4: Small-file read (200 x 4 KiB)
    for i in range(SMALL_COUNT):
        key = f"bench/api/small/f_{i:04d}.bin"
        t0 = time.perf_counter()
        data = s3.get_object(Bucket=BUCKET, Key=key)["Body"].read()
        dt = (time.perf_counter() - t0) * 1000.0
        assert len(data) == SMALL_SIZE
        add_row(rows, "boto3", "B4_SmallRead", i + 1, "cold", SMALL_SIZE, dt, True)

    # B5: Random read (100 x 4 KiB via Range GET)
    rng = random.Random(42)
    target_key = "bench/api/large_0.bin"
    for i in range(RAND_READ_OPS):
        off = rng.randint(0, LARGE_SIZE - SMALL_SIZE)
        t0 = time.perf_counter()
        chunk = s3.get_object(Bucket=BUCKET, Key=target_key, Range=f"bytes={off}-{off + SMALL_SIZE - 1}")["Body"].read()
        dt = (time.perf_counter() - t0) * 1000.0
        assert len(chunk) == SMALL_SIZE
        add_row(rows, "boto3", "B5_RandomRead", i + 1, "none", SMALL_SIZE, dt, True)

    # B6: Random overwrite (emulated via GET + patch + PUT)
    for i in range(RAND_WRITE_OPS):
        off = rng.randint(0, LARGE_SIZE - SMALL_SIZE)
        t0 = time.perf_counter()
        full = bytearray(s3.get_object(Bucket=BUCKET, Key=target_key)["Body"].read())
        full[off:off + SMALL_SIZE] = patch_4k
        s3.put_object(Bucket=BUCKET, Key=target_key, Body=bytes(full))
        dt = (time.perf_counter() - t0) * 1000.0
        add_row(rows, "boto3", "B6_RandomWrite", i + 1, "none", SMALL_SIZE, dt, True, "EMULATED_RMW")

    # B7: List metadata (200 objects)
    for i in range(REPEATS):
        t0 = time.perf_counter()
        resp = s3.list_objects_v2(Bucket=BUCKET, Prefix="bench/api/small/")
        keys = [o["Key"] for o in resp.get("Contents", [])]
        dt = (time.perf_counter() - t0) * 1000.0
        assert len(keys) == SMALL_COUNT
        add_row(rows, "boto3", "B7_ListMetadata", i + 1, "none", 0, dt, True)


def bench_fuse(tool, mnt_path, step_idx, rows):
    print(f"[{step_idx}/3] Running {tool} on {mnt_path}...")
    base = os.path.join(mnt_path, "bench", tool)
    small_dir = os.path.join(base, "small")
    os.makedirs(small_dir, exist_ok=True)

    large_buf = os.urandom(LARGE_SIZE)
    small_bufs = [os.urandom(SMALL_SIZE) for _ in range(SMALL_COUNT)]
    patch_4k = os.urandom(SMALL_SIZE)

    # B1: Sequential write (16 MiB x 5)
    for i in range(REPEATS):
        fpath = os.path.join(base, f"large_{i}.bin")
        t0 = time.perf_counter()
        with open(fpath, "wb") as f:
            f.write(large_buf)
        dt = (time.perf_counter() - t0) * 1000.0
        add_row(rows, tool, "B1_SeqWrite", i + 1, "none", LARGE_SIZE, dt, True)

    # B2: Sequential read cold (remount/clear cache) & warm
    if tool == "s3fs":
        remount_s3fs(clear_cache=True)
    else:
        remount_goofys()

    for state in ("cold", "warm"):
        for i in range(REPEATS):
            fpath = os.path.join(base, f"large_{i}.bin")
            t0 = time.perf_counter()
            with open(fpath, "rb") as f:
                data = f.read()
            dt = (time.perf_counter() - t0) * 1000.0
            assert len(data) == LARGE_SIZE
            add_row(rows, tool, "B2_SeqRead", i + 1, state, LARGE_SIZE, dt, True)

    # B3: Small-file create (200 x 4 KiB)
    for i in range(SMALL_COUNT):
        fpath = os.path.join(small_dir, f"f_{i:04d}.bin")
        t0 = time.perf_counter()
        with open(fpath, "wb") as f:
            f.write(small_bufs[i])
        dt = (time.perf_counter() - t0) * 1000.0
        add_row(rows, tool, "B3_SmallCreate", i + 1, "none", SMALL_SIZE, dt, True)

    # B4: Small-file read (200 x 4 KiB)
    for i in range(SMALL_COUNT):
        fpath = os.path.join(small_dir, f"f_{i:04d}.bin")
        t0 = time.perf_counter()
        with open(fpath, "rb") as f:
            data = f.read()
        dt = (time.perf_counter() - t0) * 1000.0
        assert len(data) == SMALL_SIZE
        add_row(rows, tool, "B4_SmallRead", i + 1, "warm", SMALL_SIZE, dt, True)

    # B5: Random read (100 x 4 KiB via pread)
    rng = random.Random(42)
    target_path = os.path.join(base, "large_0.bin")
    for i in range(RAND_READ_OPS):
        off = rng.randint(0, LARGE_SIZE - SMALL_SIZE)
        t0 = time.perf_counter()
        fd = os.open(target_path, os.O_RDONLY)
        try:
            chunk = os.pread(fd, SMALL_SIZE, off)
        finally:
            os.close(fd)
        dt = (time.perf_counter() - t0) * 1000.0
        assert len(chunk) == SMALL_SIZE
        add_row(rows, tool, "B5_RandomRead", i + 1, "warm", SMALL_SIZE, dt, True)

    # B6: Random overwrite (15 x 4 KiB via pwrite)
    for i in range(RAND_WRITE_OPS):
        off = rng.randint(0, LARGE_SIZE - SMALL_SIZE)
        t0 = time.perf_counter()
        try:
            fd = os.open(target_path, os.O_RDWR)
            try:
                os.pwrite(fd, patch_4k, off)
            finally:
                os.close(fd)
            dt = (time.perf_counter() - t0) * 1000.0
            add_row(rows, tool, "B6_RandomWrite", i + 1, "none", SMALL_SIZE, dt, True)
        except OSError as exc:
            err_name = errno.errorcode.get(exc.errno, f"ERR_{exc.errno}")
            add_row(rows, tool, "B6_RandomWrite", i + 1, "none", SMALL_SIZE, float("nan"), False, f"UNSUPPORTED({err_name})")
            if exc.errno == errno.ENOTCONN and tool == "goofys":
                remount_goofys()

    # B7: List metadata (200 files)
    for i in range(REPEATS):
        t0 = time.perf_counter()
        entries = os.listdir(small_dir)
        dt = (time.perf_counter() - t0) * 1000.0
        assert len(entries) == SMALL_COUNT
        add_row(rows, tool, "B7_ListMetadata", i + 1, "none", 0, dt, True)


def build_summary_and_charts(raw_csv, summary_csv):
    df = pd.read_csv(raw_csv)
    tools = ["boto3", "s3fs", "goofys"]
    groups = [
        ("B1_SeqWrite", "none", "Sequential Write 16 MiB"),
        ("B2_SeqRead", "cold", "Sequential Read 16 MiB (Cold)"),
        ("B2_SeqRead", "warm", "Sequential Read 16 MiB (Warm)"),
        ("B3_SmallCreate", "none", "Small Create 4 KiB (200x)"),
        ("B4_SmallRead", "cold", "Small Read 4 KiB (200x)"),
        ("B4_SmallRead", "warm", "Small Read 4 KiB (200x)"),
        ("B5_RandomRead", "none", "Random Read 4 KiB (100x)"),
        ("B5_RandomRead", "warm", "Random Read 4 KiB (100x)"),
        ("B6_RandomWrite", "none", "Random Overwrite 4 KiB"),
        ("B7_ListMetadata", "none", "List Metadata (200 objs)"),
    ]

    summary_rows = []
    for wl, cstate, desc in groups:
        for t in tools:
            sub = df[(df["workload"] == wl) & (df["cache_state"] == cstate) & (df["tool"] == t)]
            if sub.empty:
                continue
            ok = sub[sub["success"] == 1]
            if ok.empty:
                err = sub["error"].dropna().iloc[0] if not sub["error"].dropna().empty else "FAIL"
                summary_rows.append({
                    "workload": f"{wl} ({cstate})" if wl == "B2_SeqRead" else wl,
                    "tool": t,
                    "ops": len(sub),
                    "p50_ms": None,
                    "p95_ms": None,
                    "p99_ms": None,
                    "throughput_MiB_s": None,
                    "ops_s": None,
                    "status": err,
                })
            else:
                lats = ok["latency_ms"].astype(float).tolist()
                size_b = ok["size_bytes"].iloc[0]
                mean_s = statistics.mean(lats) / 1000.0
                mb_s = (size_b / (1024 * 1024)) / mean_s if size_b > 0 else 0.0
                ops_s = 1.0 / mean_s
                st = ok["error"].dropna().iloc[0] if not ok["error"].dropna().empty else "SUPPORTED"
                summary_rows.append({
                    "workload": f"{wl} ({cstate})" if wl == "B2_SeqRead" else wl,
                    "tool": t,
                    "ops": len(ok),
                    "p50_ms": round(percentile(lats, 50), 2),
                    "p95_ms": round(percentile(lats, 95), 2),
                    "p99_ms": round(percentile(lats, 99), 2),
                    "throughput_MiB_s": round(mb_s, 2),
                    "ops_s": round(ops_s, 1),
                    "status": st,
                })

    sum_df = pd.DataFrame(summary_rows)
    sum_df.to_csv(summary_csv, index=False)

    colors = {"boto3": "#1f77b4", "s3fs": "#d95f02", "goofys": "#1b9e77"}
    w = 0.25

    # Chart 1: Throughput (MiB/s) for B1/B2
    fig, ax = plt.subplots(figsize=(9, 4.8))
    c1_wls = ["B1_SeqWrite", "B2_SeqRead (cold)", "B2_SeqRead (warm)"]
    c1_lbls = ["B1: Seq Write (16 MiB)", "B2: Seq Read Cold (16 MiB)", "B2: Seq Read Warm (16 MiB)"]
    for idx, t in enumerate(tools):
        vals = []
        for wl in c1_wls:
            r = sum_df[(sum_df["workload"] == wl) & (sum_df["tool"] == t)]
            vals.append(float(r["throughput_MiB_s"].iloc[0]) if not r.empty and pd.notna(r["throughput_MiB_s"].iloc[0]) else 0.0)
        bars = ax.bar([p + (idx - 1) * w for p in range(len(c1_wls))], vals, w, label=t, color=colors[t])
        for b in bars:
            h = b.get_height()
            ax.annotate(f"{h:.1f}", xy=(b.get_x() + b.get_width() / 2, h), xytext=(0, 3), textcoords="offset points", ha="center", fontsize=8)
    ax.set_xticks(range(len(c1_wls)))
    ax.set_xticklabels(c1_lbls)
    ax.set_ylabel("Throughput (MiB/s) — higher is better")
    ax.set_title("Chart 1. Sequential Throughput (B1 Write & B2 Cold/Warm Read)")
    ax.legend()
    ax.grid(axis="y", linestyle="--", alpha=0.4)
    fig.tight_layout()
    fig.savefig(os.path.join(RESULTS_DIR, "chart1_throughput_large.png"), dpi=160)
    plt.close(fig)

    # Chart 2: p50 / p95 / p99 latency for small objects (B3 & B4)
    fig, axes = plt.subplots(1, 2, figsize=(11, 4.8))
    for ax, wl, title in [(axes[0], "B3_SmallCreate", "B3: Small Create (4 KiB)"), (axes[1], "B4_SmallRead", "B4: Small Read (4 KiB)")]:
        sub = sum_df[sum_df["workload"] == wl]
        metrics = ["p50_ms", "p95_ms", "p99_ms"]
        m_lbls = ["p50", "p95", "p99"]
        for idx, t in enumerate(tools):
            row = sub[sub["tool"] == t].iloc[0]
            vals = [float(row[m]) for m in metrics]
            bars = ax.bar([p + (idx - 1) * w for p in range(3)], vals, w, label=t, color=colors[t])
            for b in bars:
                h = b.get_height()
                ax.annotate(f"{h:.1f}", xy=(b.get_x() + b.get_width() / 2, h), xytext=(0, 3), textcoords="offset points", ha="center", fontsize=8)
        ax.set_xticks(range(3))
        ax.set_xticklabels(m_lbls)
        ax.set_ylabel("Latency (ms) — lower is better")
        ax.set_title(title)
        ax.legend()
        ax.grid(axis="y", linestyle="--", alpha=0.4)
    fig.suptitle("Chart 2. Tail Latency Percentiles (p50 / p95 / p99) for Small Objects")
    fig.tight_layout()
    fig.savefig(os.path.join(RESULTS_DIR, "chart2_small_files_latency.png"), dpi=160)
    plt.close(fig)

    # Chart 3: Random Read (B5) — Latency & Ops/s on separate subplots
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(10.5, 4.6))
    b5 = sum_df[sum_df["workload"] == "B5_RandomRead"]
    for idx, t in enumerate(tools):
        row = b5[b5["tool"] == t].iloc[0]
        b1 = ax1.bar([0 + (idx - 1) * w], [float(row["p50_ms"])], w, label=f"{t} p50", color=colors[t], alpha=0.75)
        b2 = ax1.bar([1 + (idx - 1) * w], [float(row["p95_ms"])], w, label=f"{t} p95", color=colors[t])
        for bar in (b1[0], b2[0]):
            h = bar.get_height()
            ax1.annotate(f"{h:.2f}", xy=(bar.get_x() + bar.get_width() / 2, h), xytext=(0, 3), textcoords="offset points", ha="center", fontsize=8)
        b3 = ax2.bar([idx], [float(row["ops_s"])], 0.5, label=t, color=colors[t])
        h3 = b3[0].get_height()
        ax2.annotate(f"{h3:.0f}", xy=(b3[0].get_x() + b3[0].get_width() / 2, h3), xytext=(0, 3), textcoords="offset points", ha="center", fontsize=9)
    ax1.set_xticks([0, 1])
    ax1.set_xticklabels(["p50 Latency", "p95 Latency"])
    ax1.set_ylabel("Latency (ms) — lower is better")
    ax1.set_title("B5 Random Read: Latency (ms)")
    ax1.grid(axis="y", linestyle="--", alpha=0.4)

    ax2.set_xticks(range(len(tools)))
    ax2.set_xticklabels(tools)
    ax2.set_ylabel("Operations / sec (ops/s) — higher is better")
    ax2.set_title("B5 Random Read: Throughput (ops/s)")
    ax2.grid(axis="y", linestyle="--", alpha=0.4)
    fig.suptitle("Chart 3. Random Read Performance (4 KiB chunks inside 16 MiB object)")
    fig.tight_layout()
    fig.savefig(os.path.join(RESULTS_DIR, "chart3_random_read.png"), dpi=160)
    plt.close(fig)

    # Chart 4: Compatibility Matrix Table (B5 / B6 / B7)
    fig, ax = plt.subplots(figsize=(9.5, 3.2))
    ax.axis("off")
    col_labels = ["Workload", "Native S3 API (boto3)", "s3fs (FUSE)", "goofys (FUSE)"]
    table_data = []
    for wl, title in [
        ("B5_RandomRead", "B5: Random Read (4 KiB)"),
        ("B6_RandomWrite", "B6: Random Overwrite (4 KiB)"),
        ("B7_ListMetadata", "B7: List Metadata (200 objs)"),
    ]:
        row_cells = [title]
        for t in tools:
            r = sum_df[(sum_df["workload"] == wl) & (sum_df["tool"] == t)].iloc[0]
            if pd.notna(r["p50_ms"]):
                tag = "EMULATED" if "EMULATED" in str(r["status"]) else "SUPPORTED"
                row_cells.append(f"{tag}\n(p50={r['p50_ms']} ms)")
            else:
                row_cells.append(f"UNSUPPORTED\n({r['status']})")
        table_data.append(row_cells)

    tbl = ax.table(cellText=table_data, colLabels=col_labels, loc="center", cellLoc="center")
    tbl.auto_set_font_size(False)
    tbl.set_fontsize(9)
    tbl.scale(1.0, 2.2)
    for (r_idx, c_idx), cell in tbl.get_celld().items():
        if r_idx == 0:
            cell.set_facecolor("#2b3e50")
            cell.get_text().set_color("white")
            cell.get_text().set_weight("bold")
        elif c_idx > 0:
            txt = cell.get_text().get_text()
            if "UNSUPPORTED" in txt:
                cell.set_facecolor("#fadbd8")
            elif "EMULATED" in txt:
                cell.set_facecolor("#fcf3cf")
            else:
                cell.set_facecolor("#d4efdf")
    ax.set_title("Chart 4. Feature & POSIX Semantics Compatibility Matrix (B5–B7)", pad=12, fontweight="bold")
    fig.tight_layout()
    fig.savefig(os.path.join(RESULTS_DIR, "chart4_compatibility_matrix.png"), dpi=160)
    plt.close(fig)

    return sum_df


def main():
    s3 = make_s3_client()
    cleanup_s3_prefix(s3, "bench/")

    rows = []
    try:
        bench_boto3(s3, rows)
        bench_fuse("s3fs", S3FS_MNT, 2, rows)
        bench_fuse("goofys", GOOFYS_MNT, 3, rows)
    finally:
        cleanup_s3_prefix(s3, "bench/")

    raw_csv = os.path.join(RESULTS_DIR, "benchmark_raw.csv")
    summary_csv = os.path.join(RESULTS_DIR, "benchmark_summary.csv")

    with open(raw_csv, "w", newline="", encoding="utf-8") as f:
        writer = csv.writer(f)
        writer.writerow(["tool", "workload", "run", "cache_state", "concurrency", "size_bytes", "latency_ms", "success", "error", "timestamp"])
        writer.writerows(rows)

    sum_df = build_summary_and_charts(raw_csv, summary_csv)
    print("\n=== BENCHMARK SUMMARY ===")
    print(sum_df.to_string(index=False))
    print(f"\nSaved raw CSV:     {raw_csv}")
    print(f"Saved summary CSV: {summary_csv}")
    print(f"Saved 4 charts in: {RESULTS_DIR}/")
    return 0


if __name__ == "__main__":
    sys.exit(main())
