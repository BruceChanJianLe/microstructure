#!/usr/bin/env python3
"""The Random Test Script

This script generates random A/B/R packet streams (losses, delays, duplicates,
heartbeats, ends of session, a new session, stray old-session packets,
retransmissions)

Usage:
    md/test/sequencer_check.py --driver build/dev/md/md_sequencer_driver [--cases 1200] [--seed 45]
"""

import argparse
import os
import random
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
# noqa: E402
import sequencer_model as m

HEARTBEAT, END_OF_SESSION = 0, 0xFFFF


def random_case(rng, name):
    window = rng.choice([4, 8, 16])
    events, t, seq, sess = [], 0, 1, "S1"
    for _ in range(rng.randint(5, 40)):
        t += rng.randint(1, 400)
        r = rng.random()
        if r < 0.08:
            events.append(("T", t))
        elif r < 0.12:
            events.append(("P", t, rng.choice("AB"), sess, seq, HEARTBEAT))
        elif r < 0.14 and sess == "S1":
            events.append(("P", t, "A", sess, seq, END_OF_SESSION))
        elif r < 0.17 and sess == "S1":
            sess, seq = "S2", 1
        elif r < 0.25:
            # a retransmission, or a late or duplicate copy
            lo = rng.randint(max(1, seq - 12), max(1, seq))
            events.append(("P", t, "R", sess, lo, rng.randint(1, 4)))
        elif r < 0.27:
            # a stray packet of the old session
            events.append(("P", t, "B", "S1", rng.randint(1, 20), 1))
        else:
            count = rng.randint(1, 3)
            for feed in "AB":
                if rng.random() < 0.8:
                    # each feed loses about 20% of packets
                    events.append(("P", t + (0 if feed == "A" else rng.randint(0, 150)), feed, sess, seq, count))
            seq += count
    events.sort(key=lambda e: e[1])
    # stable: same-time events keep their order
    events.append(("T", t + 10_000))
    return name, window, events


def model_lines(name, window, events):
    q = m.Sequencer(W=window)
    for e in events:
        if e[0] == "T":
            q.tick(e[1])
        else:
            _, t, feed, session, seq, count = e
            q.packet(t, feed, session, seq, count)
    return m.canonical(name, q)


def driver_input(cases):
    out = []
    for name, window, events in cases:
        out.append(f"case {name} {window}")
        for e in events:
            out.append(f"T {e[1]}" if e[0] == "T" else f"P {e[1]} {e[2]} {e[3]} {e[4]} {e[5]}")
        out.append("end")
    return "\n".join(out) + "\n"
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--driver", required=True)
    parser.add_argument("--cases", type=int, default=1200)
    parser.add_argument("--seed", type=int, default=45)
    args = parser.parse_args()

    rng = random.Random(args.seed)
    cases = [random_case(rng, f"R{n:04d}") for n in range(args.cases)]
    expected = [line for c in cases for line in model_lines(*c)]
    run = subprocess.run([args.driver], input=driver_input(cases), capture_output=True, text=True, timeout=300)
    if run.returncode != 0:
        print(f"sequencer_check: FAILED: the driver exited {run.returncode}\n{run.stderr}", file=sys.stderr)
        return 1
    got = run.stdout.splitlines()
    for want, have in zip(expected, got):
        if want != have:
            print(f"sequencer_check: FAILED: first difference\n  model: {want}\n  C++  : {have}", file=sys.stderr)
            return 1
    if len(expected) != len(got):
        print(f"sequencer_check: FAILED: {len(expected)} lines from the model, {len(got)} from the driver", file=sys.stderr)
        return 1
    with_requests = sum(1 for l in expected if " requests " in l and not l.endswith(" -"))
    with_losses = sum(1 for l in expected if " lost " in l and not l.endswith(" -"))
    print(f"sequencer_check: {len(cases)} random cases identical "
          f"({with_requests} with requests, {with_losses} with losses)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
