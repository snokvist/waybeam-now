// SPDX-License-Identifier: GPL-2.0-or-later
// now_bench: the tool for bench cells 1 and 2 (docs/BENCH.md). Both ends run
// the same binary with opposite roles. Each end sends unicast DATA to WIRE v1
// (counter + epoch, hardware ACK, retry 16 pinned at the rate) and a RECEIPT
// every 25 ms at MCS2, runs the receiver rules (WIRE §7) and the sender
// arithmetic (WIRE §8), and prints one NDJSON line a second on stdout plus a
// summary line at exit. Logs go to stderr.
//
// Not the link: no sockets, no rate loop, no capacity statement (§12). The
// DATA payload carries the host monotonic µs at handover, so `lat_us` is
// handover-to-delivery — meaningful only when both ends run on ONE host.
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "now/pacer.h"
#include "now/radio.h"
#include "now/rate.h"
#include "now/receiver.h"
#include "now/sender.h"
#include "now/wire.h"

using namespace now;

namespace {

constexpr uint64_t kReceiptIntervalUs = 25000;  // WIRE §7
constexpr uint64_t kSendStuckUs = 2000000;       // ARCHITECTURE §5.5
constexpr uint8_t kFloorMcs = 2;                 // D16
constexpr size_t kMinBenchPayload = 12;          // t_us (8) + counter (4)
constexpr size_t kMaxSamples = 4000000;

struct Opts {
  std::string adapter;
  uint8_t role = 0;
  uint16_t link_id = 0x5742;
  uint8_t channel = 36;
  uint8_t mcs = 4;      // the fixed video rate, or with --loop the home rate
  bool loop = false;    // the §5.3 rate loop between the floor and --mcs
  uint32_t pps = 0;     // 0 = no DATA (receipts only)
  bool sat = false;     // saturate: send DATA as fast as the gates allow
  size_t len = 1400;
  std::optional<int> txpwr_qdb;
  uint32_t duration_s = 10;
  bool pacer = true;
  bool inflight = true;
  bool ack = true;      // arm the ACK responder on our node address
  bool tx_report = false;
  bool probe = false;
  bool verbose = false;
};

void usage() {
  std::fprintf(stderr,
               "usage: now_bench --adapter VID:PID[@BUS-PORT] --role 0|1 [options]\n"
               "  --link-id HEX      16-bit link id (default 5742)\n"
               "  --channel N        5 GHz channel, 20 MHz (default 36)\n"
               "  --mcs 2..5         DATA rate (default 4); receipts always MCS2\n"
               "  --loop             rate loop (ARCHITECTURE 5.3): start at MCS2, trial up to --mcs;\n"
               "                     the peer counts a trial copy of a delivered frame in rx.dup\n"
               "  --pps N|sat        DATA frames/s, or saturate; omit = receipts only\n"
               "  --len N            DATA payload bytes, %zu..%zu (default 1400)\n"
               "  --txpwr-qdb N      TX power offset, quarter dB, relative to the chip default\n"
               "  --duration S       seconds (default 10)\n"
               "  --no-pacer         hand DATA over without the airtime pacer\n"
               "  --no-inflight      in-flight bound off (in-flight still logged)\n"
               "  --no-ack           do not arm the ACK responder (forces the peer's retries)\n"
               "  --tx-report        per-frame CCX reports (88x2 parts; the 8733BU has none)\n"
               "  --probe            bring the adapter up, print what it is, exit\n"
               "  -v                 info logging on stderr\n",
               kMinBenchPayload, kMaxPayload);
}

bool parse(int argc, char** argv, Opts* o) {
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    auto val = [&]() -> const char* { return i + 1 < argc ? argv[++i] : nullptr; };
    const char* v = nullptr;
    if (a == "--adapter" && (v = val())) o->adapter = v;
    else if (a == "--role" && (v = val())) o->role = uint8_t(std::atoi(v));
    else if (a == "--link-id" && (v = val())) o->link_id = uint16_t(std::strtoul(v, nullptr, 16));
    else if (a == "--channel" && (v = val())) o->channel = uint8_t(std::atoi(v));
    else if (a == "--mcs" && (v = val())) o->mcs = uint8_t(std::atoi(v));
    else if (a == "--pps" && (v = val())) {
      if (std::string(v) == "sat") o->sat = true;
      else o->pps = uint32_t(std::atoi(v));
    } else if (a == "--len" && (v = val())) o->len = size_t(std::atoi(v));
    else if (a == "--txpwr-qdb" && (v = val())) o->txpwr_qdb = std::atoi(v);
    else if (a == "--duration" && (v = val())) o->duration_s = uint32_t(std::atoi(v));
    else if (a == "--loop") o->loop = true;
    else if (a == "--no-pacer") o->pacer = false;
    else if (a == "--no-inflight") o->inflight = false;
    else if (a == "--no-ack") o->ack = false;
    else if (a == "--tx-report") o->tx_report = true;
    else if (a == "--probe") o->probe = true;
    else if (a == "-v") o->verbose = true;
    else return false;
  }
  if (o->adapter.empty() || o->role > 1) return false;
  if (o->mcs < 2 || o->mcs > 5) return false;  // D15: the rate list
  if (o->len < kMinBenchPayload || o->len > kMaxPayload) return false;
  if (o->channel < 36) return false;           // 5 GHz only (ARCHITECTURE §3)
  return true;
}

