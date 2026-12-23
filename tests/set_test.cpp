// SPDX-License-Identifier: GPL-2.0-or-later
// Camera settings over the link (D51), the pure parts: the text's form, the
// TX power, and wbn_set's forms and report.
#include "check.h"
#include "set_rule.h"
#include "settings_text.h"
#include "tx_power.h"

using namespace now;

int main() {
  for (const char* ok : {"a=1", "txpwr_qdb=-40 rec=0", "a_1=Az09_.-"}) CHECK(settings_text_ok(ok));
  for (const char* bad : {"", "a", "a=", "=1", "a=1 ", " a=1", "a=1  b=2", "A=1", "a=1&b=2", "a=\"", "a=1\n", "a=b=c", "a=$(x)", "a=1 a=2", "a=1 b=2 a=3"})
    CHECK(!settings_text_ok(bad));
  CHECK(settings_text_ok("ab=1 b=2") && settings_text_ok("b=1 ab=2"));  // one name inside another
  CHECK(!settings_text_ok(std::string_view("a=1\0", 4)));
  CHECK(setting_ok("a=1") && !setting_ok("a=1 b=2"));
  CHECK(settings_json("a=1 b=-2") == "{\"a\":\"1\",\"b\":\"-2\"}");

  const auto none = std::nullopt;
  const PowerHeard quiet;
  const auto at = [](int dbm, uint32_t lost = 0, uint32_t retried = 0) { PowerHeard h{};
    h.dbm = dbm, h.delivered = 100, h.lost = lost, h.retried = retried;
    return h;
  };
  {  // a trial, lower: over when the link is lost, or at the deadline; over is over
    TxPower p(-12, none);
    p.start_trial(-40, 20, 1000);
    CHECK(p.want(false, quiet, 1000) == -40 && p.want(false, quiet, 20999) == -40 && p.trial() == -40);
    CHECK(p.want(true, quiet, 20999) == -12 && !p.trial() && !p.keep(-40, 20999) && p.want(false, quiet, 20999) == -12);
    p.start_trial(-40, 20, 0);
    CHECK(p.want(false, quiet, 20000) == -12);
  }
  {  // kept: the one on trial only, and in time
    TxPower p(-12, none);
    p.start_trial(-40, 20, 0);
    CHECK(!p.keep(-41, 10) && !p.keep(-40, 20000) && p.keep(-40, 19999) && !p.keep(-40, 19999) && p.want(true, quiet, 99999) == -40);
  }
  {  // a higher one stays through a loss; another during it goes back to the set one; a plain set ends it
    TxPower p(-40, none);
    p.start_trial(0, 20, 0);
    CHECK(p.want(true, quiet, 100) == 0 && p.want(false, quiet, 20000) == -40);
    p.start_trial(0, 20, 0), p.start_trial(-60, 20, 5000);
    CHECK(p.want(false, quiet, 24999) == -60 && p.want(false, quiet, 25000) == -40);
    p.start_trial(-10, 20, 0);
    p.set(-30);
    CHECK(!p.trial() && p.want(false, quiet, 1) == -30);
  }
  {  // D52, manual: a limit caps it and gives it back; the ground's readings and a loss change nothing
    TxPower p(-20, -12);
    CHECK(p.allows(-12) && !p.allows(-11) && TxPower(-20, none).allows(0));
    CHECK(p.want(false, at(-20), 0) == -20 && p.want(true, at(-90, 50), 100) == -20);
    p.start_trial(-14, 20, 0);
    p.limit(-30);
    CHECK(p.want(false, quiet, 1) == -30);
    p.limit(none);
    CHECK(p.want(false, quiet, 20000) == -20);
  }
  {  // auto: the limit until the ground speaks, then down 1 dB a second to where it is heard at -55, and no further than the floor
    TxPower p(none, -12);
    CHECK(p.want(true, quiet, 0) == -12 && p.want(true, quiet, 60000) == -12);
    uint64_t t = 60000;
    int steps = 0, q = -12;
    for (; t < 71000; t += 200) steps += p.want(false, at(-30), t) != -12;
    CHECK(steps > 0 && steps <= 5);  // calm for 10 s first
    for (; t < 130000; t += 200) q = p.want(false, at(-30), t);
    CHECK(q == TxPower::kFloorQdb);
    for (const int dbm : {-55, -58, -60}) CHECK(p.want(false, at(dbm), t += 2000) == TxPower::kFloorQdb);
    // Weaker: up by what is missing and a step, at once, never over the limit.
    CHECK(p.want(false, at(-63), t += 200) == -36 && p.want(false, at(-80), t += 200) == -12);
    // Silence of half a second (a lost link, a jump, an older ground), and lost frames: the limit.
    for (const uint64_t end = t + 9000; t < end; t += 200) q = p.want(false, at(-35), t);
    CHECK(q == -44 || q == -48);
    CHECK(p.want(false, quiet, t + 200) == q && p.want(false, quiet, t + 700) == -12);
    t += 20000, p.want(false, at(-35), t);
    for (const uint64_t end = t + 15000; t < end; t += 200) q = p.want(false, at(-35), t);
    CHECK(q < -24 && p.want(false, at(-35, 2), t) <= q && p.want(false, at(-35, 5), t + 200) == -12);
    CHECK(p.want(false, at(-35), t + 9000) == -12);
    for (const uint64_t end = (t += 9200) + 15000; t < end; t += 200) q = p.want(false, at(-35), t);
    CHECK(q < -12 && p.want(false, at(-35, 0, 6), t) <= q);
    for (int k = 0; k < 6; k++) q = p.want(false, at(-35, 0, 7), t += 200);
    CHECK(q == -12);  // retried
    PowerHeard h;
    for (const int d : {-60, 0, -38, -60, -38}) h.add(d);
    CHECK(h.take().dbm == -60 && !h.dbm);  // two grounds: the weaker
    for (const int d : {-38, -38}) h.add(d);
    h.take();
    for (const int d : {-38, -70, -38}) h.add(d);
    CHECK(h.take().dbm == -38);  // one weak reading alone, here
    h.add(-38), h.take(), h.add(-70);
    CHECK(h.take().dbm == -38);  // ... and as a look's last; the second counts
    h.add(-70);
    CHECK(h.take().dbm == -70);
  }
  {  // one lost frame in 1500 at 450 a second, asked every 50 ms: down all the same, not back up
    TxPower p(none, -12);
    int q = -12, hi = -99;
    for (int k = 0; k < 1200; k++) {
      PowerHeard h;
      h.dbm = -30, h.delivered = 22, h.lost = k % 67 == 66, h.retried = k % 3 ? 0 : 2;  // 3 % retried, 9 % of that look
      q = p.want(false, h, uint64_t(k) * 50);
      if (k > 400) hi = std::max(hi, q);
    }
    CHECK(q == TxPower::kFloorQdb && hi < -12);
  }
  for (const int look : {50, 125, 200, 250}) {  // through add(), a reading each 25 ms: a fade is made up for once
    TxPower p(none, none);
    PowerHeard h;
    int q = 0, ups = 0;
    for (int t = 0; t < 45000; t += 25) {
      h.add(int((t < 40000 ? -30 : -43) + 0.24 * q - (t < 40000 ? 0 : 7.6)));
      if (t % look) continue;
      const int was = q;
      q = p.want(false, h.take(), uint64_t(t));
      ups += q > was;
      if (t >= 40000) CHECK(q <= -32);
    }
    CHECK(ups == 1);
  }
  {  // manual to auto: from the limit, and calm first
    TxPower p(none, -8);
    for (uint64_t t = 0; t < 30000; t += 200) p.want(false, at(-30), t);
    p.set(-40), p.want(false, at(-30), 30000), p.set(none);
    CHECK(p.want(false, at(-30), 30200) == -8 && p.want(false, at(-30), 39000) == -8);
  }
  CHECK(TxPower(8, none).want(false, quiet, 0) == 8);  // a flag above the chip's default is not touched without a limit
  {  // back from silence with one weak reading first: still calm for 10 s (seen on a camera, 2026-12-23)
    TxPower p(none, none);
    p.want(true, quiet, 0), p.want(false, at(-70), 200);
    int q = 0;
    for (uint64_t t = 400; t < 9900; t += 200) q = std::min(q, p.want(false, at(-33), t));
    CHECK(q == 0 && p.want(false, at(-33), 10200) == -4);
  }
  {  // auto and a gain that is not what a qdB says: it settles between the marks, whatever the slope and the path
    for (const double slope : {0.12, 0.25, 0.9})
      for (const int path : {-25, -53, -75}) {
        TxPower p(none, none);
        double dbm = path;
        int q = 0, last = 0, moves = 0;
        for (uint64_t t = 0; t < 120000; t += 200) {
          q = p.want(false, at(int(dbm)), t);
          if (t > 90000) moves += q != last;
          last = q, dbm = path + slope * q;
        }
        CHECK(moves == 0 && (q == 0 ? dbm < -54 : q == TxPower::kFloorQdb || (dbm > -62 && dbm < -54)));
      }
  }
  {  // auto and a trial: any loss gives auto back, at the limit; kept, it is manual
    TxPower p(none, -12);
    p.start_trial(-40, 20, 0);
    CHECK(p.want(false, at(-30), 0) == -40 && p.want(true, quiet, 1000) == -12 && !p.trial());
    p.start_trial(-40, 20, 2000);
    CHECK(p.keep(-40, 3000) && p.want(true, quiet, 99000) == -40);
    p.set(none);
    CHECK(p.want(false, at(-30), 99200) == -12);
  }

  char f[96];
  int q = 9;
  const auto form = [&](const char* s) { return f[0] = 0, set_form(s, f, sizeof f, &q); };
  CHECK(form("txpwr_qdb=-40") == kSetTry && q == -40 && std::string(f) == "action=txpwr&qdb=-40&trial_s=20");
  CHECK(form("txpwr_keep=-40") == kSetKeep && std::string(f) == "action=txpwr&qdb=-40&flight=1");
  CHECK(form("txpwr_qdb=auto") == kSetOther && std::string(f) == "action=txpwr&qdb=auto" && form("txpwr_keep=auto") == kSetBad && form("txpwr_qdb=autox") == kSetBad);
  CHECK(form("txpwr_qdb=0") == kSetTry && form("txpwr_qdb=-127") == kSetTry);
  CHECK(form("fec=off") == kSetOther && std::string(f) == "action=fec&fec=off");
  CHECK(form("rec=1") == kSetOther && std::string(f) == "action=record&on=1");
  CHECK(form("rec_boot=0") == kSetOther && std::string(f) == "action=recboot&on=0");
  for (const char* bad : {"", "x", "x=1", "txpwr_qdb=", "txpwr_qdb=1", "txpwr_qdb=-128", "txpwr_qdb=-040", "txpwr_qdb=-0", "txpwr_qdb=-4x", "fec=keep", "fec=1",
                          "rec=2", "rec=", "rec_boot=yes", "record=1", "tx=0"})
    CHECK(form(bad) == kSetBad);

  set_state s;
  set_state_init(&s);
  char b[256];
  CHECK(set_report(&s, b, sizeof b) == 0);
  s.txpwr_qdb = s.txpwr_saved = s.trial = -127, s.rec = s.card = s.rec_boot = 1;
  snprintf(s.fec, sizeof s.fec, "auto");
  s.n = 255, s.st = "applying", s.why = "no_trial";
  const size_t n = set_report(&s, b, sizeof b);
  CHECK(n == strlen(b) && n < 200 && settings_text_ok(b));
  CHECK(std::string(b) == "txpwr_qdb=-127 txpwr_saved=-127 trial=-127 fec=auto rec=1 card=1 rec_boot=1 n=255 st=applying why=no_trial");
  s.txpwr_max = -127, s.txpwr_auto = 0;  // the longest there is still fits a SETTINGS
  CHECK(set_report(&s, b, sizeof b) < 200 && settings_text_ok(b) && std::string(b).find(" txpwr_auto=0 txpwr_max=-127 ") != std::string::npos);
  CHECK(set_json_int("{\"a\":-5,\"b\":true}", "a") == -5 && set_json_int("{\"b\":true}", "b") == 1 && set_json_int("{}", "b") == kSetUnknown);
  return check_done("set");
}
