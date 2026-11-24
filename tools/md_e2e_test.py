#!/usr/bin/env python3
"""itch_publish and md_feed on this host, end to end, under faults.

Each case starts md_feed, then itch_publish with a fault on feed A, feed B or
both, and checks what md_feed reports against what the faults should cost:

  clean          both feeds intact: everything delivered, nothing requested
  disjoint       A and B lose different packets: the other feed fills every
                 hole, still nothing requested and nothing lost
  both           both feeds lose the same packets: the re-request server
                 answers, nothing lost
  no-server      the same, with no server: the losses are reported, the books
                 are marked stale and md_feed exits 1
  dup-swap       A alone, with duplicated and swapped packets
  stall          the feed thread stops for 2 ms every 100 datagrams: the
                 messages that queue behind each stall carry its cost end to
                 end and in the socket, while the hops the stalled thread
                 stamps itself (handler, feed -> consumer) never see it

Whenever nothing was lost, every book's digest must equal the publisher's: the
feed handler rebuilt exactly the books that were published. The rate is low
enough for macOS's loopback (it drops beyond about 20,000 datagrams a second).

Usage:
    tools/md_e2e_test.py --publish build/release/tools/itch_publish --feed build/release/tools/md_feed
"""

import argparse
import re
import subprocess
import sys
import time

A, B, PORT = "239.255.7.20:47030", "239.255.7.21:47031", 47040


def hop(out, label):
    """p50, p99, p99.9 and max of one latency row, in microseconds."""
    m = re.search(re.escape(label) + r"\s+p50\s+(\S+)\s+p99\s+(\S+)\s+p99\.9\s+(\S+)\s+max\s+(\S+) us", out)
    assert m, f"no '{label}' row\n{out}"
    return dict(zip(("p50", "p99", "p999", "max"), map(float, m.groups())))


def run_case(args, name, publish_extra, with_b=True, with_server=True, expect_exit=0, feed_extra=()):
    feed_cmd = [args.feed, "--group-a", A, "--idle-timeout", "5", *feed_extra]
    pub_cmd = [args.publish, "--group-a", A, "--rate", "10000", "--count", "20000", "--linger-ms", "400",
               "--max-late-us", "1000000"] + publish_extra
    if with_b:
        feed_cmd += ["--group-b", B]
        pub_cmd += ["--group-b", B]
    if with_server:
        feed_cmd += ["--rerequest", str(PORT)]
        pub_cmd += ["--rerequest", str(PORT)]
    feed = subprocess.Popen(feed_cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    time.sleep(0.5)
    pub = subprocess.run(pub_cmd, capture_output=True, text=True, timeout=120)
    out, _ = feed.communicate(timeout=120)
    assert pub.returncode == 0, f"{name}: itch_publish exited {pub.returncode}\n{pub.stdout}{pub.stderr}"
    assert feed.returncode == expect_exit, f"{name}: md_feed exited {feed.returncode}, expected {expect_exit}\n{out}"
    stats = re.search(r"(\d+) messages delivered .* (\d+) duplicates, (\d+) requests, (\d+) lost", out)
    assert stats, f"{name}: no summary line\n{out}"
    delivered, duplicates, requests, lost = map(int, stats.groups())
    books_pub = re.findall(r"^book .*$", pub.stdout, re.M)
    books_feed = re.findall(r"^book .*$", out, re.M)
    return delivered, duplicates, requests, lost, books_pub == books_feed and len(books_pub) > 0, out


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--publish", required=True)
    parser.add_argument("--feed", required=True)
    args = parser.parse_args()
    try:
        d, dup, req, lost, same, out = run_case(args, "clean", [])
        assert (d, req, lost) == (20000, 0, 0) and same, f"clean: {d} delivered, {req} requests, {lost} lost\n{out}"

        d, dup, req, lost, same, out = run_case(args, "disjoint",
                                                ["--drop-a", "7", "--phase-a", "3", "--drop-b", "7", "--phase-b", "5"])
        assert (d, req, lost) == (20000, 0, 0) and same, f"disjoint: {d} delivered, {req} requests, {lost} lost\n{out}"

        d, dup, req, lost, same, out = run_case(args, "both",
                                                ["--drop-a", "50", "--phase-a", "10", "--drop-b", "50", "--phase-b", "10"])
        assert d == 20000 and lost == 0 and req > 0 and same, f"both: {d} delivered, {req} requests, {lost} lost\n{out}"

        d, dup, req, lost, same, out = run_case(args, "no-server",
                                                ["--drop-a", "50", "--phase-a", "10", "--drop-b", "50", "--phase-b", "10"],
                                                with_server=False, expect_exit=1)
        stale = int(re.search(r"\((\d+) stale", out).group(1))
        assert lost > 0 and stale > 0, f"no-server: {lost} lost, {stale} stale records\n{out}"

        d, dup, req, lost, same, out = run_case(args, "dup-swap", ["--dup-a", "13", "--swap-a", "9"], with_b=False)
        assert d == 20000 and lost == 0 and dup > 0 and same, f"dup-swap: {d} delivered, {dup} dups, {lost} lost\n{out}"

        d, dup, req, lost, same, out = run_case(args, "stall", [], with_b=False,
                                                feed_extra=["--stall-every", "100", "--stall-us", "2000"])
        e2e, socket = hop(out, "publisher -> consumer:"), hop(out, "kernel -> feed thread:")
        handler, local = hop(out, "handler:"), hop(out, "feed -> consumer:")
        assert d == 20000 and lost == 0 and same, f"stall: {d} delivered, {lost} lost\n{out}"
        assert e2e["p99"] >= 1000 and socket["p99"] >= 1000, f"stall: the stalls should show end to end\n{out}"
        assert handler["p99"] < 500 and local["p99"] < 500, f"stall: the stalled thread's own hops should hide them\n{out}"
    except AssertionError as e:
        print(f"md_e2e_test: FAILED: {e}", file=sys.stderr)
        return 1
    print("md_e2e_test: clean, disjoint, both, no-server, dup-swap and stall all as expected; "
          "books identical to the publisher's")
    return 0


if __name__ == "__main__":
    sys.exit(main())
