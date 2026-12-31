// SPDX-License-Identifier: GPL-2.0-only
// now_bench: the tool for bench cells 1 and 2 (docs/BENCH.md). Both ends run
// the same binary with opposite roles. Each end sends unicast DATA to WIRE v2
// (counter + epoch, hardware ACK, retry 16 pinned at the rate) and a RECEIPT
// every 25 ms at MCS2, runs the receiver rules (WIRE §7) and the sender
// arithmetic (WIRE §8), and prints one NDJSON line a second on stdout plus a
// summary line at exit. Logs go to stderr.
//
// Not the link: no sockets, no capacity statement (that is now_link). The
// DATA payload carries the host monotonic µs at handover, so `lat_us` is
// handover-to-delivery — meaningful only when both ends run on ONE host.
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "now/link.h"
#include "now/radio.h"

using namespace now;

namespace {

constexpr uint64_t kReceiptIntervalUs = Link::kReceiptIntervalMs * 1000;
constexpr size_t kMinBenchPayload = 14;          // t_us (8) + counter (4) + coding (1) + MCS (1)
constexpr size_t kMaxSamples = 4000000;

struct Opts {
  std::string adapter;
  uint8_t role = 0;
  uint16_t link_id = 0x5742;
  uint8_t channel = 36;
  uint8_t mcs = 4;      // the DATA rate while up (not the mode's, D45)
  std::vector<uint8_t> mcs_list;  // --mcs A,B,..: a walk. Frame `counter` goes at [(counter / 2) % n], up or blind
  uint32_t pps = 0;     // 0 = no DATA (receipts only)
  bool sat = false;     // saturate: keep one video datagram queued, so DATA goes as fast as the send call returns
  size_t len = 1400;
  size_t len_hi = 0;    // --len A-B: a sweep, frame `counter` carries A + (counter / 2) % (B - A + 1) bytes
  std::optional<int> txpwr_qdb;
  uint32_t duration_s = 10;
  uint8_t retry = RadioCfg{}.retry_limit;               // D33, for the attenuator sweep
  unsigned lifetime_us = RadioCfg{}.lifetime_us;        // D21; 0: stock queue and EDCA
  unsigned ack_timeout_us = RadioCfg{}.ack_timeout_us;  // D22
  bool narrow = false;  // a 10 MHz channel, receipts at MCS0 (link.h NOW_MODE_10MHZ)
  bool ack = true;      // arm the ACK responder on our node address
  bool mute = false;    // no ACKs and no receipts: the peer's return path fails (D23)
  bool tx_report = false;
  std::string fw_dir;
  bool stbc = true;  // D26; --no-stbc for an A/B
  enum class Ldpc { Off, On, Alt } ldpc = Ldpc::Off;  // DATA only; receipts stay BCC, an RTL8733B decodes no other
  bool probe = false;
  bool verbose = false;
};

void usage() {
  std::fprintf(stderr,
               "usage: now_bench --adapter VID:PID[@BUS-PORT] --role 0|1 [options]\n"
               "  --link-id HEX      16-bit link id (default 5742)\n"
               "  --channel N        5 GHz channel, 20 MHz (default 36)\n"
               "  --mcs 0..7[,..]    DATA rate (default 4); receipts always MCS2. A list, with --ldpc alt: the\n"
               "                     rates in turn, blind frames too, for a walk against a --mute ground\n"
               "  --pps N|sat        DATA frames/s, or saturate; omit = receipts only\n"
               "  --len N[-M]        DATA payload bytes, %zu..%zu (default 1400). N-M: every length in turn, blind\n"
               "                     frames too at --mcs; the receiver's last line counts what arrived of each\n"
               "  --txpwr-qdb N      TX power offset, quarter dB, relative to the chip default\n"
               "  --duration S       seconds (default 10)\n"
               "  --retry N          retry limit (default 7, D33)\n"
               "  --lifetime-us N    chip AC lifetime (default 68000, D21); 0 = stock queue and EDCA\n"
               "  --ack-timeout-us N ACK wait before a retry, 64..255 (default 64, D22)\n"
               "  --width-10            a 10 MHz channel, receipts at MCS0; --mcs takes 0 too. On both ends\n"
               "  --no-ack           do not arm the ACK responder (forces the peer's retries)\n"
               "  --mute             no ACKs and no receipts: the peer's return path fails (D23)\n"
               "  --tx-report        per-frame CCX reports\n"
               "  --no-stbc          no STBC on a two-chain sender (D26 A/B)\n"
               "  --ldpc on|off|alt  LDPC-coded DATA (default off); alt: every other frame, so that both\n"
               "                     codings meet the same channel. Receipts stay BCC\n"
               "  --fw-dir DIR       MT7921/MT7922: its firmware files, decompressed\n"
               "  --probe            bring the adapter up, print what it is, exit\n"
               "  -v                 info logging on stderr\n",
               kMinBenchPayload, kMaxPayload);
}

// A whole number up to `max` at `p`, ended by one of `ends` or the string's end; where it ended, or
// nullptr.
const char* number(const char* p, unsigned long max, const char* ends, unsigned long* out) {
  if (*p < '0' || *p > '9') return nullptr;
  char* e = nullptr;
  *out = std::strtoul(p, &e, 10);
  return *out <= max && (!*e || std::strchr(ends, *e)) ? e : nullptr;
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
    else if (a == "--mcs" && (v = val())) {
      o->mcs_list.clear();
      for (const char* p = v;; p++) {  // the link itself uses 1..5; 0, 6 and 7 are for the coding A/B
        unsigned long m;
        if (!(p = number(p, 7, ",", &m))) return false;
        if (std::count(o->mcs_list.begin(), o->mcs_list.end(), m)) return false;
        o->mcs_list.push_back(uint8_t(m));
        if (!*p) break;
      }
      o->mcs = o->mcs_list[0];
    } else if (a == "--pps" && (v = val())) {
      if (std::string(v) == "sat") o->sat = true;
      else o->pps = uint32_t(std::atoi(v));
    } else if (a == "--len" && (v = val())) {
      unsigned long lo, hi = 0;
      const char* p = number(v, kMaxPayload, "-", &lo);
      if (!p || (*p && !number(p + 1, kMaxPayload, "", &hi))) return false;
      if (*p && hi <= lo) return false;
      o->len = lo, o->len_hi = hi;
    } else if (a == "--txpwr-qdb" && (v = val())) o->txpwr_qdb = std::atoi(v);
    else if (a == "--duration" && (v = val())) o->duration_s = uint32_t(std::atoi(v));
    else if (a == "--retry" && (v = val())) o->retry = uint8_t(std::atoi(v));
    else if (a == "--lifetime-us" && (v = val())) o->lifetime_us = unsigned(std::strtoul(v, nullptr, 10));
    else if (a == "--ack-timeout-us" && (v = val())) o->ack_timeout_us = unsigned(std::strtoul(v, nullptr, 10));
    else if (a == "--width-10") o->narrow = true;
    else if (a == "--no-ack") o->ack = false;
    else if (a == "--mute") o->mute = true, o->ack = false;
    else if (a == "--tx-report") o->tx_report = true;
    else if (a == "--no-stbc") o->stbc = false;
    else if (a == "--ldpc" && (v = val())) {
      const std::string s = v;
      if (s == "on") o->ldpc = Opts::Ldpc::On;
      else if (s == "alt") o->ldpc = Opts::Ldpc::Alt;
      else if (s == "off") o->ldpc = Opts::Ldpc::Off;
      else return false;
    }
    else if (a == "--fw-dir" && (v = val())) o->fw_dir = v;
    else if (a == "--probe") o->probe = true;
    else if (a == "-v") o->verbose = true;
    else return false;
  }
  if (o->adapter.empty() || o->role > 1) return false;
  if (o->mcs_list.size() > 1 && o->ldpc != Opts::Ldpc::Alt) return false;
  if (o->retry < 1 || o->retry > 63) return false;
  if (o->ack_timeout_us < 64 || o->ack_timeout_us > 255) return false;  // D22 floor
  if (o->len < kMinBenchPayload || o->len > kMaxPayload) return false;
  if (o->len_hi && o->mcs_list.size() > 1) return false;
  if (o->channel < 36) return false;           // 5 GHz only (ARCHITECTURE §3)
  return true;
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
  uint64_t data = 0, blind = 0, send_fail = 0, receipts_sent = 0, rcpt_fail = 0;
  std::vector<uint32_t> send_us;
  uint64_t judged = 0, rejected = 0, delivered = 0, lost = 0, retried = 0;
  uint64_t heard = 0, rx_delivered = 0, rx_bytes = 0, dup = 0, retry_any = 0, retry_first = 0, receipts = 0;
  int64_t rssi_sum = 0;
  uint64_t rssi_n = 0;
  std::vector<uint32_t> lat_us;
  // Unicast DATA heard, by the chip's RX rate code: first airings and Retry
  // copies apart, so a sender without tx.report still shows whether its
  // retries stay at the frame's rate (cell 2).
  std::map<uint16_t, uint64_t> rx_rate, rx_rate_retry;
  // --ldpc: unicast DATA by the coding its sender asked for ([0] BCC, [1] LDPC, from the payload),
  // not by the chip's flag, which an RTL8814A never sets; flagged counts that flag.
  struct Coding {
    uint64_t sent = 0;  // sender: handed over, unicast
    uint64_t first = 0, retry = 0, delivered = 0, flagged = 0;  // receiver: first airings, Retry copies
    void add(const Coding& o) {
      sent += o.sent, first += o.first, retry += o.retry, delivered += o.delivered, flagged += o.flagged;
    }
  } coding[2];
  // The same by MCS, first airings, blind ones too, and the counters they span: tools/ldpc_walk.py
  // knows from the counter what each missing frame was.
  uint64_t walk[8][2] = {}, walk_flagged[2] = {};  // flagged: LDPC by the chip's own word
  uint32_t ctr_lo = 0, ctr_hi = 0;
  bool anew = false;  // the sender was started anew in this second: counted from there
};

