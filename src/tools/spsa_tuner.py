#!/usr/bin/env python3
"""
Project 3000 - Parallel Timed SPSA Search Parameter Tuner (Phase 4).

Uses `build/spsa_match` (persistent `build/chess_uci` worker pool + full FIDE
chess rules + symmetric adjudication) to calibrate 14 search pruning, LMR,
singular extension, and eval correction-history constants under equal wall-clock
time controls (or fixed nodes), with periodic Baseline A/B validation checkpoints.
"""

import argparse
import json
import math
import os
import random
import signal
import subprocess
import sys
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
UCI_BIN = os.path.join(ROOT, "build", "chess_uci")
MATCH_BIN = os.path.join(ROOT, "build", "spsa_match")

# (name, baseline_default, min_val, max_val, step_c0)
PARAMS = [
    ("RFPBase", 75.0, 40.0, 155.0, 10.0),
    ("RFPImpr", 15.0, 0.0, 40.0, 4.5),
    ("FutMult", 110.0, 50.0, 185.0, 10.0),
    ("FutBase", 70.0, 15.0, 150.0, 10.0),
    ("ProbCutM", 190.0, 100.0, 300.0, 15.0),
    ("AspDelta", 25.0, 10.0, 55.0, 4.0),
    ("SEDepth", 7.0, 5.0, 10.0, 0.8),
    ("SEDblM", 35.0, 15.0, 80.0, 6.0),
    ("HistPrune", 2400.0, 900.0, 5200.0, 280.0),
    ("HistLMRDiv", 8192.0, 3072.0, 16384.0, 900.0),
    ("RazMargin", 240.0, 110.0, 440.0, 24.0),
    ("CorrDiv", 512.0, 192.0, 1024.0, 60.0),
    ("LMRCapDiv", 6144.0, 2048.0, 12288.0, 700.0),
    ("NMPDiv", 6.0, 3.0, 11.0, 1.0),
]

BASELINE_PARAMS = {p[0]: int(round(p[1])) for p in PARAMS}


def _atomic_json(path: str, data: dict):
    if not path:
        return
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    tmp = path + ".tmp"
    with open(tmp, "w") as f:
        json.dump(data, f, indent=2)
    os.replace(tmp, path)


def _format_kv(opts: dict) -> str:
    return " ".join(f"{k}={int(round(v))}" for k, v in opts.items())


def _parse_done(line: str) -> dict:
    parts = line.strip().split()
    if not parts or parts[0] != "DONE":
        raise RuntimeError(f"Unexpected spsa_match response: {line!r}")
    out = {}
    for tok in parts[1:]:
        if "=" not in tok:
            continue
        k, v = tok.split("=", 1)
        if k == "penta":
            out[k] = [int(x) for x in v.split(",")]
        elif k in ("games", "w", "d", "l"):
            out[k] = int(v)
        else:
            out[k] = float(v)
    return out


def _pentanomial_stats(w: int, d: int, l: int, penta: list) -> tuple:
    """Return (score_pct, elo, elo_lo, elo_hi, los_pct) from paired games."""
    n_games = max(1, w + d + l)
    mean = (w + 0.5 * d) / float(n_games)
    n_pairs = max(1, sum(penta))
    p_vals = (0.0, 0.25, 0.5, 0.75, 1.0)
    p_mean = sum((c / float(n_pairs)) * v for c, v in zip(penta, p_vals))
    p_var = sum((c / float(n_pairs)) * ((v - p_mean) ** 2) for c, v in zip(penta, p_vals))
    se = math.sqrt(max(p_var, 1e-9) / float(max(1, n_pairs - 1)))

    def _elo(s: float) -> float:
        sc = max(0.001, min(0.999, s))
        return -400.0 * math.log10((1.0 / sc) - 1.0)

    elo = _elo(mean)
    elo_lo = _elo(mean - 1.96 * se)
    elo_hi = _elo(mean + 1.96 * se)
    z = (mean - 0.5) / max(se, 1e-9)
    los = 50.0 * (1.0 + math.erf(z / math.sqrt(2.0)))
    return round(mean * 100.0, 2), round(elo, 1), round(elo_lo, 1), round(elo_hi, 1), round(los, 1)


