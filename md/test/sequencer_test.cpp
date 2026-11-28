#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "sequencer_canon.hpp"

namespace {

using hft::md::test::Event;
using hft::md::test::run_case;

constexpr std::uint64_t kMax = ~0ull;

struct Case {
  const char *name;
  const char *what;
  std::size_t window;
  std::vector<Event> events;
  std::vector<std::string> expected;
};

Event P(std::int64_t t, char feed, const char *session, std::uint64_t seq,
        std::uint32_t count) {
  return {'P', t, feed, session, seq, count};
}
Event T(std::int64_t t) { return {'T', t, 0, "", 0, 0}; }

std::vector<Case> golden() {
  return {
      {"G01",
       "in order, one feed",
       8,
       {P(0, 'A', "S1", 1, 2), P(10, 'A', "S1", 3, 1), P(20, 'A', "S1", 4, 3)},
       {"G01 delivered S1:1,2,3,4,5,6", "G01 requests -", "G01 lost -",
        "G01 sessions 0:start:S1", "G01 counters -", "G01 won A=6"}},
      {"G02",
       "the same packet twice",
       8,
       {P(0, 'A', "S1", 1, 2), P(5, 'A', "S1", 1, 2), P(10, 'A', "S1", 3, 1)},
       {"G02 delivered S1:1,2,3", "G02 requests -", "G02 lost -",
        "G02 sessions 0:start:S1", "G02 counters duplicate=2", "G02 won A=3"}},
      {"G03",
       "reordered inside the window, filled before gap_wait",
       8,
       {P(0, 'A', "S1", 1, 1), P(10, 'A', "S1", 3, 1), P(50, 'A', "S1", 2, 1),
        T(200)},
       {"G03 delivered S1:1,2,3", "G03 requests -", "G03 lost -",
        "G03 sessions 0:start:S1", "G03 counters -", "G03 won A=3"}},
      {"G04",
       "A loses 3, B (20 us behind) fills it: no request",
       8,
       {P(0, 'A', "S1", 1, 1), P(10, 'A', "S1", 2, 1), P(20, 'B', "S1", 1, 1),
        P(30, 'A', "S1", 4, 1), P(30, 'B', "S1", 2, 1), P(40, 'A', "S1", 5, 1),
        P(50, 'B', "S1", 3, 1), P(60, 'B', "S1", 4, 1), P(70, 'B', "S1", 5, 1),
        T(500)},
       {"G04 delivered S1:1,2,3,4,5", "G04 requests -", "G04 lost -",
        "G04 sessions 0:start:S1", "G04 counters duplicate=4",
        "G04 won A=4 B=1"}},
      {"G05",
       "gap on both feeds, filled by retransmission",
       8,
       {P(0, 'A', "S1", 1, 1), P(10, 'A', "S1", 3, 1), T(110),
        P(150, 'R', "S1", 2, 1)},
       {"G05 delivered S1:1,2,3", "G05 requests 110:S1:2+1", "G05 lost -",
        "G05 sessions 0:start:S1", "G05 counters -", "G05 won A=2 R=1"}},
      {"G06",
       "never filled: two retries, then lost; the late copy is not applied",
       8,
       {P(0, 'A', "S1", 1, 1), P(10, 'A', "S1", 3, 1), P(20, 'A', "S1", 4, 1),
        T(110), T(1110), T(2110), T(3110), P(3200, 'R', "S1", 2, 1),
        P(3300, 'A', "S1", 5, 1)},
       {"G06 delivered S1:1,3,4,5",
        "G06 requests 110:S1:2+1 1110:S1:2+1 2110:S1:2+1",
        "G06 lost 3110:S1:2+1", "G06 sessions 0:start:S1",
        "G06 counters late_after_loss=1", "G06 won A=4"}},
      {"G07",
       "tail loss seen only through the next heartbeat",
       8,
       {P(0, 'A', "S1", 1, 2), P(1'000'000, 'A', "S1", 5, 0), T(1'000'100),
        P(1'000'200, 'R', "S1", 3, 2), P(2'000'000, 'A', "S1", 5, 0)},
       {"G07 delivered S1:1,2,3,4", "G07 requests 1000100:S1:3+2", "G07 lost -",
        "G07 sessions 0:start:S1", "G07 counters heartbeat=2",
        "G07 won A=2 R=2"}},
      {"G08",
       "retransmission packetized differently (partial overlap)",
       8,
       {P(0, 'A', "S1", 1, 3), P(10, 'A', "S1", 6, 1), T(110),
        P(200, 'R', "S1", 3, 4)},
       {"G08 delivered S1:1,2,3,4,5,6", "G08 requests 110:S1:4+2", "G08 lost -",
        "G08 sessions 0:start:S1", "G08 counters duplicate=2",
        "G08 won A=4 R=2"}},
      {"G09",
       "response shorter than the request: the remainder is requested at once",
       8,
       {P(0, 'A', "S1", 1, 1), P(10, 'A', "S1", 6, 1), T(110),
        P(150, 'R', "S1", 2, 2), P(250, 'R', "S1", 4, 2)},
       {"G09 delivered S1:1,2,3,4,5,6", "G09 requests 110:S1:2+4 150:S1:4+2",
        "G09 lost -", "G09 sessions 0:start:S1", "G09 counters -",
        "G09 won A=2 R=4"}},
      {"G10",
       "the reorder window (4) overflows",
       4,
       {P(0, 'A', "S1", 1, 1), P(10, 'A', "S1", 3, 1), P(20, 'A', "S1", 4, 1),
        P(30, 'A', "S1", 5, 1), P(40, 'A', "S1", 6, 1), P(50, 'A', "S1", 7, 1),
        P(60, 'A', "S1", 8, 1), P(70, 'A', "S1", 9, 1), P(80, 'A', "S1", 10, 1),
        T(110), P(150, 'R', "S1", 2, 1), T(250), P(300, 'R', "S1", 6, 5)},
       {"G10 delivered S1:1,2,3,4,5,6,7,8,9,10",
        "G10 requests 110:S1:2+1 250:S1:6+5", "G10 lost -",
        "G10 sessions 0:start:S1", "G10 counters overflow=5",
        "G10 won A=4 R=6"}},
      {"G11",
       "end of session, next session, a late packet of the old one",
       8,
       {P(0, 'A', "S1", 1, 2), P(1'000'000, 'A', "S1", 3, 0xFFFF),
        P(2'000'000, 'A', "S2", 1, 1), P(2'000'010, 'B', "S1", 2, 1),
        P(2'000'020, 'A', "S2", 2, 1)},
       {"G11 delivered S1:1,2 S2:1,2", "G11 requests -", "G11 lost -",
        // NOLINTNEXTLINE(bugprone-suspicious-missing-comma)
        "G11 sessions 0:start:S1 1000000:end_of_session:S1 "
        "2000000:after_end_of_session:S2",
        "G11 counters end_of_session=1 stale_session=1", "G11 won A=4"}},
      {"G12",
       "another session while ours is live; adopted after 3 s of silence",
       8,
       {P(0, 'A', "S1", 1, 1), P(10, 'B', "S2", 1, 1), P(20, 'A', "S1", 2, 1),
        P(3'000'100, 'A', "S2", 5, 1), T(3'000'200)},
       {"G12 delivered S1:1,2", "G12 requests 3000200:S2:1+4", "G12 lost -",
        "G12 sessions 0:start:S1 3000100:after_silence:S2",
        "G12 counters foreign_session=1", "G12 won A=2"}},
      {"G13",
       "a stale heartbeat from the slower feed moves nothing",
       8,
       {P(0, 'A', "S1", 1, 3), P(10, 'B', "S1", 2, 0), T(500),
        P(1'000'000, 'A', "S1", 4, 0)},
       {"G13 delivered S1:1,2,3", "G13 requests -", "G13 lost -",
        "G13 sessions 0:start:S1", "G13 counters heartbeat=2", "G13 won A=3"}},
      {"G14",
       "sequence overflow and an implausible jump are dropped",
       8,
       {P(0, 'A', "S1", 1, 1), P(10, 'A', "S1", kMax, 2),
        P(20, 'A', "S1", 1ull << 63, 1), P(30, 'A', "S1", 2, 1), T(500)},
       {"G14 delivered S1:1,2", "G14 requests -", "G14 lost -",
        "G14 sessions 0:start:S1", "G14 counters implausible=1 malformed=1",
        "G14 won A=2"}},
      {"G15",
       "a gap still open at end of session: requested, then lost when the next "
       "starts",
       8,
       {P(0, 'A', "S1", 1, 1), P(10, 'A', "S1", 3, 1),
        P(20, 'A', "S1", 4, 0xFFFF), T(110), P(200, 'A', "S2", 1, 1)},
       {"G15 delivered S1:1,3 S2:1", "G15 requests 110:S1:2+1",
        "G15 lost 200:S1:2+1",
        // NOLINTNEXTLINE(bugprone-suspicious-missing-comma)
        "G15 sessions 0:start:S1 20:end_of_session:S1 "
        "200:after_end_of_session:S2",
        "G15 counters end_of_session=1", "G15 won A=3"}},
  };
}

TEST(Sequencer, MatchesTheReferenceModelOnEveryGoldenCase) {
  for (const Case &c : golden()) {
    SCOPED_TRACE(std::string(c.name) + ": " + c.what);
    EXPECT_EQ(run_case(c.name, c.window, c.events), c.expected);
  }
}

} // namespace
