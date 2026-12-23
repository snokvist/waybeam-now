// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_set's rule, without sockets or processes (ARCHITECTURE D51): which
// settings a ground may ask for, the settings CGI's form for each, and the text
// that says what is set. Plain C; tests/set_test.cpp.
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { kSetTrialS = 20 /* a new TX power goes back after this unless kept */, kSetUnknown = -1000 };

typedef enum { kSetBad, kSetTry, kSetKeep, kSetOther } set_kind;

static inline int set_is(const char* v, const char* const* of) {
  for (; *of; of++)
    if (!strcmp(v, *of)) return 1;
  return 0;
}

// `name=value` as asked for, to the CGI's form: fixed words and checked
// numbers only, never the text itself. kSetBad: not a setting, or not a value
// of it. *qdb: the power of a kSetTry or kSetKeep.
static inline set_kind set_form(const char* text, char* form, size_t cap, int* qdb) {
  static const char* const kOnOff[] = {"0", "1", NULL};
  static const char* const kFec[] = {"auto", "on", "off", NULL};
  const char* eq = strchr(text, '=');
  if (!eq) return kSetBad;
  const char* v = eq + 1;
  const size_t n = (size_t)(eq - text);
#define SET_NAME(s) (n == sizeof(s) - 1 && !memcmp(text, s, n))
  const int keep = SET_NAME("txpwr_keep");
  if (!strcmp(text, "txpwr_qdb=auto")) return snprintf(form, cap, "action=txpwr&qdb=auto"), kSetOther;  // from the limit down: no trial
  if (keep || SET_NAME("txpwr_qdb")) {
    char* end;
    char back[16];
    const long q = strtol(v, &end, 10);
    snprintf(back, sizeof back, "%ld", q);
    if (*end || strcmp(back, v) || q < -127 || q > 0) return kSetBad;  // one spelling: no "-0", no "007"
    *qdb = (int)q;
    if (keep) snprintf(form, cap, "action=txpwr&qdb=%d&flight=1", *qdb);
    else snprintf(form, cap, "action=txpwr&qdb=%d&trial_s=%d", *qdb, kSetTrialS);
    return keep ? kSetKeep : kSetTry;
  }
  if (SET_NAME("fec") && set_is(v, kFec)) return snprintf(form, cap, "action=fec&fec=%s", v), kSetOther;
  if (SET_NAME("rec") && set_is(v, kOnOff)) return snprintf(form, cap, "action=record&on=%s", v), kSetOther;
  if (SET_NAME("rec_boot") && set_is(v, kOnOff)) return snprintf(form, cap, "action=recboot&on=%s", v), kSetOther;
#undef SET_NAME
  return kSetBad;
}

// What is set now. kSetUnknown, or "" for fec: not known, and left out.
typedef struct {
  int txpwr_qdb;    // as the radio has it
  int txpwr_saved;  // as now_link.conf has it: what a restart comes up on
  int txpwr_auto;   // or it has auto there (D52)
  int txpwr_max;    // the camera's limit (D52); kSetUnknown: none
  int trial;        // a power on trial, not kept yet; kSetUnknown: none
  char fec[8];      // auto, on or off
  int rec, card, rec_boot;
  int n;            // the last request's number; 0: none yet
  const char *st, *why;  // and what became of it: applying, trying, ok, back or refused; why: "" or a word
} set_state;

static inline void set_state_init(set_state* s) {
  s->txpwr_qdb = s->txpwr_saved = s->txpwr_auto = s->txpwr_max = s->trial = s->rec = s->card = s->rec_boot = kSetUnknown;
  s->fec[0] = 0;
  s->n = 0;
  s->st = s->why = "";
}

// The text of a SETTINGS (WIRE §4) into b; its length, 0 when there is nothing to say.
static inline size_t set_report(const set_state* s, char* b, size_t cap) {
  size_t k = 0;
#define SET_PUT(...) (k += (size_t)snprintf(b + k, cap - k, __VA_ARGS__))
  if (s->txpwr_qdb != kSetUnknown) SET_PUT(" txpwr_qdb=%d", s->txpwr_qdb);
  if (s->txpwr_saved != kSetUnknown) SET_PUT(" txpwr_saved=%d", s->txpwr_saved);
  if (s->txpwr_auto != kSetUnknown) SET_PUT(" txpwr_auto=%d", s->txpwr_auto);
  if (s->txpwr_max != kSetUnknown) SET_PUT(" txpwr_max=%d", s->txpwr_max);
  if (s->trial != kSetUnknown) SET_PUT(" trial=%d", s->trial);
  if (s->fec[0]) SET_PUT(" fec=%s", s->fec);
  if (s->rec != kSetUnknown) SET_PUT(" rec=%d", s->rec);
  if (s->card != kSetUnknown) SET_PUT(" card=%d", s->card);
  if (s->rec_boot != kSetUnknown) SET_PUT(" rec_boot=%d", s->rec_boot);
  if (s->n) SET_PUT(" n=%d st=%s", s->n, s->st);
  if (s->n && s->why[0]) SET_PUT(" why=%s", s->why);
#undef SET_PUT
  if (!k) return 0;
  memmove(b, b + 1, k);
  return k - 1;
}

// The value after `"key":` in our own programs' flat JSON, or NULL.
static inline const char* set_json(const char* j, const char* key) {
  char k[40];
  snprintf(k, sizeof k, "\"%s\":", key);
  const char* p = strstr(j, k);
  return p ? p + strlen(k) : NULL;
}
static inline int set_json_int(const char* j, const char* key) {
  const char* p = set_json(j, key);
  if (!p) return kSetUnknown;
  if (!strncmp(p, "true", 4)) return 1;
  if (!strncmp(p, "false", 5)) return 0;
  char* end;
  const long v = strtol(p, &end, 10);
  return end == p ? kSetUnknown : (int)v;
}