devourer::TxMode ht(uint8_t mcs) {
  devourer::TxMode m;
  m.mode = devourer::TxMode::Mode::HT;
  m.ht_mcs = mcs;
  m.bw_mhz = 20;
  return m;  // BCC, long GI, no STBC: the defaults
}

uint32_t draw_epoch() {
  std::random_device rd;
  uint32_t r = 0;
  while (r == 0) r = uint32_t(rd());
  return r;
}

struct Pct {
  uint64_t p50 = 0, p99 = 0, max = 0;
};
Pct pct(std::vector<uint32_t>& v) {
  Pct p;
  if (v.empty()) return p;
  std::sort(v.begin(), v.end());
  p.p50 = v[v.size() / 2];
  p.p99 = v[std::min(v.size() - 1, v.size() * 99 / 100)];
  p.max = v.back();
  return p;
}

// Per-second counters; everything under State::mu.
struct Sec {
  uint64_t data = 0, send_fail = 0, receipts_sent = 0, trials_sent = 0, rate_changes = 0;
  std::vector<uint32_t> send_us;
  uint32_t in_flight = 0, in_flight_max = 0;
  uint64_t judged = 0, delivered = 0, lost = 0, tail_lost = 0, retried = 0;
  uint64_t heard = 0, rx_delivered = 0, rx_bytes = 0, dup = 0, retry_any = 0, retry_first = 0, receipts = 0;
  int64_t rssi_sum = 0;
  uint64_t rssi_n = 0;
  std::vector<uint32_t> lat_us;
  // Unicast DATA heard, by the chip's RX rate code: first airings and Retry
  // copies apart, so a sender without tx.report still shows whether its
  // retries stay at the frame's rate (cell 2).
  std::map<uint16_t, uint64_t> rx_rate, rx_rate_retry;
};

struct State {
  std::mutex mu;
  Receiver rx;
  Sender tx;
  RateLoop loop;
  Sec sec;
  std::vector<uint32_t> all_send_us, all_lat_us;
  uint64_t tot_data = 0, tot_delivered = 0, tot_lost = 0, tot_retried = 0, tot_rx_delivered = 0;
  uint64_t tot_retry_any = 0, tot_retry_first = 0;
  State(uint16_t id, uint8_t role, uint32_t epoch, uint8_t home) : rx(id, role), tx(epoch), loop(home) {}
  // The video rate now; a loop step rebases the sender (WIRE §8). Caller holds mu.
  void rate_changed() {
    tx.on_rate_change();
    sec.rate_changes++;
  }
};

