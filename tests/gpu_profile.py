"""Check a frozen GPU Profiler export against the control.ps1 profiler status reply."""
import csv
import math
from pathlib import Path
from statistics import median

build = Path(__file__).resolve().parents[1] / "build"
with (build / "gpu-profile.csv").open(newline="") as source:
    rows = list(csv.DictReader(source))
reply = dict(item.split("=", 1) for item in (build / "control.reply").read_text().split() if "=" in item)
assert reply["gpuActive"] == "0" and 0 < len(rows) == int(reply["gpuFrames"]) <= 120
columns = [key for key in rows[0] if key.endswith("_ms")]
for i, row in enumerate(rows, 1):
    assert int(row["frame"]) == i and row["mode"] == reply["gpuMode"]
    assert row["width"] + "x" + row["height"] == reply["gpuViewport"]
    assert row["visible_width"] + "x" + row["visible_height"] == reply["gpuVisible"]
    total = sum(float(row[key] or 0) for key in columns if key != "viewport_ms")
    assert math.isclose(total, float(row["viewport_ms"]), abs_tol=1e-8)
for column in columns:
    key = column[:-3]
    values = sorted(float(row[column]) for row in rows if row[column])
    assert len(values) == int(reply[key + "Count"])
    if values:
        assert values[0] >= 0
        for label, expected in [("P50ms", median(values)), ("P95ms", values[math.ceil(.95 * len(values)) - 1])]:
            assert math.isclose(float(reply[key + label]), expected, rel_tol=1e-5), (key, label, expected)
print(f"Verified {len(rows)} GPU frames")
