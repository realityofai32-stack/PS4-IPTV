#!/usr/bin/env python3
"""Split a console Validation report into current production results and historical comparison results.

Some Validation steps replay an older engine on purpose, so that a fix can be measured against what it replaced: the
step table in src/screens/console_test_screen.cpp wraps them in ng16() / ng17Way() / fix1Start() / fix1Lights(),
which turn a production behaviour off for that one step (NG16's motion rules, NG17's GPU scheduling, no warm-up, no
light guard). Their verdicts describe the old engine, not the product. This tool finds those steps in the source
(never a hand-kept list), reads the report's results.json (from its folder or its ZIP) and prints the two groups
apart. The verdicts and criteria are the report's own: nothing is re-judged, and the report is never changed.

    tests/release/split_results.py <report folder | report ZIP | results.json> [--json]
Exit code: the number of production steps that failed, crashed or timed out (historical steps never count).
"""
import json
import re
import sys
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
TABLE = REPO / "src/screens/console_test_screen.cpp"
LEGACY = {"ng16": "NG16 motion rules (before NG17)", "ng17Way": "NG17 GPU scheduling (before NG17-FIX1)",
          "fix1Start": "no GPU warm-up (before NG17-FIX2)", "fix1Lights": "NG17-FIX1 light handling (before NG17-FIX2)"}
BAD = ("failed", "crashed", "timed-out", "interrupted")


def historical_steps():
    text = TABLE.read_text(encoding="utf-8")
    found = {}
    for m in re.finditer(r'\{"([a-z0-9-]+)",\s*nullptr,\s*0,\s*(\w+)\(', text):
        if m.group(2) in LEGACY:
            found[m.group(1)] = LEGACY[m.group(2)]
    if not found:
        raise SystemExit(f"no historical steps found in {TABLE}: the step table changed, update this tool")
    return found


def load(arg):
    p = Path(arg)
    if p.is_dir():
        p = p / "results.json"
    if p.suffix == ".zip":
        with zipfile.ZipFile(p) as z:
            return json.loads(z.read(next(n for n in z.namelist() if n.endswith("results.json"))))
    return json.loads(p.read_text(encoding="utf-8"))


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    report = load(sys.argv[1])
    legacy = historical_steps()
    steps = report["steps"]
    hist = [s for s in steps if s["id"] in legacy]
    prod = [s for s in steps if s["id"] not in legacy]
    unknown = sorted(set(legacy) - {s["id"] for s in steps})

    def totals(group):
        t = {}
        for s in group:
            t[s["state"]] = t.get(s["state"], 0) + 1
        return t

    out = {"build": report.get("build"), "session": report.get("session"), "scope": report.get("scope"),
           "production": {"totals": totals(prod),
                          "problems": [{"id": s["id"], "state": s["state"], "detail": s["detail"]}
                                       for s in prod if s["state"] in BAD]},
           "historical": {"totals": totals(hist),
                          "steps": [{"id": s["id"], "state": s["state"], "replays": legacy[s["id"]]} for s in hist]},
           "historical_not_in_report": unknown}
    if "--json" in sys.argv:
        print(json.dumps(out, indent=1, ensure_ascii=False))
    else:
        fmt = lambda t: ", ".join(f"{k} {v}" for k, v in sorted(t.items()))
        print(f"{out['build']} {out['scope']} session {out['session']}")
        print(f"Current production results ({len(prod)} steps): {fmt(out['production']['totals'])}")
        for s in out["production"]["problems"]:
            print(f"  {s['state']:9} {s['id']}: {s['detail'][:160]}")
        print(f"Historical comparison results ({len(hist)} steps; an older engine replayed on purpose, "
              f"not the product): {fmt(out['historical']['totals'])}")
        for s in out["historical"]["steps"]:
            print(f"  {s['state']:9} {s['id']:22} replays {s['replays']}")
        if unknown:
            print(f"  (in the step table but not in this report: {', '.join(unknown)})")
    return sum(1 for s in prod if s["state"] in BAD)


if __name__ == "__main__":
    sys.exit(main())
