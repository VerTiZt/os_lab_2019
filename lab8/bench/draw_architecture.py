ё#!/usr/bin/env python3
import os
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import FancyBboxPatch

REPO_LAB8 = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_PATH = os.path.join(REPO_LAB8, "results", "architecture_hybrid.png")


def draw_box(ax, x, y, w, h, title, subtitle, facecolor, edgecolor="#2c3e50", title_size=10):
    box = FancyBboxPatch(
        (x, y), w, h,
        boxstyle="round,pad=0.02,rounding_size=0.03",
        facecolor=facecolor, edgecolor=edgecolor, linewidth=1.6
    )
    ax.add_patch(box)
    ax.text(x + w / 2, y + h * 0.66, title, ha="center", va="center",
            fontsize=title_size, fontweight="bold", color="#1a252f")
    ax.text(x + w / 2, y + h * 0.30, subtitle, ha="center", va="center",
            fontsize=8.2, color="#2c3e50")


def arrow(ax, x1, y1, x2, y2, label="", color="#34495e", style="-|>", ls="-", lx=0.0, ly=0.02):
    ax.annotate(
        "", xy=(x2, y2), xytext=(x1, y1),
        arrowprops=dict(arrowstyle=style, color=color, lw=1.5, ls=ls, shrinkA=2, shrinkB=2)
    )
    if label:
        ax.text((x1 + x2) / 2 + lx, (y1 + y2) / 2 + ly, label,
                ha="center", va="center", fontsize=7.8, color=color, fontweight="bold")


def main():
    fig, ax = plt.subplots(figsize=(12, 7.2))
    ax.set_xlim(0, 1)
    ax.set_ylim(0, 1)
    ax.axis("off")

    ax.text(0.5, 0.965, "Hybrid Storage Architecture — MediaLab (20 TiB -> 28 TiB/yr, 500k files/day)",
            ha="center", va="center", fontsize=12.5, fontweight="bold", color="#1a252f")

    # Layer 1: Clients
    draw_box(ax, 0.06, 0.80, 0.38, 0.11,
             "MediaLab Services (Native S3 SDK)",
             "Upload, transcoding, web delivery (HTTP/S3 API)", "#d6eaf8")
    draw_box(ax, 0.56, 0.80, 0.38, 0.11,
             "Legacy Render / NLE Tools (POSIX)",
             "FUSE Adapter (s3fs/goofys) only where POSIX path is required", "#ebdef0")

    # Layer 2: Gateway & Control Plane
    draw_box(ax, 0.25, 0.57, 0.50, 0.13,
             "Hybrid Storage Gateway & Tiering Manager",
             "Routing, Admission Control (anti-pollution), SHA-256 verify, W-TinyLFU eviction",
             "#fdebd0", edgecolor="#d35400", title_size=10.5)

    # Metadata DB & Monitoring
    draw_box(ax, 0.04, 0.34, 0.27, 0.15,
             "Metadata DB (PostgreSQL)",
             "object_id, path, tier, sha256, atime\nSync Replica + WAL backup (<=5m)",
             "#d5f5e3", edgecolor="#1e8449")

    draw_box(ax, 0.69, 0.34, 0.27, 0.15,
             "Observability & Alerts",
             "Prometheus + Grafana\nhit_ratio >85%, p95 <100ms, lag <15m",
             "#fcf3cf", edgecolor="#b7950b")

    # Layer 3: Storage Tiers
    draw_box(ax, 0.04, 0.07, 0.28, 0.18,
             "HOT TIER: Local NVMe Cache",
             "5% active set: 1.0 -> 1.4 TiB\n(2.0 TiB RAID-1 NVMe, p95 < 15 ms)\nBounded write-back <= 5 min",
             "#fadbd8", edgecolor="#c0392b")

    draw_box(ax, 0.36, 0.07, 0.28, 0.18,
             "WARM TIER: S3 Object Storage",
             "~70% working set: 14 -> 19.6 TiB\nMinIO / Ceph S3 (Erasure Coding)\nVersioning enabled, SHA-256 ETag",
             "#d6eaf8", edgecolor="#2874a6")

    draw_box(ax, 0.68, 0.07, 0.28, 0.18,
             "COLD TIER: Archive Storage",
             "~25% inactive (>90d): 5 -> 7 TiB\nS3 Glacier / Cold Bucket\nLifecycle auto-transition",
             "#eaeded", edgecolor="#566573")

    # Arrows
    arrow(ax, 0.25, 0.80, 0.42, 0.70, "S3 API")
    arrow(ax, 0.75, 0.80, 0.58, 0.70, "FUSE / POSIX")

    arrow(ax, 0.33, 0.57, 0.20, 0.49, "Lookup / Update", color="#1e8449", lx=-0.06)
    arrow(ax, 0.67, 0.57, 0.80, 0.49, "Metrics", color="#b7950b", lx=0.05)

    arrow(ax, 0.36, 0.57, 0.18, 0.25, "Hot R/W (<100ms)", color="#c0392b", lx=-0.06)
    arrow(ax, 0.50, 0.57, 0.50, 0.25, "Warm Stream / Sync", color="#2874a6", lx=0.06)

    arrow(ax, 0.32, 0.16, 0.36, 0.16, "Flush / Fill", color="#7f8c8d", style="<->", ly=0.03)
    arrow(ax, 0.64, 0.16, 0.68, 0.16, "Lifecycle >90d", color="#566573", ly=0.03)
    arrow(ax, 0.18, 0.34, 0.43, 0.25, "WAL Backup", color="#1e8449", ls="--", ly=0.03)

    fig.tight_layout()
    fig.savefig(OUT_PATH, dpi=180)
    plt.close(fig)
    print(f"Saved architecture diagram: {OUT_PATH}")


if __name__ == "__main__":
    main()