std::string coding_json(const Sec::Coding (&c)[2]) {
  std::string out;
  for (int l = 0; l < 2; l++)
    out += std::string(l ? "," : "") + "\"" + (l ? "ldpc" : "bcc") + "\":{\"sent\":" + std::to_string(c[l].sent) +
           ",\"first\":" + std::to_string(c[l].first) + ",\"retry\":" + std::to_string(c[l].retry) +
           ",\"delivered\":" + std::to_string(c[l].delivered) + ",\"flagged\":" + std::to_string(c[l].flagged) + "}";
  return out;
}

struct State {
  std::mutex mu;
  Link link;
  Sec sec;
  std::vector<uint32_t> all_send_us, all_lat_us;
  uint64_t tot_data = 0, tot_delivered = 0, tot_lost = 0, tot_retried = 0, tot_rx_delivered = 0;
  uint64_t tot_retry_any = 0, tot_retry_first = 0;
  Sec::Coding tot_coding[2];
  std::map<size_t, std::array<uint32_t, 2>> lens;  // delivered DATA by payload length, BCC and LDPC
  explicit State(const LinkConfig& c) : link(c) {}
};

// What now_bench adds to Adapter::Counters' TX-report counts: the final-rate
// histogram and the longest chain. On the backend's C2H thread: atomics only.
struct TxrStats {
  std::atomic<uint64_t> retries_max{0};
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
  const Mac own = node_addr(o.link_id, o.role);

