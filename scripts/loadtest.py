#!/usr/bin/env python3
"""MagmaPay load smoke (Phase 9, NFR-2/3).

Drives a running API with concurrent workers across three endpoint classes
and reports throughput + latency percentiles per class:

  healthz   GET  /healthz                    (liveness, no auth)
  me        GET  /v1/auth/me                 (authenticated read)
  initiate  POST /v1/payments                (inflow initiation; unique
                                              idempotency keys, mock rail)

Auth: pass --token, or --email/--password (+ --realm/--merchant-code) to log
in first. TOTP-enrolled platform accounts: supply a pre-minted JWT; this
script does not enrol authenticators.

Examples:
  python3 scripts/loadtest.py --base http://127.0.0.1:5555 \\
      --email admin@magmapay.local --password '...' \\
      --merchant-id <uuid> --concurrency 20 --seconds 15

NFR-2 targets (excluding rail provider time): inflow initiation p95 < 500ms,
dashboard/auth reads well under 1.5s. NFR-3 (200 TPS peak) is a production
capacity target: divide the measured single-instance TPS by node count to
size the fleet (see docs/OPERATIONS.md). Exit code 0 when no request errors.
"""

import argparse
import json
import os
import statistics
import sys
import threading
import time
import urllib.error
import urllib.request
import uuid


def call(base, method, path, body=None, token=None, timeout=30):
    data = None if body is None else json.dumps(body).encode()
    req = urllib.request.Request(base + path, data=data, method=method)
    if body is not None:
        req.add_header("Content-Type", "application/json")
    if token:
        req.add_header("Authorization", "Bearer " + token)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return r.status, r.read().decode()
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode()
    except Exception as e:  # connection reset, timeout, ...
        return 0, str(e)


class Stats:
    def __init__(self):
        self.lock = threading.Lock()
        self.lat = []
        self.errors = 0
        self.ok = 0

    def record(self, ms, ok):
        with self.lock:
            self.lat.append(ms)
            if ok:
                self.ok += 1
            else:
                self.errors += 1

    def report(self, name, seconds):
        if not self.lat:
            print(f"  {name}: no samples")
            return
        xs = sorted(self.lat)

        def pct(p):
            return xs[min(len(xs) - 1, int(p * len(xs)))]

        print(
            f"  {name}: n={len(xs)} ok={self.ok} err={self.errors} "
            f"tps={self.ok / max(seconds, 0.001):.1f} "
            f"p50={pct(0.50):.1f}ms p95={pct(0.95):.1f}ms p99={pct(0.99):.1f}ms "
            f"max={xs[-1]:.1f}ms mean={statistics.mean(xs):.1f}ms"
        )


def worker(base, cfg, deadline, stats_by_class):
    while time.time() < deadline:
        for cls in cfg["classes"]:
            t0 = time.perf_counter()
            if cls == "healthz":
                st, _ = call(base, "GET", "/healthz")
            elif cls == "me":
                st, _ = call(base, "GET", "/v1/auth/me", token=cfg["token"])
            else:  # initiate
                st, _ = call(
                    base,
                    "POST",
                    "/v1/payments",
                    {
                        "merchantId": cfg["merchant_id"],
                        "amountMinor": 100,
                        "currency": "GHS",
                        "customerRef": "loadtest-" + uuid.uuid4().hex[:12],
                        "network": "mtn",
                        "idempotencyKey": "load-" + uuid.uuid4().hex,
                    },
                    token=cfg["token"],
                )
            ms = (time.perf_counter() - t0) * 1000.0
            stats_by_class[cls].record(ms, st in (200, 201))


def login(base, args):
    body = {"realm": args.realm, "email": args.email, "password": args.password}
    if args.realm == "merchant":
        body["merchantCode"] = args.merchant_code
    st, text = call(base, "POST", "/v1/auth/login", body)
    data = json.loads(text).get("data") or {}
    if data.get("token"):
        return data["token"]
    raise SystemExit(
        f"login did not return a token directly (status {st}); "
        "use a non-TOTP account or pass --token with a minted JWT"
    )


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", default="http://127.0.0.1:5555")
    ap.add_argument("--concurrency", type=int, default=20)
    ap.add_argument("--seconds", type=float, default=15)
    ap.add_argument("--token", default=os.environ.get("MP_TOKEN", ""))
    ap.add_argument("--email", default="")
    ap.add_argument("--password", default="")
    ap.add_argument("--realm", default="platform", choices=["platform", "merchant"])
    ap.add_argument("--merchant-code", default="")
    ap.add_argument("--merchant-id", default="", help="required for the initiate class")
    ap.add_argument("--classes", default="healthz,me,initiate")
    args = ap.parse_args()

    token = args.token or (
        login(args.base, args) if args.email else ""
    )
    classes = [c.strip() for c in args.classes.split(",") if c.strip()]
    if "initiate" in classes and not args.merchant_id:
        classes.remove("initiate")
        print("note: --merchant-id not given; skipping initiate class", file=sys.stderr)
    if ("me" in classes or "initiate" in classes) and not token:
        print("error: authenticated classes need --token or login credentials", file=sys.stderr)
        return 2

    cfg = {"token": token, "merchant_id": args.merchant_id, "classes": classes}
    stats = {c: Stats() for c in classes}
    threads = [
        threading.Thread(target=worker, args=(args.base, cfg, time.time() + args.seconds, stats))
        for _ in range(args.concurrency)
    ]
    t0 = time.time()
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    elapsed = time.time() - t0
    print(
        f"loadtest base={args.base} concurrency={args.concurrency} "
        f"elapsed={elapsed:.1f}s classes={','.join(classes)}"
    )
    total_err = 0
    for cls in classes:
        stats[cls].report(cls, elapsed)
        total_err += stats[cls].errors
    return 1 if total_err else 0


if __name__ == "__main__":
    sys.exit(main())