// TX reports arrive on the backend's C2H thread: atomics only.
struct TxrStats {
  std::atomic<uint64_t> n{0}, airings{0}, retry_drops{0}, retries_max{0};
  std::atomic<uint64_t> rate[128] = {};
};

std::atomic<bool> g_stop{false};
void on_signal(int) { g_stop = true; }

}  // namespace

int main(int argc, char** argv) {
  Opts o;
  if (!parse(argc, argv, &o)) {
    usage();
    return 64;
  }
  AdapterSpec spec;
  if (!parse_adapter_spec(o.adapter, &spec)) {
    std::fprintf(stderr, "bad --adapter %s\n", o.adapter.c_str());
    return 64;
  }
  auto logger = std::make_shared<Logger>();
  const Mac own = node_addr(o.link_id, o.role), peer = node_addr(o.link_id, o.role ? 0 : 1);
  const Mac group = group_addr(o.link_id), link = link_addr(o.link_id);

  RadioCfg cfg;
  cfg.channel = o.channel;
  cfg.link_id = o.link_id;
  if (o.ack) cfg.ack_addr = own;
  cfg.txpwr_offset_qdb = o.txpwr_qdb;
  cfg.tx_report = o.tx_report;
  cfg.log_level = o.verbose ? Logger::Level::Info : Logger::Level::Warn;

  std::string err;
  auto ad = Adapter::open(spec, cfg, logger, &err);
  if (!ad) {
    std::fprintf(stderr, "open: %s\n", err.c_str());
    return 2;
  }
  TxrStats txr;
  if (o.tx_report) {
    ad->set_tx_report_sink([&txr](const devourer::TxReport& r) {
      if (!r.valid || r.bmc) return;
      txr.n++;
      txr.airings += uint64_t(r.data_retries) + 1;
      if (r.state == 1) txr.retry_drops++;
      uint64_t m = txr.retries_max.load();
      while (r.data_retries > m && !txr.retries_max.compare_exchange_weak(m, r.data_retries)) {
      }
      txr.rate[r.final_rate & 127]++;
    });
  }
  if (!ad->bring_up(&err)) {
    std::fprintf(stderr, "bring_up: %s\n", err.c_str());
    return 2;
  }
  std::printf("{\"ev\":\"up\",\"chip\":\"%s\",\"adapter\":\"%s\",\"role\":%u,\"link_id\":\"%04x\",\"channel\":%u,"
              "\"mcs\":%u,\"node\":\"%02x:%02x:%02x:%02x:%02x:%02x\",\"ack\":%s,\"txpwr_qdb\":%d,\"pps\":%s,"
              "\"len\":%zu,\"pacer\":%s,\"inflight\":%s,\"tx_report\":%s,\"loop\":%s}\n",
              ad->chip_name(), format_adapter_spec(spec).c_str(), o.role, o.link_id, o.channel, o.mcs, own[0], own[1],
              own[2], own[3], own[4], own[5], o.ack ? "true" : "false", o.txpwr_qdb.value_or(0),
              o.sat ? "\"sat\"" : std::to_string(o.pps).c_str(), o.len, o.pacer ? "true" : "false",
              o.inflight ? "true" : "false", o.tx_report ? "true" : "false", o.loop ? "true" : "false");
  std::fflush(stdout);
  if (o.probe) {
    ad->stop();
    return 0;
  }

  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);

  const uint32_t epoch = draw_epoch();
  State st(o.link_id, o.role, epoch, o.mcs);
  st.tx.set_gate_enabled(o.inflight);
  std::atomic<uint64_t> send_started_us{0};
  std::atomic<int> exit_code{0};

  // TX thread: receipts first, then DATA through the gates.
  std::thread txt([&] {
    Pacer pacer;
    const devourer::TxMode floor_mode = ht(kFloorMcs);
    const size_t data_mpdu = kHdrsLen + o.len + kFcsLen;
    const double rcpt_air = airtime_us(kHdrsLen + kReceiptLen + kFcsLen, kFloorMcs);
    const uint64_t data_gap_us = o.pps ? 1000000 / o.pps : 0;
    uint32_t rcpt_seq = 0;
    uint64_t next_rcpt = now_us(), next_data = now_us();
    std::vector<uint8_t> payload(o.len);
    for (size_t i = kMinBenchPayload; i < o.len; i++) payload[i] = uint8_t(i);
    auto timed_send = [&](const devourer::TxMode& m, const std::vector<uint8_t>& f, uint64_t* dur) {
      const uint64_t t0 = now_us();
      send_started_us = t0;
      const bool ok = ad->send(m, f.data(), f.size());
      send_started_us = 0;
      *dur = now_us() - t0;
      return ok;
    };
    while (!g_stop) {
      uint64_t now = now_us();
      if (now >= next_rcpt) {
        Receipt r;
        {
          std::lock_guard<std::mutex> lk(st.mu);
          r = st.rx.make_receipt();
        }
        LinkHeader h;
        h.type = kTypeReceipt;
        h.epoch = epoch;
        h.counter = ++rcpt_seq;
        uint8_t b[kReceiptLen];
        encode_receipt(r, b);
        auto f = build_mpdu(group, own, link, h, b, sizeof b);
        uint64_t dur;
        timed_send(floor_mode, f, &dur);
        pacer.sent(now_us(), rcpt_air);
        next_rcpt += kReceiptIntervalUs;
        if (next_rcpt < now) next_rcpt = now + kReceiptIntervalUs;
        std::lock_guard<std::mutex> lk(st.mu);
        st.sec.receipts_sent++;
        continue;
      }
      const bool want_data = (o.sat || (o.pps && now >= next_data)) && (!o.pacer || pacer.ready(now));
      if (want_data) {
        uint32_t c = 0;
        bool allowed, trial = false;
        uint8_t mcs = o.mcs;
        {
          std::lock_guard<std::mutex> lk(st.mu);
          const uint64_t ms = now_us() / 1000;
          if (o.loop && st.loop.tick(st.tx.link_up(ms), ms)) st.rate_changed();
          allowed = st.tx.data_allowed(ms);
          if (allowed) c = st.tx.take_counter();
          if (c && o.loop) {
            mcs = st.loop.rate();
            trial = st.loop.on_video(c, ms);
          }
        }
        if (allowed && !c) {
          logger->error("frame counter would wrap; exiting for a restart (WIRE §3)");
          exit_code = 5;
          g_stop = true;
          break;
        }
        // A gate or link-down stall is not replayed as a burst afterwards.
        if (!allowed && o.pps && next_data + data_gap_us < now) next_data = now;
        if (c) {
          LinkHeader h;
          h.type = kTypeData;
          h.flags = kFlagVideo;
          h.epoch = epoch;
          h.counter = c;
          const uint64_t t = now_us();
          std::memcpy(payload.data(), &t, 8);
          std::memcpy(payload.data() + 8, &c, 4);
          auto f = build_mpdu(peer, own, link, h, payload.data(), payload.size());
          uint64_t dur;
          const bool ok = timed_send(ht(mcs), f, &dur);
          if (o.pacer) pacer.sent(now_us(), airtime_us(data_mpdu, mcs));
          bool trial_ok = true;
          if (trial) {  // WIRE §4: right after the frame it copies, group-addressed, aired once
            h.flags |= kFlagTrial;
            auto tf = build_mpdu(group, own, link, h, payload.data(), payload.size());
            uint64_t tdur;
            trial_ok = timed_send(ht(uint8_t(mcs + 1)), tf, &tdur);  // RateLoop::trial_rate()
            if (o.pacer) pacer.sent(now_us(), airtime_us(data_mpdu, uint8_t(mcs + 1)));
          }
          if (o.pps) {
            next_data += data_gap_us;
            if (next_data + data_gap_us < now) next_data = now;  // a slow send does not become a burst
          }
          std::lock_guard<std::mutex> lk(st.mu);
          st.sec.data++;
          st.tot_data++;
          if (trial) st.sec.trials_sent++;
          if (!trial_ok) st.sec.send_fail++;
          if (!ok) st.sec.send_fail++;
          st.sec.send_us.push_back(uint32_t(std::min<uint64_t>(dur, UINT32_MAX)));
          if (st.all_send_us.size() < kMaxSamples) st.all_send_us.push_back(uint32_t(std::min<uint64_t>(dur, UINT32_MAX)));
          continue;
        }
      }
      // Nothing to send now: sleep to the next event, at most 1 ms.
      uint64_t until = next_rcpt;
      if (o.pps) until = std::min(until, next_data);
      if (o.pacer && (o.sat || o.pps)) until = std::min(until, std::max(pacer.next_us(), now + 50));
      const uint64_t wait = until > now ? std::min<uint64_t>(until - now, 1000) : 50;
      usleep(useconds_t(wait));
    }
  });

  // RX + stats on this thread.
  const uint64_t t_start = now_us();
  uint64_t next_sec = t_start + 1000000;
  uint32_t sec_n = 0;
  devourer::TxStats ts_prev = ad->tx_stats();
  uint64_t txr_n_prev = 0, txr_air_prev = 0, txr_drop_prev = 0;
  uint64_t rate_prev[128] = {};
  auto c_prev = ad->counters();
  RxFrame fr;
  while (!g_stop) {
    if (ad->pop_rx(&fr, 20)) {
      std::lock_guard<std::mutex> lk(st.mu);
      Verdict v = st.rx.on_frame(fr.mpdu.data(), fr.mpdu.size());
      if (v.drop != Drop::Foreign && v.drop != Drop::BadMagic && v.drop != Drop::Malformed) {
        st.sec.heard++;
        st.sec.rssi_sum += fr.rssi_dbm;
        st.sec.rssi_n++;
        if (v.retry_bit) {
          st.sec.retry_any++;
          st.tot_retry_any++;
        }
      }
      if (v.peer_restarted) {
        st.tx.on_peer_restart();
        st.loop.on_peer_restart();
      }
      if (v.kind == Verdict::Kind::Deliver || v.drop == Drop::Duplicate)
        (v.retry_bit ? st.sec.rx_rate_retry : st.sec.rx_rate)[fr.rate]++;
      if (v.kind == Verdict::Kind::Deliver) {
        st.sec.rx_delivered++;
        st.tot_rx_delivered++;
        st.sec.rx_bytes += v.payload_len;
        if (v.retry_bit) {
          st.sec.retry_first++;
          st.tot_retry_first++;
        }
        if (v.payload_len >= kMinBenchPayload) {
          uint64_t t;
          std::memcpy(&t, v.payload, 8);
          if (fr.t_us >= t) {
            const uint32_t l = uint32_t(std::min<uint64_t>(fr.t_us - t, UINT32_MAX));
            st.sec.lat_us.push_back(l);
            if (st.all_lat_us.size() < kMaxSamples) st.all_lat_us.push_back(l);
          }
        }
      } else if (v.kind == Verdict::Kind::Receipt) {
        st.sec.receipts++;
        Judgement j = st.tx.on_receipt(v.receipt, fr.t_us / 1000);
        if (o.loop && st.loop.on_receipt(v.receipt, v.receipt_seq, j, epoch, fr.t_us / 1000)) st.rate_changed();
        st.sec.in_flight = j.in_flight;
        st.sec.in_flight_max = std::max(st.sec.in_flight_max, j.in_flight);
        if (j.judged) {
          st.sec.judged++;
          st.sec.delivered += j.delivered;
          st.sec.lost += j.lost;
          st.sec.tail_lost += j.tail_lost;
          st.sec.retried += j.retried;
          st.tot_delivered += j.delivered;
          st.tot_lost += j.lost;
          st.tot_retried += j.retried;
        }
      } else if (v.drop == Drop::Duplicate) {
        st.sec.dup++;
      }
    }
    // Watchdogs: a send stuck past 2 s, or the RX worker gone (device lost).
    const uint64_t ss = send_started_us.load();  // before `now`: ss <= now
    const uint64_t now = now_us();
    if (ss && now > ss && now - ss > kSendStuckUs) {
      logger->error("send stuck for {} ms; exiting (ARCHITECTURE §5.5)", (now - ss) / 1000);
      std::fflush(nullptr);
      _exit(4);
    }
    std::string why;
    if (ad->rx_failed(&why)) {
      logger->error("RX worker failed: {}", why);
      exit_code = 2;
      g_stop = true;
    }
    if (now >= t_start + uint64_t(o.duration_s) * 1000000) g_stop = true;
    if (now < next_sec) continue;  // a partial last second is not printed; the summary covers it
    next_sec += 1000000;
    sec_n++;

    Sec s;
    bool up, hears, gated;
    uint64_t write_offs, troubles;
    uint8_t rate;
    {
      std::lock_guard<std::mutex> lk(st.mu);
      s = std::move(st.sec);
      st.sec = Sec{};
      up = st.tx.link_up(now / 1000);
      hears = st.tx.peer_hears();
      gated = st.tx.gated();
      write_offs = st.tx.write_offs();
      troubles = st.loop.troubles();
      rate = o.loop ? st.loop.rate() : o.mcs;
    }
    const Pct sp = pct(s.send_us), lp = pct(s.lat_us);
    const devourer::TxStats ts = ad->tx_stats();
    const auto c = ad->counters();
    const uint64_t tn = txr.n.load(), ta = txr.airings.load(), td = txr.retry_drops.load();
    auto hist = [](const std::map<uint16_t, uint64_t>& m) {
      std::string out;
      for (const auto& [r, n] : m) out += (out.empty() ? "" : ",") + std::string("\"") + std::to_string(r) + "\":" + std::to_string(n);
      return out;
    };
    const std::string rxr = hist(s.rx_rate), rxrr = hist(s.rx_rate_retry);
    std::string rates;
    for (int r = 0; r < 128; r++) {
      const uint64_t v = txr.rate[r].load();
      if (v != rate_prev[r]) {
        rates += (rates.empty() ? "" : ",") + std::string("\"") + std::to_string(r) + "\":" + std::to_string(v - rate_prev[r]);
        rate_prev[r] = v;
      }
    }
    std::printf(
        "{\"ev\":\"sec\",\"t\":%u,\"role\":%u,"
        "\"tx\":{\"data\":%" PRIu64 ",\"send_fail\":%" PRIu64 ",\"rcpt_sent\":%" PRIu64 ",\"send_us_p50\":%" PRIu64
        ",\"send_us_p99\":%" PRIu64 ",\"send_us_max\":%" PRIu64 ",\"in_flight\":%u,\"in_flight_max\":%u,"
        "\"gated\":%s,\"write_offs\":%" PRIu64 ",\"link_up\":%s,\"peer_hears\":%s,\"judged\":%" PRIu64
        ",\"delivered\":%" PRIu64 ",\"lost\":%" PRIu64 ",\"tail_lost\":%" PRIu64 ",\"retried\":%" PRIu64
        ",\"goodput_kbps\":%" PRIu64 ",\"dev_submitted\":%" PRIu64 ",\"dev_failed\":%" PRIu64 ",\"dev_inflight\":%u,"
        "\"mcs\":%u,\"trials\":%" PRIu64 ",\"rate_changes\":%" PRIu64 ",\"troubles\":%" PRIu64 "},"
        "\"rx\":{\"heard\":%" PRIu64 ",\"delivered\":%" PRIu64 ",\"goodput_kbps\":%" PRIu64 ",\"dup\":%" PRIu64
        ",\"retry_any\":%" PRIu64 ",\"retry_first\":%" PRIu64 ",\"receipts\":%" PRIu64
        ",\"rssi\":%.1f,\"lat_us_p50\":%" PRIu64 ",\"lat_us_p99\":%" PRIu64 ",\"lat_us_max\":%" PRIu64
        ",\"q_drop\":%" PRIu64 ",\"crc\":%" PRIu64 ",\"foreign\":%" PRIu64
        ",\"rates\":{%s},\"rates_retry\":{%s}},"
        "\"txr\":{\"n\":%" PRIu64 ",\"airings_mean\":%.3f,\"retry_drops\":%" PRIu64 ",\"rates\":{%s}}}\n",
        sec_n, o.role, s.data, s.send_fail, s.receipts_sent, sp.p50, sp.p99, sp.max, s.in_flight, s.in_flight_max,
        gated ? "true" : "false", write_offs, up ? "true" : "false", hears ? "true" : "false", s.judged, s.delivered,
        s.lost, s.tail_lost, s.retried, s.delivered * o.len * 8 / 1000, ts.submitted - ts_prev.submitted,
        ts.failed - ts_prev.failed, ts.inflight, rate, s.trials_sent, s.rate_changes, troubles, s.heard, s.rx_delivered, s.rx_bytes * 8 / 1000, s.dup, s.retry_any,
        s.retry_first, s.receipts, s.rssi_n ? double(s.rssi_sum) / double(s.rssi_n) : 0.0, lp.p50, lp.p99, lp.max,
        c.rx_dropped_q - c_prev.rx_dropped_q, c.rx_crc - c_prev.rx_crc, c.rx_foreign - c_prev.rx_foreign,
        rxr.c_str(), rxrr.c_str(),
        tn - txr_n_prev, tn > txr_n_prev ? double(ta - txr_air_prev) / double(tn - txr_n_prev) : 0.0,
        td - txr_drop_prev, rates.c_str());
    std::fflush(stdout);
    ts_prev = ts;
    c_prev = c;
    txr_n_prev = tn;
    txr_air_prev = ta;
    txr_drop_prev = td;
  }

  {
    ShutdownWatchdog wd(logger, 3000);
    txt.join();
    ad->stop();
  }
  std::lock_guard<std::mutex> lk(st.mu);
  const Pct sp = pct(st.all_send_us), lp = pct(st.all_lat_us);
  std::printf("{\"ev\":\"summary\",\"role\":%u,\"secs\":%u,\"data\":%" PRIu64 ",\"delivered\":%" PRIu64
              ",\"lost\":%" PRIu64 ",\"retried\":%" PRIu64 ",\"rx_delivered\":%" PRIu64 ",\"retry_any\":%" PRIu64
              ",\"retry_first\":%" PRIu64 ",\"send_us_p50\":%" PRIu64 ",\"send_us_p99\":%" PRIu64
              ",\"send_us_max\":%" PRIu64 ",\"lat_us_p50\":%" PRIu64 ",\"lat_us_p99\":%" PRIu64
              ",\"lat_us_max\":%" PRIu64 ",\"txr_n\":%" PRIu64 ",\"txr_airings_mean\":%.3f,\"txr_retries_max\":%" PRIu64
              ",\"txr_retry_drops\":%" PRIu64 "}\n",
              o.role, sec_n, st.tot_data, st.tot_delivered, st.tot_lost, st.tot_retried, st.tot_rx_delivered,
              st.tot_retry_any, st.tot_retry_first, sp.p50, sp.p99, sp.max, lp.p50, lp.p99, lp.max, txr.n.load(),
              txr.n ? double(txr.airings.load()) / double(txr.n.load()) : 0.0, txr.retries_max.load(),
              txr.retry_drops.load());
  return exit_code;
}
