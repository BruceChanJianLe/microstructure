#!/usr/bin/env python3
"""Reference model of the Sequencer.

Written independently of the C++, from the MoldUDP64 1.00 specification, as an
oracle: given timed packets from feeds A and B and from the re-request server
R, what is delivered and in what order, what is requested, what is declared
lost. sequencer_test.cpp holds its output for the golden cases, and
sequencer_check.py runs both on random streams and compares every line.
"""

from collections import Counter

U64_MAX = 2**64 - 1
HEARTBEAT, END_OF_SESSION = 0, 0xFFFF


class Sequencer:
    def __init__(self, W=8, gap_wait=100, retry=1000, max_retries=2, max_req=1000,
                 session_timeout=3_000_000, start_seq=1, max_jump=1_000_000):
        self.W, self.gap_wait, self.retry, self.max_retries = W, gap_wait, retry, max_retries
        self.max_req, self.session_timeout, self.start_seq, self.max_jump = (
                max_req, session_timeout, start_seq, max_jump)
        self.session = None
        # sessions we moved away from
        self.left = set()
        self.ended = False
        self.last_rx = None
        self._reset_seq()
        self.delivered, self.requests, self.losses, self.sessions = [], [], [], []
        self.counters, self.won = Counter(), Counter()

    def _reset_seq(self):
        self.next = self.start_seq
        self.highest = self.start_seq - 1
        # seq -> feed that supplied it (the C++ copies the bytes)
        self.buf = {}
        self.lost = set()
        # {'first', 'since', 'requested', 'retries'}
        self.gap = None
        # highest sequence number covered by any request
        self.req_hi = 0

    # -- events ---------------------------------------------------------------
    def tick(self, t):
        if self.gap is None:
            return
        g = self.gap
        if g['requested'] is None:
            if t - g['since'] >= self.gap_wait:
                self._request(t)
        elif t - g['requested'] >= self.retry:
            if g['retries'] < self.max_retries:
                g['retries'] += 1
                self._request(t)
            else:
                self._declare_lost(t)

    def packet(self, t, feed, session, seq, count):
        self.tick(t)
        if count not in (HEARTBEAT, END_OF_SESSION) and seq + count - 1 > U64_MAX:
            self.counters['malformed'] += 1
            return
        if self.session is None:
            self._adopt(t, session, 'start')
        elif session != self.session:
            if session in self.left:
                self.counters['stale_session'] += 1
                return
            if self.ended:
                self._adopt(t, session, 'after_end_of_session')
            elif t - self.last_rx >= self.session_timeout:
                self._adopt(t, session, 'after_silence')
            else:
                self.counters['foreign_session'] += 1
                return
        if seq > self.next + self.max_jump:
            self.counters['implausible'] += 1
            return
        self.last_rx = t
        if count in (HEARTBEAT, END_OF_SESSION):
            self.counters['heartbeat' if count == HEARTBEAT else 'end_of_session'] += 1
            if count == END_OF_SESSION and not self.ended:
                self.ended = True
                self.sessions.append((t, 'end_of_session', session))
            self.highest = max(self.highest, seq - 1)
        else:
            for s in range(seq, seq + count):
                if s < self.next:
                    self.counters['late_after_loss' if s in self.lost else 'duplicate'] += 1
                elif s == self.next:
                    self._deliver(s, feed)
                elif s < self.next + self.W:
                    if s in self.buf:
                        self.counters['duplicate'] += 1
                    else:
                        self.buf[s] = feed
                else:
                    self.counters['overflow'] += 1
                self.highest = max(self.highest, s)
        self._update_gap(t)

    # -- internals ------------------------------------------------------------
    def _deliver(self, s, feed):
        self.delivered.append((self.session, s))
        self.won[feed] += 1
        self.next = s + 1
        while self.next in self.buf:
            f = self.buf.pop(self.next)
            self.delivered.append((self.session, self.next))
            self.won[f] += 1
            self.next += 1

    def _missing_run(self):
        later = [k for k in self.buf if k > self.next]
        end = min(later) if later else self.highest + 1
        return end - self.next

    def _update_gap(self, t):
        if self.next > self.highest:
            self.gap = None
            return
        if self.gap is not None and self.gap['first'] == self.next:
            return
        self.gap = {'first': self.next, 'since': t, 'requested': None, 'retries': 0}
        if self.next <= self.req_hi:     # part of an answered request is still missing
            self._request(t)

    def _request(self, t):
        run = min(self._missing_run(), self.max_req)
        self.requests.append((t, self.session, self.next, run))
        self.gap['requested'] = t
        self.req_hi = max(self.req_hi, self.next + run - 1)

    def _declare_lost(self, t):
        run = min(self._missing_run(), self.max_req)
        self.losses.append((t, self.session, self.next, run))
        self.lost.update(range(self.next, self.next + run))
        self.next += run
        while self.next in self.buf:
            f = self.buf.pop(self.next)
            self.delivered.append((self.session, self.next))
            self.won[f] += 1
            self.next += 1
        self.gap = None
        self._update_gap(t)

    def _adopt(self, t, session, why):
        if self.session is not None:
            # Close the old session: every hole is lost, but what was received
            # behind a hole is still delivered, in order (as after a timeout).
            while self.next <= self.highest:
                run = self._missing_run()
                self.losses.append((t, self.session, self.next, run))
                self.lost.update(range(self.next, self.next + run))
                self.next += run
                while self.next in self.buf:
                    f = self.buf.pop(self.next)
                    self.delivered.append((self.session, self.next))
                    self.won[f] += 1
                    self.next += 1
            self.left.add(self.session)
        self.session, self.ended = session, False
        self._reset_seq()
        self.sessions.append((t, why, session))


def canonical(name, q):
    """One fact per line, for diffing against the C++ sketch (mold_sketch.cpp)."""
    sess = []
    for s, _ in q.delivered:
        if s not in sess:
            sess.append(s)
    dl = " ".join(f"{s}:" + ",".join(str(n) for x, n in q.delivered if x == s) for s in sess) or "-"
    rq = " ".join(f"{t}:{s}:{seq}+{n}" for t, s, seq, n in q.requests) or "-"
    lo = " ".join(f"{t}:{s}:{seq}+{n}" for t, s, seq, n in q.losses) or "-"
    se = " ".join(f"{t}:{why}:{s}" for t, why, s in q.sessions) or "-"
    co = " ".join(f"{k}={v}" for k, v in sorted(q.counters.items())) or "-"
    wo = " ".join(f"{k}={v}" for k, v in sorted(q.won.items())) or "-"
    return [f"{name} delivered {dl}", f"{name} requests {rq}", f"{name} lost {lo}",
            f"{name} sessions {se}", f"{name} counters {co}", f"{name} won {wo}"]