  RadioCfg cfg;
  cfg.channel = o.channel;
  cfg.link_id = o.link_id;
  if (o.ack) cfg.ack_addr = own;
  cfg.txpwr_offset_qdb = o.txpwr_qdb;
  cfg.fw_dir = o.fw_dir;
  cfg.tx_report = o.tx_report;  // 1: every frame
  cfg.stbc = o.stbc;
  cfg.retry_limit = o.retry;
  cfg.lifetime_us = o.lifetime_us;
  cfg.sends_video = o.sat || o.pps > 0;
  cfg.ack_timeout_us = o.ack_timeout_us;
  cfg.narrow = o.narrow;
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
      uint64_t m = txr.retries_max.load();
      while (r.data_retries > m && !txr.retries_max.compare_exchange_weak(m, r.data_retries)) {
      }
      txr.rate[r.final_rate & 127]++;
    });
  }
  if (o.ldpc != Opts::Ldpc::Off && !ad->ldpc_tx()) {
    std::fprintf(stderr, "--ldpc: %s cannot send LDPC\n", ad->chip_name());
    return 2;
  }
  if (!ad->bring_up(&err)) {
    std::fprintf(stderr, "bring_up: %s\n", err.c_str());
    return 2;
  }
  std::string list;
  for (uint8_t m : o.mcs_list) list += (list.empty() ? "" : ",") + std::to_string(m);
  std::printf("{\"ev\":\"up\",\"chip\":\"%s\",\"adapter\":\"%s\",\"role\":%u,\"link_id\":\"%04x\",\"channel\":%u,\"width\":%d,"
              "\"mcs\":%u,\"node\":\"%02x:%02x:%02x:%02x:%02x:%02x\",\"ack\":%s,\"txpwr_qdb\":%d,\"pps\":%s,"
              "\"len\":%zu,\"retry\":%u,\"lifetime_us\":%u,\"ack_timeout_us\":%u,\"tx_report\":%s,\"stbc\":%s,"
              "\"ldpc\":\"%s\",\"ldpc_tx\":%s,\"ldpc_rx\":%s,\"mcs_list\":[%s],\"len_hi\":%zu}\n",
              ad->chip_name(), format_adapter_spec(spec).c_str(), o.role, o.link_id, o.channel, o.narrow ? 10 : 20, o.mcs, own[0], own[1],
              own[2], own[3], own[4], own[5], o.ack ? "true" : "false", o.txpwr_qdb.value_or(0),
              o.sat ? "\"sat\"" : std::to_string(o.pps).c_str(), o.len, o.retry, o.lifetime_us,
              o.ack_timeout_us, o.tx_report ? "true" : "false", ad->stbc() ? "true" : "false",
              o.ldpc == Opts::Ldpc::Alt ? "alt" : o.ldpc == Opts::Ldpc::On ? "on" : "off",
              ad->ldpc_tx() ? "true" : "false", ad->ldpc_rx() ? "true" : "false", list.c_str(), o.len_hi);
  std::fflush(stdout);
  if (o.probe) {
    ad->stop();
    return 0;
  }

  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);

  LinkConfig lc;
  lc.link_id = o.link_id;
  lc.role = o.role;
  lc.epoch = draw_epoch();
  lc.mode = o.narrow ? NOW_MODE_10MHZ : 0;
  State st(lc);
  std::atomic<int> exit_code{0};

  // TX thread: receipts first, then DATA through Link::next(). The bench is
  // the application: it queues one video datagram per --pps tick, or keeps one
  // queued when saturating, and stamps the handover time into each frame.
  std::thread txt([&] {
    const uint64_t data_gap_us = o.pps ? 1000000 / o.pps : 0;
    uint64_t next_rcpt = now_us(), next_data = now_us();
    std::vector<uint8_t> payload(std::max(o.len, o.len_hi));  // a sweep cuts each frame to its length
    for (size_t i = kMinBenchPayload; i < payload.size(); i++) payload[i] = uint8_t(i);
    auto timed_send = [&](uint8_t mcs, const std::vector<uint8_t>& f, uint64_t* dur, bool ldpc = false) {
      devourer::TxMode m = ht(mcs);
      m.ldpc = ldpc;
      const uint64_t t0 = now_us();
      const bool ok = ad->send(m, f.data(), f.size());
      *dur = now_us() - t0;
      return ok;
    };
    Handover h;
    while (!g_stop) {
      uint64_t now = now_us();
      if (now >= next_rcpt) {
        next_rcpt += kReceiptIntervalUs;
        if (next_rcpt < now) next_rcpt = now + kReceiptIntervalUs;
        if (!o.mute) {
          std::vector<uint8_t> f;
          uint8_t mcs;
          {
            std::lock_guard<std::mutex> lk(st.mu);
            f = st.link.receipt_frame();
            mcs = st.link.floor_mcs();
          }
          uint64_t dur;
          const bool ok = timed_send(mcs, f, &dur);  // D16
          std::lock_guard<std::mutex> lk(st.mu);
          st.sec.receipts_sent++;
          st.sec.rcpt_fail += !ok;
          continue;
        }
      }
      Link::Next n;
      {
        std::lock_guard<std::mutex> lk(st.mu);
        const uint64_t ms = now / 1000;
        if (o.sat ? st.link.queues().video_empty() : (o.pps && now >= next_data)) {
          st.link.push(Stream::Video, payload, ms);
          if (o.pps) {
            next_data += data_gap_us;
            if (next_data + data_gap_us < now) next_data = now;  // a stall does not become a burst
          }
        }
        n = st.link.next(ms, &h);
      }
      if (n == Link::Next::Wrap) {
        logger->error("frame counter would wrap; exiting for a restart (WIRE §3)");
        exit_code = 5;
        g_stop = true;
        break;
      }
      if (n == Link::Next::Frame) {
        // Handover time and counter into the payload.
        const uint64_t t = now_us();
        std::memcpy(h.mpdu.data() + kHdrsLen, &t, 8);
        std::memcpy(h.mpdu.data() + kHdrsLen + 8, &h.counter, 4);
        // By the counter, so that the receiver knows what a frame it missed was.
        const bool ldpc = o.ldpc == Opts::Ldpc::Alt ? h.counter & 1 : o.ldpc == Opts::Ldpc::On;
        if (o.len_hi) h.mpdu.resize(kHdrsLen + o.len + (h.counter / 2) % (o.len_hi - o.len + 1));
        const bool walk = o.mcs_list.size() > 1 || (o.len_hi && !o.mcs_list.empty());
        const uint8_t mcs = walk ? o.mcs_list[(h.counter / 2) % o.mcs_list.size()]
                                 : h.stream == Stream::Video && !h.blind ? o.mcs : h.mcs;  // --mcs, not the mode's
        h.mpdu[kHdrsLen + 12] = ldpc;
        h.mpdu[kHdrsLen + 13] = mcs;
        uint64_t dur;
        const bool ok = timed_send(mcs, h.mpdu, &dur, ldpc);
        std::lock_guard<std::mutex> lk(st.mu);
        st.sec.data++;
        st.sec.blind += h.blind;
        if (!h.blind && ok) st.sec.coding[ldpc].sent++;
        st.tot_data++;
        st.sec.send_fail += !ok;
        st.sec.send_us.push_back(uint32_t(std::min<uint64_t>(dur, UINT32_MAX)));
        if (st.all_send_us.size() < kMaxSamples) st.all_send_us.push_back(uint32_t(std::min<uint64_t>(dur, UINT32_MAX)));
        continue;
      }
      // Nothing to send now: sleep to the next event, at most 1 ms.
      uint64_t until = next_rcpt;
      if (o.pps) until = std::min(until, next_data);
      const uint64_t wait = until > now ? std::min<uint64_t>(until - now, 1000) : 50;
      usleep(useconds_t(wait));
    }
  });

  // RX + stats on this thread.
  const uint64_t t_start = now_us();
  uint64_t next_sec = t_start + 1000000;
  uint32_t sec_n = 0;
  devourer::TxStats ts_prev = ad->tx_stats();
  uint64_t rate_prev[128] = {};
  auto c_prev = ad->counters();
  RxFrame fr;
  while (!g_stop) {
    if (ad->pop_rx(&fr, 20)) {
      std::lock_guard<std::mutex> lk(st.mu);
      const Link::Rx r = st.link.on_frame(fr.mpdu.data(), fr.mpdu.size(), fr.t_us / 1000);
      const Verdict& v = r.v;
      if (v.peer_restarted) {  // on its first frame of any kind, often a receipt
        std::memset(st.sec.walk, 0, sizeof st.sec.walk);
        std::memset(st.sec.walk_flagged, 0, sizeof st.sec.walk_flagged);
        st.sec.ctr_lo = st.sec.ctr_hi = 0;
        st.sec.anew = true;
      }
      if (v.heard()) {
        st.sec.heard++;
        st.sec.rssi_sum += fr.rssi_dbm;
        st.sec.rssi_n++;
        if (v.retry_bit) {
          st.sec.retry_any++;
          st.tot_retry_any++;
        }
      }
      if (v.kind == Verdict::Kind::Deliver || v.drop == Drop::Duplicate) {
        (v.retry_bit ? st.sec.rx_rate_retry : st.sec.rx_rate)[fr.rate]++;
        if (v.payload_len >= kMinBenchPayload) {
          Sec::Coding none;  // a blind frame: its sender does not count it either
          Sec::Coding& c = v.blind ? none : st.sec.coding[v.payload[12] & 1];
          (v.retry_bit ? c.retry : c.first)++;
          c.delivered += v.kind == Verdict::Kind::Deliver;
          c.flagged += fr.ldpc;
          if (!v.retry_bit) {
            st.sec.walk[v.payload[13] & 7][v.payload[12] & 1]++;
            st.sec.walk_flagged[v.payload[12] & 1] += fr.ldpc;
          }
          uint32_t ctr;
          std::memcpy(&ctr, v.payload + 8, 4);
          if (!st.sec.ctr_hi) st.sec.ctr_lo = ctr;
          st.sec.ctr_hi = std::max(st.sec.ctr_hi, ctr);
        }
      }
      if (v.kind == Verdict::Kind::Deliver) {
        st.sec.rx_delivered++;
        st.tot_rx_delivered++;
        st.sec.rx_bytes += v.payload_len;
        if (v.payload_len >= kMinBenchPayload) st.lens[v.payload_len][v.payload[12] & 1]++;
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
        const Judgement& j = r.j;
        st.sec.rejected += j.rejected;
        if (j.judged) {
          st.sec.judged++;
          st.sec.delivered += j.delivered;
          st.sec.lost += j.lost;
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
    const uint64_t now = now_us();
    if (ad->watchdog()) {
      exit_code = 2;
      g_stop = true;
    }
    if (now >= t_start + uint64_t(o.duration_s) * 1000000) g_stop = true;
    if (now < next_sec) continue;  // a partial last second is not printed; the summary covers it
    next_sec += 1000000;
    sec_n++;

    Sec s;
    bool up, hears;
    {
      std::lock_guard<std::mutex> lk(st.mu);
      s = std::move(st.sec);
      for (int l = 0; l < 2; l++) st.tot_coding[l].add(s.coding[l]);
      st.sec = Sec{};
      Sender& tx = st.link.sender();
      up = tx.link_up(now / 1000);
      hears = tx.peer_hears();
    }
    const Pct sp = pct(s.send_us), lp = pct(s.lat_us);
    const devourer::TxStats ts = ad->tx_stats();
    const auto c = ad->counters();
    auto hist = [](const std::map<uint16_t, uint64_t>& m) {
      std::string out;
      for (const auto& [r, n] : m) out += (out.empty() ? "" : ",") + std::string("\"") + std::to_string(r) + "\":" + std::to_string(n);
      return out;
    };
    const std::string rxr = hist(s.rx_rate), rxrr = hist(s.rx_rate_retry);
    std::string walk[2];
    for (int l = 0; l < 2; l++)
      for (int m = 0; m < 8; m++) walk[l] += (m ? "," : "") + std::to_string(s.walk[m][l]);
    const std::string coding = coding_json(s.coding);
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
        "\"tx\":{\"data\":%" PRIu64 ",\"blind\":%" PRIu64 ",\"send_fail\":%" PRIu64 ",\"rcpt_sent\":%" PRIu64 ",\"rcpt_fail\":%" PRIu64 ",\"send_us_p50\":%" PRIu64
        ",\"send_us_p99\":%" PRIu64 ",\"send_us_max\":%" PRIu64 ","
        "\"link_up\":%s,\"peer_hears\":%s,\"judged\":%" PRIu64 ",\"rejected\":%" PRIu64
        ",\"delivered\":%" PRIu64 ",\"lost\":%" PRIu64 ",\"retried\":%" PRIu64
        ",\"goodput_kbps\":%" PRIu64 ",\"dev_submitted\":%" PRIu64 ",\"dev_failed\":%" PRIu64 ",\"dev_inflight\":%u,"
        "\"mcs\":%u},"
        "\"rx\":{\"heard\":%" PRIu64 ",\"delivered\":%" PRIu64 ",\"goodput_kbps\":%" PRIu64 ",\"dup\":%" PRIu64
        ",\"retry_any\":%" PRIu64 ",\"retry_first\":%" PRIu64 ",\"receipts\":%" PRIu64
        ",\"rssi\":%.1f,\"lat_us_p50\":%" PRIu64 ",\"lat_us_p99\":%" PRIu64 ",\"lat_us_max\":%" PRIu64
        ",\"q_drop\":%" PRIu64 ",\"crc\":%" PRIu64 ",\"fcs_host\":%" PRIu64 ",\"unverified\":%" PRIu64
        ",\"foreign\":%" PRIu64 ",\"stbc\":%" PRIu64
        ",\"rates\":{%s},\"rates_retry\":{%s}},"
        "\"coding\":{%s},\"walk\":{\"ctr\":[%u,%u],\"anew\":%s,\"flagged\":[%" PRIu64 ",%" PRIu64 "],\"bcc\":[%s],\"ldpc\":[%s]},"
        "\"txr\":{\"n\":%" PRIu64 ",\"airings_mean\":%.3f,\"retry_drops\":%" PRIu64 ",\"rates\":{%s}}}\n",
        sec_n, o.role, s.data, s.blind, s.send_fail, s.receipts_sent, s.rcpt_fail, sp.p50, sp.p99, sp.max,
        up ? "true" : "false", hears ? "true" : "false", s.judged, s.rejected, s.delivered,
        s.lost, s.retried, s.delivered * o.len * 8 / 1000, ts.submitted - ts_prev.submitted,
        ts.failed - ts_prev.failed, ts.inflight, o.mcs, s.heard, s.rx_delivered, s.rx_bytes * 8 / 1000, s.dup, s.retry_any,
        s.retry_first, s.receipts, s.rssi_n ? double(s.rssi_sum) / double(s.rssi_n) : 0.0, lp.p50, lp.p99, lp.max,
        c.rx_dropped_q - c_prev.rx_dropped_q, c.rx_crc - c_prev.rx_crc,
        c.rx_fcs_host - c_prev.rx_fcs_host, c.rx_unverified - c_prev.rx_unverified, c.rx_foreign - c_prev.rx_foreign,
        c.rx_stbc - c_prev.rx_stbc, rxr.c_str(), rxrr.c_str(), coding.c_str(), s.ctr_lo, s.ctr_hi, s.anew ? "true" : "false", s.walk_flagged[0], s.walk_flagged[1], walk[0].c_str(), walk[1].c_str(),
        c.txr_n - c_prev.txr_n,
        c.txr_n > c_prev.txr_n ? double(c.txr_airings - c_prev.txr_airings) / double(c.txr_n - c_prev.txr_n) : 0.0,
        c.txr_retry_drops - c_prev.txr_retry_drops, rates.c_str());
    std::fflush(stdout);
    ts_prev = ts;
    c_prev = c;
  }

  {
    ShutdownWatchdog wd(logger, 3000);
    txt.join();
    ad->stop();
  }
  std::lock_guard<std::mutex> lk(st.mu);
  const Pct sp = pct(st.all_send_us), lp = pct(st.all_lat_us);
  const Adapter::Counters tc = ad->counters();
  for (int l = 0; l < 2; l++) st.tot_coding[l].add(st.sec.coding[l]);  // the last, partial second
  std::printf("{\"ev\":\"summary\",\"role\":%u,\"secs\":%u,\"data\":%" PRIu64 ",\"delivered\":%" PRIu64
              ",\"lost\":%" PRIu64 ",\"retried\":%" PRIu64 ",\"rx_delivered\":%" PRIu64 ",\"retry_any\":%" PRIu64
              ",\"retry_first\":%" PRIu64 ",\"send_us_p50\":%" PRIu64 ",\"send_us_p99\":%" PRIu64
              ",\"send_us_max\":%" PRIu64 ",\"lat_us_p50\":%" PRIu64 ",\"lat_us_p99\":%" PRIu64
              ",\"lat_us_max\":%" PRIu64 ",\"txr_n\":%" PRIu64 ",\"txr_airings_mean\":%.3f,\"txr_retries_max\":%" PRIu64
              ",\"txr_retry_drops\":%" PRIu64 ",\"coding\":{%s}}\n",
              o.role, sec_n, st.tot_data, st.tot_delivered, st.tot_lost, st.tot_retried, st.tot_rx_delivered,
              st.tot_retry_any, st.tot_retry_first, sp.p50, sp.p99, sp.max, lp.p50, lp.p99, lp.max, tc.txr_n,
              tc.txr_n ? double(tc.txr_airings) / double(tc.txr_n) : 0.0, txr.retries_max.load(), tc.txr_retry_drops,
              coding_json(st.tot_coding).c_str());
  if (st.lens.size() > 1) {  // a sweep (--len A-B at the sender): [length, BCC, LDPC]
    std::printf("{\"ev\":\"lens\",\"lens\":[");
    const char* sep = "";
    for (const auto& [n, c] : st.lens) std::printf("%s[%zu,%u,%u]", sep, n, c[0], c[1]), sep = ",";
    std::printf("]}\n");
  }
  return exit_code;
}
