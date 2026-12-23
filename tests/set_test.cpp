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
  {  // a trial, lower: over when the link is lost, or at the deadline; over is over
    TxPower p(-12, none);
    p.start_trial(-40, 20, 1000);
    CHECK(p.want(false, 1000) == -40 && p.want(false, 20999) == -40 && p.trial() == -40);
    CHECK(p.want(true, 20999) == -12 && !p.trial() && !p.keep(-40, 20999) && p.want(false, 20999) == -12);
    p.start_trial(-40, 20, 0);
    CHECK(p.want(false, 20000) == -12);
  }
  {  // kept: the one on trial only, and in time
    TxPower p(-12, none);
    p.start_trial(-40, 20, 0);
    CHECK(!p.keep(-41, 10) && !p.keep(-40, 20000) && p.keep(-40, 19999) && !p.keep(-40, 19999) && p.want(true, 99999) == -40);
  }
  {  // a higher one: a flap is no reason; the deadline is
    TxPower p(-40, none);
    p.start_trial(0, 20, 0);
    CHECK(p.want(true, 100) == 0 && p.want(false, 20000) == -40);
    p.start_trial(0, 20, 0), p.start_trial(-60, 20, 5000);  // another during it: back to the chosen one still
    CHECK(p.want(false, 24999) == -60 && p.want(false, 25000) == -40);
    p.start_trial(-10, 20, 0);
    p.set(-30);  // a plain set ends it
    CHECK(!p.trial() && p.want(false, 1) == -30);
  }
  {  // D52: the limit from the start, the chosen power once the link has held 30 s
    TxPower p(-48, -12);
    CHECK(p.allows(-12) && !p.allows(-11) && TxPower(-48, none).allows(0));
    CHECK(p.want(true, 0) == -12 && p.full() == TxPower::kHold && p.want(true, 500000) == -12);
    CHECK(p.want(false, 501000) == -12 && p.want(true, 520000) == -12 && p.want(false, 549999) == -12);  // a break: again
    CHECK(p.want(false, 550000) == -48 && !p.full());
    // Lost after that: the limit for as long as nobody sets a power.
    CHECK(p.want(true, 600000) == -12 && p.full() == TxPower::kStay && p.want(false, 99999999) == -12);
    p.limit(-20);
    CHECK(p.want(false, 99999999) == -20 && p.full() == TxPower::kStay);
    p.set(-40);
    CHECK(p.want(false, 99999999) == -40 && !p.full());
    p.want(true, 100000000);
    p.set(-44);  // set while lost: tried once the link has held
    CHECK(p.want(true, 100000200) == -20 && p.want(false, 100030199) == -20 && p.want(false, 100030200) == -44);
    p.limit(-60);  // under the chosen one: it binds, and gives it back
    CHECK(p.want(false, 100030200) == -60);
    p.limit(none);
    CHECK(p.want(false, 100030200) == -44 && p.want(true, 100030300) == -44 && !p.full());
    p.limit(-12);  // a new limit starts afresh, whatever happened without one
    CHECK(p.want(false, 200000000) == -44);
  }
  {  // both: a power that lost the link is never kept, higher or lower; one not kept gives the limit back
    TxPower p(-48, -12);
    p.want(false, 0);
    p.start_trial(-20, 20, 0);
    CHECK(p.want(false, 100) == -20 && p.want(true, 200) == -12 && !p.trial() && !p.keep(-20, 300));
    CHECK(p.want(false, 1000) == -12 && p.full() == TxPower::kStay);
    p.start_trial(-30, 20, 1000);
    CHECK(p.want(false, 1000) == -30 && !p.full() && p.want(false, 21000) == -12 && p.full() == TxPower::kStay);
    p.start_trial(-30, 20, 30000);
    CHECK(p.keep(-30, 40000) && p.want(false, 40000) == -30 && !p.full());
    p.start_trial(-16, 20, 50000);
    p.limit(-20);
    CHECK(!p.trial() && p.want(false, 50001) == -30);
  }

  char f[96];
  int q = 9;
  const auto form = [&](const char* s) { return f[0] = 0, set_form(s, f, sizeof f, &q); };
  CHECK(form("txpwr_qdb=-40") == kSetTry && q == -40 && std::string(f) == "action=txpwr&qdb=-40&trial_s=20");
  CHECK(form("txpwr_keep=-40") == kSetKeep && std::string(f) == "action=txpwr&qdb=-40&flight=1");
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
  s.txpwr_max = -127, s.txpwr_full = 2;  // the longest there is still fits a SETTINGS
  CHECK(set_report(&s, b, sizeof b) < 200 && settings_text_ok(b) && std::string(b).find(" txpwr_max=-127 txpwr_full=2 ") != std::string::npos);
  CHECK(set_json_int("{\"a\":-5,\"b\":true}", "a") == -5 && set_json_int("{\"b\":true}", "b") == 1 && set_json_int("{}", "b") == kSetUnknown);
  return check_done("set");
}