def main():
    ap = argparse.ArgumentParser(description="Project 3000 Parallel SPSA Search Tuner")
    ap.add_argument("--threads", type=int, default=6, help="Parallel paired games (6 = 1 per physical core)")
    ap.add_argument("--iters", type=int, default=1000, help="Total SPSA iterations")
    ap.add_argument("--pairs-per-iter", type=int, default=10, help="Opening pairs (2 games each) per SPSA step")
    ap.add_argument("--movetime", type=int, default=None, help="Wall-clock ms per move (default 60 unless --nodes set)")
    ap.add_argument("--nodes", type=int, default=0, help="Fixed nodes per move (used only when --movetime is 0 or unset w/ --nodes)")
    ap.add_argument("--validate-every", type=int, default=50, help="Validate vs Baseline every N iters (0 disables)")
    ap.add_argument("--val-pairs", type=int, default=30, help="Opening pairs (2 games each) per Baseline validation")
    ap.add_argument("--hash", type=int, default=32, help="Per-engine TT Hash MB")
    ap.add_argument("--nnue", default="", help="Path to NNUE file (defaults to data/titan_v6_1024.nnue)")
    ap.add_argument("--resume", action="store_true", help="Resume from existing --out / --status parameters")
    ap.add_argument("--out", default="data/spsa_best.json")
    ap.add_argument("--status", default="data/p3k_spsa_status.json")
    args = ap.parse_args()

    if not os.path.exists(MATCH_BIN):
        sys.stderr.write(f"[SPSA] ERROR: {MATCH_BIN} not found. Run `make spsa_match chess_uci` first.\n")
        sys.exit(1)
    if not os.path.exists(UCI_BIN):
        sys.stderr.write(f"[SPSA] ERROR: {UCI_BIN} not found. Run `make spsa_match chess_uci` first.\n")
        sys.exit(1)

    if args.movetime is not None and args.movetime > 0:
        mode = "time"
        budget = args.movetime
    elif args.movetime is None and args.nodes > 0:
        mode = "nodes"
        budget = args.nodes
    elif args.movetime == 0 and args.nodes > 0:
        mode = "nodes"
        budget = args.nodes
    else:
        mode = "time"
        budget = 60

    if not args.nnue:
        default_v4 = os.path.join(ROOT, "data", "titan_v6_1024.nnue")
        if os.path.exists(default_v4):
            args.nnue = default_v4

    theta = {p[0]: p[1] for p in PARAMS}
    hist = []
    validations = []
    start_iter = 1
    best_val_elo = None
    best_val_los = None
    best_val_iter = 0
    best_params = None

    if args.resume and os.path.exists(args.status):
        try:
            old_st = json.load(open(args.status))
            if isinstance(old_st.get("history"), list):
                hist = list(old_st["history"])
            if isinstance(old_st.get("validations"), list):
                validations = list(old_st["validations"])
            if old_st.get("best_val_elo") is not None:
                best_val_elo = float(old_st["best_val_elo"])
                best_val_los = old_st.get("best_val_los")
                best_val_iter = int(old_st.get("best_val_iter", 0))
            if isinstance(old_st.get("best_params"), dict):
                best_params = {k: int(v) for k, v in old_st["best_params"].items()}
            for k, v in (old_st.get("params") or {}).items():
                if k in theta:
                    theta[k] = float(v)
            prev_it = int(old_st.get("iter", 0))
            if prev_it > 0 and prev_it < args.iters:
                start_iter = prev_it + 1
            print(f"[SPSA] Resumed from status iter={prev_it} -> starting at {start_iter}/{args.iters}")
        except Exception:
            pass
    elif args.resume and os.path.exists(args.out):
        try:
            saved = json.load(open(args.out))
            for k, v in saved.get("params", {}).items():
                if k in theta:
                    theta[k] = float(v)
            print(f"[SPSA] Resumed params from {args.out}")
        except Exception:
            pass

    stop_requested = False
    proc_ref = None

    def _on_sig(signum, _frame):
        nonlocal stop_requested
        stop_requested = True
        if proc_ref is not None and proc_ref.poll() is None:
            try:
                proc_ref.terminate()
            except Exception:
                pass

    signal.signal(signal.SIGTERM, _on_sig)
    signal.signal(signal.SIGINT, _on_sig)

    t0 = time.time()
    rng = random.Random(20261130 + start_iter)

    def _save_best(it: int, rounded: dict):
        # Lock best positive validated checkpoint once Validation > 0.0 Elo vs Baseline;
        # before any positive validation checkpoint, keep saving latest rounded params.
        save_p = rounded
        save_it = it
        if best_params is not None and (best_val_elo is None or best_val_elo > 0.0):
            save_p = best_params
            save_it = best_val_iter or it
        payload = {
            "iter": save_it,
            "mode": mode,
            "budget": budget,
            "val_elo": best_val_elo,
            "val_los": best_val_los,
            "params": save_p,
            "updated_at": time.strftime("%Y-%m-%d %H:%M:%S"),
        }
        _atomic_json(args.out, payload)

    def _write_status(running: bool, it: int, plus_sc: float = 0.0, n_g: int = 0, rounded: dict = None):
        if not args.status:
            return
        os.makedirs(os.path.dirname(args.status) or ".", exist_ok=True)
        last_val = validations[-1] if validations else None
        blob = {
            "ok": True,
            "running": running,
            "mode": mode,
            "budget": budget,
            "movetime": budget if mode == "time" else 0,
            "nodes": budget if mode == "nodes" else 0,
            "pairs_per_iter": args.pairs_per_iter,
            "iter": it,
            "max_iters": args.iters,
            "threads": args.threads,
            "plus_score": round(plus_sc, 1),
            "n_games": n_g,
            "progress_pct": round(100.0 * it / max(1, args.iters), 1),
            "params": rounded or {k: int(round(v)) for k, v in theta.items()},
            "best_params": best_params,
            "best_val_elo": best_val_elo,
            "best_val_los": best_val_los,
            "best_val_iter": best_val_iter,
            "last_val_elo": last_val["elo"] if last_val else None,
            "last_val_los": last_val["los"] if last_val else None,
            "validations": validations[-40:],
            "history": hist[-1500:],
            "elapsed_sec": round(time.time() - t0, 1),
            "updated_at": time.strftime("%Y-%m-%d %H:%M:%S"),
        }
        with open(args.status + ".tmp", "w") as sf:
            json.dump(blob, sf)
        os.replace(args.status + ".tmp", args.status)

    _write_status(True, max(0, start_iter - 1))
    budget_lbl = f"movetime={budget}ms" if mode == "time" else f"nodes={budget}"
    print(
        f"[SPSA] Tuning 14 params | threads={args.threads} | {budget_lbl} | "
        f"pairs/iter={args.pairs_per_iter} ({args.pairs_per_iter * 2}g) | iters={args.iters} | "
        f"val_every={args.validate_every} ({args.val_pairs * 2}g) | nnue={args.nnue or 'default v3'}",
        flush=True,
    )

    match_cmd = [
        MATCH_BIN,
        "--bin", UCI_BIN,
        "--threads", str(args.threads),
        "--hash", str(args.hash),
    ]
    if args.nnue and os.path.exists(args.nnue):
        match_cmd.extend(["--nnue", args.nnue])

    proc = subprocess.Popen(
        match_cmd,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=sys.stderr,
        text=True,
        bufsize=1,
        cwd=ROOT,
    )
    proc_ref = proc

    last_it = max(0, start_iter - 1)
    last_val_it = 0

    def _run_batch(pairs: int, opts_a: dict, opts_b: dict, seed: int) -> dict:
        cmd_line = f"BATCH {pairs} {mode} {budget} {seed} | {_format_kv(opts_a)} | {_format_kv(opts_b)}\n"
        proc.stdin.write(cmd_line)
        proc.stdin.flush()
        while True:
            resp = proc.stdout.readline()
            if not resp:
                if stop_requested:
                    return {}
                raise RuntimeError("spsa_match exited unexpectedly")
            if resp.startswith("DONE "):
                return _parse_done(resp)

    def _run_validation(it: int, rounded: dict):
        nonlocal best_val_elo, best_val_los, best_val_iter, best_params, last_val_it
        seed = 900000 + it * 17
        res = _run_batch(args.val_pairs, rounded, BASELINE_PARAMS, seed)
        if stop_requested or not res:
            return
        sc_pct, elo, elo_lo, elo_hi, los = _pentanomial_stats(res["w"], res["d"], res["l"], res["penta"])
        rec = {
            "iter": it,
            "w": res["w"],
            "d": res["d"],
            "l": res["l"],
            "games": res["games"],
            "score_pct": sc_pct,
            "elo": elo,
            "elo_lo": elo_lo,
            "elo_hi": elo_hi,
            "los": los,
            "depth_tuned": res["depth_a"],
            "depth_base": res["depth_b"],
            "nps_tuned": int(res["nps_a"]),
            "wall": res["wall"],
            "elapsed": round(time.time() - t0, 1),
        }
        validations.append(rec)
        last_val_it = it
        improved = (elo > 0.0) and ((best_val_elo is None) or (elo >= best_val_elo))
        if improved:
            best_val_elo = elo
            best_val_los = los
            best_val_iter = it
            best_params = dict(rounded)
        tag = " ★ NEW BEST vs Baseline" if improved else ""
        print(
            f"[SPSA VAL] Iter {it:4d}/{args.iters} | +{res['w']} ={res['d']} -{res['l']} ({sc_pct:.1f}%) | "
            f"Elo={elo:+.1f} [{elo_lo:+.1f}, {elo_hi:+.1f}] LOS={los:.1f}% | "
            f"depth {res['depth_a']:.2f} vs {res['depth_b']:.2f} ({res['wall']:.0f}s){tag}",
            flush=True,
        )
        _save_best(it, rounded)

    try:
        ready = proc.stdout.readline()
        if not ready or not ready.startswith("READY"):
            raise RuntimeError(f"spsa_match handshake failed: {ready!r}")
        print(f"[SPSA] Persistent pool ready: {ready.strip()}", flush=True)

        # Canonical Spall (1998) SPSA schedule scaled to horizon
        A = max(12.0, 0.12 * float(args.iters))
        for it in range(start_iter, args.iters + 1):
            if stop_requested:
                break

            step_scale = 0.72 * (((A + 1.0) / (A + float(it))) ** 0.602)
            c_scale = 1.0 / (float(it) ** 0.101)
            delta = {p[0]: rng.choice((-1.0, 1.0)) for p in PARAMS}

            plus_opts = {}
            minus_opts = {}
            for name, _iv, lo, hi, c0 in PARAMS:
                ck = c0 * c_scale
                plus_opts[name] = max(lo, min(hi, theta[name] + delta[name] * ck))
                minus_opts[name] = max(lo, min(hi, theta[name] - delta[name] * ck))

            res = _run_batch(args.pairs_per_iter, plus_opts, minus_opts, 10000 + it * 13)
            if stop_requested or not res:
                break

            plus_score = res["score_a"]
            n_games = res["games"]
            diff = (2.0 * plus_score - float(n_games)) / float(max(1, n_games))
            for name, _iv, lo, hi, c0 in PARAMS:
                theta[name] = max(lo, min(hi, theta[name] + step_scale * c0 * diff * delta[name]))

            rounded = {k: int(round(v)) for k, v in theta.items()}
            last_it = it
            hist.append({
                "iter": it,
                "plus_score": round(plus_score, 1),
                "n_games": n_games,
                "win_pct": round(100.0 * plus_score / max(1, n_games), 1),
                "elapsed": round(time.time() - t0, 1),
                "depth": res["depth_a"],
                "nps": int(res["nps_a"]),
                "RFPBase": rounded["RFPBase"],
                "FutMult": rounded["FutMult"],
                "HistLMRDiv": rounded["HistLMRDiv"],
                "CorrDiv": rounded["CorrDiv"],
                "SEDepth": rounded["SEDepth"],
                "NMPDiv": rounded["NMPDiv"],
            })
            print(
                f"[SPSA] Iter {it:4d}/{args.iters} | +delta {plus_score:.1f}/{n_games} | "
                f"d={res['depth_a']:.2f} ({res['wall']:.1f}s) | {time.time()-t0:.0f}s | "
                f"RFP={rounded['RFPBase']} Impr={rounded['RFPImpr']} Fut={rounded['FutMult']} "
                f"Prob={rounded['ProbCutM']} LMR={rounded['HistLMRDiv']} NMP={rounded['NMPDiv']}",
                flush=True,
            )

            need_val = (args.validate_every > 0) and (
                (it % args.validate_every == 0) or (it == args.iters and last_val_it != it)
            )
            if need_val:
                _run_validation(it, rounded)
            elif best_params is None:
                _save_best(it, rounded)

            _write_status(True, it, plus_score, n_games, rounded)
    finally:
        try:
            if proc.poll() is None:
                try:
                    proc.stdin.write("QUIT\n")
                    proc.stdin.flush()
                    proc.wait(timeout=4)
                except Exception:
                    proc.terminate()
                    try:
                        proc.wait(timeout=3)
                    except Exception:
                        proc.kill()
        except Exception:
            pass

        rounded_end = {k: int(round(v)) for k, v in theta.items()}
        if last_it > 0:
            _save_best(last_it, rounded_end)
        _write_status(False, last_it, 0.0, 0, rounded_end)
        try:
            sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
            import training_reports
            training_reports.generate_all_reports()
        except Exception:
            pass


if __name__ == "__main__":
    main()
