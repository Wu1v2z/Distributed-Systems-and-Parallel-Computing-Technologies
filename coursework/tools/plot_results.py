"""Build report figures from results/summary.csv."""

import csv
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.ticker import PercentFormatter

ROOT = Path(__file__).resolve().parents[1]
with (ROOT / "results" / "summary.csv").open(encoding="utf-8", newline="") as file:
    rows = list(csv.DictReader(file))
figures = ROOT / "figures"
figures.mkdir(exist_ok=True)

cases = {
    "small": ("41 біт", "#3572a5"),
    "medium": ("61 біт", "#10836e"),
    "large": ("79 біт", "#a24d20"),
}
plt.rcParams.update({"font.family": "DejaVu Sans", "font.size": 10, "axes.spines.top": False,
                     "axes.spines.right": False, "axes.titleweight": "bold"})
for key, ylabel, title, name in [
    ("mean_total_ms", "Середній час, мс", "Час факторизації", "time"),
    ("speedup", "Прискорення, рази", "Прискорення відносно послідовного режиму", "speedup"),
    ("efficiency", "Ефективність", "Ефективність використання потоків", "efficiency"),
]:
    fig, ax = plt.subplots(figsize=(7.2, 3.3), layout="constrained")
    for case, (label, color) in cases.items():
        selected = [r for r in rows if r["case"] == case]
        by_team = [r for r in selected if r["mode"] == "openmp"]
        ax.plot([int(r["threads"]) for r in by_team], [float(r[key]) for r in by_team],
                ".-", color=color, linewidth=1.6, label=label)
        if key == "mean_total_ms":
            ax.axhline(float(selected[0][key]), color=color, alpha=.5, linestyle=":")
    if key == "efficiency":
        ax.yaxis.set_major_formatter(PercentFormatter(1))
    if key == "speedup":
        ax.axhline(1, color="#555555", linewidth=.8, linestyle=":")
    ax.set(title=title, xlabel="Кількість потоків OpenMP", ylabel=ylabel,
           xticks=[1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20])
    ax.grid(axis="y", alpha=.2)
    ax.legend(frameon=False, ncol=2)
    fig.savefig(figures / f"{name}.png", dpi=200)
    plt.close(fig)
