// SPDX-License-Identifier: GPL-2.0-or-later
// Camera settings over the link (D51), the pure parts: the text's form, the
// power trial, and wbn_set's forms and report.
#include "check.h"
#include "power_limit.h"
#include "power_trial.h"
#include "set_rule.h"
#include "settings_text.h"

using namespace now;

int main() {
  for (const char* ok : {"a=1", "txpwr_qdb=-40 rec=0", "a_1=Az09_.-"}) CHECK(settings_text_ok(ok));
  for (const char* bad : {"", "a", "a=", "=1", "a=1 ", " a=1", "a=1  b=2", "A=1", "a=1&b=2", "a=\"", "a=1\n", "a=b=c", "a=$(x)", "a=1 a=2", "a=1 b=2 a=3"})
    CHECK(!settings_text_ok(bad));
  CHECK(settings_text_ok("ab=1 b=2") && settings_text_ok("b=1 ab=2"));  // one name inside another
  CHECK(!settings_text_ok(std::string_view("a=1\0", 4)));
  CHECK(setting_ok("a=1") && !setting_ok("a=1 b=2"));
  CHECK(settings_json("a=1 b=-2") == "{\"a\":\"1\",\"b\":\"-2\"}");

  {  // a lower power: back when the link goes, or at the deadline; a jump's down is not one
    PowerTrial t;
    CHECK(!t.on() && !t.due(5, false, false));
    t.start(-40, -12, 20, 1000);
    CHECK(t.on() && !t.due(1000, true, false) && !t.due(20999, true, false));
    CHECK(!t.due(1001, false, true) && t.due(1001, false, false) == -12);
    CHECK(!t.keep(-40, 1002));  // due once: neither the link's return nor a late keep undoes it
    CHECK(t.due(1003, true, false) == -12);
    CHECK(t.due(21001, true, false) == -12);  // until it was applied
    t.end();
    CHECK(!t.on() && !t.due(99999, false, false));
  }
  {
    PowerTrial t;
    t.start(-40, -12, 20, 0);
    CHECK(!t.keep(-41, 10) && t.on() && !t.keep(-40, 20000) && t.keep(-40, 19999) && !t.on() && !t.keep(-40, 19999));
  }
  {  // a higher one: a flap is no reason; the deadline is
    PowerTrial t;
    t.start(0, -40, 20, 0);
    CHECK(!t.due(100, false, false) && t.due(20000, true, false) == -40);
    t.start(-60, 0, 20, 5000);  // another during it: the way back is still the first's
    CHECK(t.due(5001, false, false) == -40 && t.due(25000, true, false) == -40);
  }

  {  // D52: no limit, nothing changes
    PowerLimit l;
    CHECK(l.want(-48, true, 1000) == -48 && !l.raised() && l.allows(0));
  }
  {  // the limit while the link is lost, the chosen power 30 unbroken seconds after
    PowerLimit l;
    l.set(-12);
    CHECK(l.allows(-12) && !l.allows(-11));
    CHECK(l.want(-48, false, 1000) == -48 && l.want(-48, true, 2000) == -12 && l.raised());
    CHECK(l.want(-48, false, 3000) == -12 && l.want(-48, false, 32999) == -12);
    CHECK(l.want(-48, true, 33000) == -12 && l.want(-48, false, 34000) == -12 && l.want(-48, false, 63999) == -12);
    CHECK(l.want(-48, false, 64000) == -48 && !l.raised());
    CHECK(l.want(-48, true, 124001) == -12);  // over a minute later: an ordinary loss
    CHECK(l.want(-48, false, 125000) == -12 && l.want(-48, false, 155000) == -48);
    CHECK(l.want(-48, true, 160000) == -12);  // at once again: it stays
    CHECK(l.want(-48, false, 161000) == -12 && l.want(-48, false, 9999999) == -12 && l.raised());
    l.chosen();
    CHECK(l.want(-40, false, 9999999) == -40 && !l.raised());
    l.set(-60);  // a lower limit binds the chosen power too
    CHECK(l.want(-40, false, 9999999) == -60);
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
  s.txpwr_max = -127, s.txpwr_full = 1;  // the longest there is still fits a SETTINGS
  CHECK(set_report(&s, b, sizeof b) < 200 && settings_text_ok(b) && std::string(b).find(" txpwr_max=-127 txpwr_full=1 ") != std::string::npos);
  CHECK(set_json_int("{\"a\":-5,\"b\":true}", "a") == -5 && set_json_int("{\"b\":true}", "b") == 1 && set_json_int("{}", "b") == kSetUnknown);
  return check_done("set");
}
