// SPDX-License-Identifier: GPL-2.0-or-later
// now_link: the link (docs/ARCHITECTURE.md §4–§7). Both ends run the same
// program with opposite roles. Applications talk to it through Unix datagram
// sockets, one per stream and direction (D12, D13): a datagram in is one DATA
// frame on the air, a DATA frame delivered is one datagram out.
//
// Threads (§5.6):
// - reader: drains the input sockets into the bounded stream queues; it never
//   waits on the link (D5);
// - sender: receipts every 25 ms, then control, then video, through the
//   in-flight bound, the pacer and the rate loop;
// - main: the radio's receive queue, the receiver rules, delivery to the
//   output sockets without blocking, the once-a-second NDJSON line on stdout.
//
// The capacity statement (§6, WIRE §9) goes every 100 ms to each
// --statement-out socket, from the main thread, never waiting.
#include <poll.h>
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <chrono>
#include <cinttypes>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "now/link.h"
#include "now/pacer.h"
#include "now/radio.h"
#include "now/sockets.h"

using namespace now;

namespace {

constexpr uint64_t kReceiptIntervalUs = Link::kReceiptIntervalMs * 1000;
constexpr int kQlenWant = 256;                   // §7: waybeam_venc's own figure
constexpr uint64_t kStatementIntervalUs = 100000;  // WIRE §9

struct Opts {
  std::string adapter;
  uint8_t role = 0;
  uint16_t link_id = 0x5742;
  uint8_t channel = 36;
  uint8_t home = 4;
  std::optional<int> txpwr_qdb;
  std::string video_in, control_in, video_out, control_out;
  std::vector<std::string> statement_out;
  bool verbose = false;
};

void usage() {
  std::fprintf(stderr,
               "usage: now_link --adapter VID:PID[@BUS-PORT] --role 0|1 [options]\n"
               "  --link-id HEX        16-bit link id (default 5742)\n"
               "  --channel N          5 GHz channel, 20 MHz (default 36)\n"
               "  --home 2..5          home rate, the one tuning knob (default 4)\n"
               "  --txpwr-qdb N        TX power offset, quarter dB, relative to the chip default\n"
               "  --video-in PATH      bind: datagrams to send on the video stream\n"
               "  --control-in PATH    bind: datagrams to send on the control stream\n"
               "  --video-out PATH     send received video datagrams to this socket\n"
               "  --control-out PATH   send received control datagrams to this socket\n"
               "  (a PATH may be @name: an abstract socket; waybeam_venc unix://name sends to @name;\n"
               "   an output is an absolute path, @name, or udp://A.B.C.D:PORT, e.g. waybeam-hub's RTP input)\n"
               "  --statement-out PATH send the capacity statement here every 100 ms (repeatable)\n"
               "  -v                   devourer log at info\n");
}

bool parse(int argc, char** argv, Opts* o) {
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    auto val = [&]() -> const char* { return i + 1 < argc ? argv[++i] : nullptr; };
    const char* v = nullptr;
    if (a == "--adapter" && (v = val())) o->adapter = v;
    else if (a == "--role" && (v = val())) o->role = uint8_t(std::atoi(v));
    else if (a == "--link-id" && (v = val())) o->link_id = uint16_t(std::strtoul(v, nullptr, 16));
    else if (a == "--channel" && (v = val())) o->channel = uint8_t(std::atoi(v));
    else if (a == "--home" && (v = val())) o->home = uint8_t(std::atoi(v));
    else if (a == "--txpwr-qdb" && (v = val())) o->txpwr_qdb = std::atoi(v);
    else if (a == "--video-in" && (v = val())) o->video_in = v;
    else if (a == "--control-in" && (v = val())) o->control_in = v;
    else if (a == "--video-out" && (v = val())) o->video_out = v;
    else if (a == "--control-out" && (v = val())) o->control_out = v;
    else if (a == "--statement-out" && (v = val())) o->statement_out.push_back(v);
    else if (a == "-v") o->verbose = true;
    else return false;
  }
  if (o->adapter.empty() || o->role > 1) return false;
  if (o->home < RateLoop::kFloor || o->home > RateLoop::kTop) return false;  // D15
  if (o->channel < 36) return false;  // 5 GHz only (§3)
  return true;
}

// Everything the three threads share, under one mutex.
struct State {
  std::mutex mu;
  std::condition_variable cv;  // the reader and a receipt wake the sender
  Link link;
  // Cumulative counters, printed as they stand once a second.
  uint64_t sent[2] = {}, trials = 0, send_fail = 0;
  uint64_t judged_delivered = 0, judged_lost = 0, judged_retried = 0;
  uint64_t rx_delivered[2] = {}, rx_dup = 0, heard = 0;
  uint64_t in_bad = 0;         // empty or oversize datagrams (WIRE §4), not sent
  uint64_t in_held[2] = {};    // times a stream's queue filled and its socket was held
  int64_t rssi_sum = 0;
  uint64_t rssi_n = 0;
  // Receipts, the in-flight bound's only release (WIRE §8): own sends that
  // failed; the peer's lost (sequence gaps) and late (over 1.5 intervals
  // after the one before); times handover stopped at the bound with video
  // queued. Peaks are per second, reset at each print.
  uint64_t rcpt_send_fail = 0, rcpt_heard = 0, rcpt_lost = 0, rcpt_late = 0, bound_stalls = 0;
  uint32_t last_rcpt_seq = 0;
  uint64_t last_rcpt_us = 0;
  uint32_t sec_in_flight_max = 0;
  uint64_t sec_rcpt_gap_max_us = 0, sec_rcpt_tx_gap_max_us = 0;
  explicit State(const LinkConfig& c) : link(c) {}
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

  // Sockets before the radio: a bad path fails fast without claiming USB.
  DgramIn in[2];  // by Stream; each unlinks its own socket file on any exit
  const std::string* in_path[2] = {&o.control_in, &o.video_in};
  for (int i = 0; i < 2; i++) {
    std::string err;
    if (!in_path[i]->empty() && !in[i].bind(*in_path[i], &err)) {
      std::fprintf(stderr, "%s\n", err.c_str());
      return 64;
    }
  }
  const int qlen = unix_max_dgram_qlen();
  if (qlen >= 0 && qlen < kQlenWant)
    logger->warn("net.unix.max_dgram_qlen is {} (< {}): a sender to this link's sockets waits when its queue is full",
                 qlen, kQlenWant);
  DgramOut out[2] = {DgramOut(o.control_out), DgramOut(o.video_out)};
  std::deque<DgramOut> stmt_out;  // DgramOut does not move; a deque never moves its elements
  for (const auto& p : o.statement_out) stmt_out.emplace_back(p);
  bool bad = false;
  auto check = [&bad](const DgramOut& d, const std::string& name) {
    if (d.ok()) return;
    std::fprintf(stderr, "bad output %s\n", name.c_str());
    bad = true;
  };
  check(out[0], o.control_out);
  check(out[1], o.video_out);
  for (size_t i = 0; i < stmt_out.size(); i++) check(stmt_out[i], o.statement_out[i]);
  if (bad) return 64;

  RadioCfg cfg;
  cfg.channel = o.channel;
  cfg.link_id = o.link_id;
  cfg.ack_addr = node_addr(o.link_id, o.role);
  cfg.txpwr_offset_qdb = o.txpwr_qdb;
  cfg.log_level = o.verbose ? Logger::Level::Info : Logger::Level::Warn;
  std::string err;
  auto ad = Adapter::open(spec, cfg, logger, &err);
  if (!ad) {
    std::fprintf(stderr, "open: %s\n", err.c_str());
    return 2;
  }
  if (!ad->bring_up(&err)) {
    std::fprintf(stderr, "bring_up: %s\n", err.c_str());
    return 2;
  }
  const uint32_t epoch = draw_epoch();
  std::printf("{\"ev\":\"up\",\"chip\":\"%s\",\"adapter\":\"%s\",\"role\":%u,\"link_id\":\"%04x\",\"channel\":%u,"
              "\"home\":%u,\"txpwr_qdb\":%d,\"qlen\":%d}\n",
              ad->chip_name(), format_adapter_spec(spec).c_str(), o.role, o.link_id, o.channel, o.home,
              o.txpwr_qdb.value_or(0), qlen);
  std::fflush(stdout);

  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);
  LinkConfig lc;
  lc.link_id = o.link_id;
  lc.role = o.role;
  lc.epoch = epoch;
  lc.home = o.home;
  State st(lc);
  std::atomic<int> exit_code{0};

  // Reader: input sockets -> stream queues. A full stream is held: its
  // socket is not read until the sender makes room, so the application's
  // send waits in the kernel (backpressure inside the link; the encoder's
  // feedback is the capacity statement, D5). The other stream is not held.
  std::thread reader;
  if (in[0].fd() >= 0 || in[1].fd() >= 0) reader = std::thread([&] {
    std::vector<uint8_t> buf(kMaxPayload + 1);
    bool was_held[2] = {};
    while (!g_stop) {
      pollfd p[2];
      Stream which[2] = {};
      int n = 0;
      bool held = false;
      {
        std::lock_guard<std::mutex> lk(st.mu);
        const uint64_t ms = now_us() / 1000;
        for (int i = 0; i < 2; i++) {
          if (in[i].fd() < 0) continue;
          const bool h = st.link.full(Stream(i), ms);
          if (h && !was_held[i]) st.in_held[i]++;
          was_held[i] = h;
          held |= h;
          if (!h) {
            p[n] = {in[i].fd(), POLLIN, 0};
            which[n++] = Stream(i);
          }
        }
      }
      // A held stream is re-checked every millisecond: the sender frees room.
      if (n == 0) {
        usleep(1000);
        continue;
      }
      if (poll(p, nfds_t(n), held ? 1 : 100) <= 0) continue;
      for (int i = 0; i < n; i++) {
        if (!(p[i].revents & POLLIN)) continue;
        const Stream s = which[i];
        long len;
        while ((len = in[size_t(s)].recv(buf.data(), buf.size())) >= 0) {
          std::lock_guard<std::mutex> lk(st.mu);
          if (len == 0 || size_t(len) > kMaxPayload) {  // WIRE §4: 1..1420 bytes
            st.in_bad++;
            continue;
          }
          const uint64_t ms = now_us() / 1000;
          st.link.push(s, std::vector<uint8_t>(buf.begin(), buf.begin() + len), ms);  // not full: checked
          st.cv.notify_one();
          if (st.link.full(s, ms)) break;  // hold: leave the rest in the socket
        }
      }
    }
  });

  // Sender: receipts on their timer, then whatever Link::next() hands over.
  std::thread sender([&] {
    Pacer pacer;
    uint64_t next_rcpt = now_us();
    auto send = [&](uint8_t mcs, const std::vector<uint8_t>& f) {
      const bool ok = ad->send(ht(mcs), f.data(), f.size());
      pacer.sent(now_us(), airtime_us(f.size() + kFcsLen, mcs));
      return ok;
    };
    Handover h;
    uint64_t last_rcpt_tx = 0;
    bool at_bound = false;
    while (!g_stop) {
      const uint64_t now = now_us();
      if (now >= next_rcpt) {
        std::vector<uint8_t> f;
        {
          std::lock_guard<std::mutex> lk(st.mu);
          f = st.link.receipt_frame();
        }
        const bool ok = send(RateLoop::kFloor, f);  // D16
        {
          std::lock_guard<std::mutex> lk(st.mu);
          st.rcpt_send_fail += !ok;
          if (last_rcpt_tx) st.sec_rcpt_tx_gap_max_us = std::max(st.sec_rcpt_tx_gap_max_us, now - last_rcpt_tx);
        }
        last_rcpt_tx = now;
        next_rcpt += kReceiptIntervalUs;
        if (next_rcpt < now) next_rcpt = now + kReceiptIntervalUs;
        continue;
      }
      Link::Next n;
      {
        std::unique_lock<std::mutex> lk(st.mu);
        n = st.link.next(now / 1000, pacer.ready(now), &h);
        const bool stalled = n == Link::Next::None && st.link.sender().gated() && !st.link.queues().empty();
        st.bound_stalls += stalled && !at_bound;
        at_bound = stalled;
        if (n == Link::Next::None) {
          // Sleep to the next receipt, the pacer, or a wake; at most 1 ms so
          // the gates and timers are re-checked.
          uint64_t until = std::min(next_rcpt, now + 1000);
          if (!st.link.queues().empty() && !pacer.ready(now))
            until = std::min(until, std::max(pacer.next_us(), now + 50));
          st.cv.wait_for(lk, std::chrono::microseconds(until > now ? until - now : 50));
          continue;
        }
      }
      if (n == Link::Next::Wrap) {
        logger->error("frame counter would wrap; exiting for a restart (WIRE §3)");
        exit_code = 5;
        g_stop = true;
        break;
      }
      const bool ok = send(h.mcs, h.mpdu);
      const bool trial_ok = h.trial_mpdu.empty() || send(uint8_t(h.mcs + 1), h.trial_mpdu);
      std::lock_guard<std::mutex> lk(st.mu);
      st.sent[size_t(h.stream)]++;
      st.trials += !h.trial_mpdu.empty();
      st.send_fail += !ok + !trial_ok;
      st.sec_in_flight_max = std::max(st.sec_in_flight_max, st.link.sender().in_flight());
    }
  });

  // Main: receive, deliver, state capacity, print.
  uint64_t next_sec = now_us() + 1000000, next_stmt = now_us() + kStatementIntervalUs;
  Statement stmt;
  uint32_t sec_n = 0;
  RxFrame fr;
  while (!g_stop) {
    if (ad->pop_rx(&fr, 20)) {
      Verdict v;
      {
        std::lock_guard<std::mutex> lk(st.mu);
        const Link::Rx r = st.link.on_frame(fr.mpdu.data(), fr.mpdu.size(), fr.t_us / 1000);
        v = r.v;
        const Judgement& j = r.j;
        if (v.heard()) {
          st.heard++;
          st.rssi_sum += fr.rssi_dbm;
          st.rssi_n++;
        }
        if (v.kind == Verdict::Kind::Receipt) {
          st.cv.notify_one();  // it may have cleared the in-flight gate
          if (st.rcpt_heard && v.receipt_seq > st.last_rcpt_seq) {  // not across a peer restart
            st.rcpt_lost += v.receipt_seq - st.last_rcpt_seq - 1;
            const uint64_t gap = fr.t_us - st.last_rcpt_us;
            st.rcpt_late += gap > kReceiptIntervalUs * 3 / 2;
            st.sec_rcpt_gap_max_us = std::max(st.sec_rcpt_gap_max_us, gap);
          }
          st.rcpt_heard++;
          st.last_rcpt_seq = v.receipt_seq;
          st.last_rcpt_us = fr.t_us;
          if (j.judged) {
            st.judged_delivered += j.delivered;
            st.judged_lost += j.lost;
            st.judged_retried += j.retried;
          }
        } else if (v.kind == Verdict::Kind::Deliver) {
          st.rx_delivered[v.video ? 1 : 0]++;
        } else if (v.drop == Drop::Duplicate) {
          st.rx_dup++;
        }
      }
      // Outside the lock, never blocking (§5.6); the payload lives in `fr`.
      if (v.kind == Verdict::Kind::Deliver) out[v.video ? 1 : 0].send(v.payload, v.payload_len);
    }
    const uint64_t now = now_us();
    if (ad->watchdog()) {
      exit_code = 2;
      g_stop = true;
    }
    if (now >= next_stmt) {
      next_stmt += kStatementIntervalUs;
      if (next_stmt < now) next_stmt = now + kStatementIntervalUs;
      {
        std::lock_guard<std::mutex> lk(st.mu);
        stmt = st.link.statement(now / 1000);
      }
      uint8_t b[kStatementLen];
      encode_statement(stmt, b);
      for (auto& so : stmt_out) so.send(b, sizeof b);  // absent or full: that one is missed
    }
    if (now < next_sec) continue;
    next_sec += 1000000;
    sec_n++;
    // Formatted under the lock, written after it: a stalled stdout must not
    // stall the reader and sender with it.
    char line[2048];
    uint64_t stmt_sent = 0, stmt_missed = 0;
    for (const auto& so : stmt_out) {
      stmt_sent += so.sent;
      stmt_missed += so.absent + so.full + so.errors;
    }
    {
    std::lock_guard<std::mutex> lk(st.mu);
    Link& l = st.link;
    const QueueStats& qs = l.queues().stats();
    const Statement s = l.statement(now / 1000);  // link_up, queue_ms, capacity: one reading
    std::snprintf(line, sizeof line,
        "{\"ev\":\"sec\",\"t\":%u,\"link_up\":%s,\"mcs\":%u,\"in_flight\":%u,\"in_flight_max\":%u,\"queue_ms\":%u,"
        "\"capacity_kbps\":%u,"
        "\"in\":{\"video\":%" PRIu64 ",\"control\":%" PRIu64 ",\"bad\":%" PRIu64 ",\"expired_video\":%" PRIu64
        ",\"expired_control\":%" PRIu64 ",\"held_video\":%" PRIu64 ",\"held_control\":%" PRIu64 "},"
        "\"tx\":{\"video\":%" PRIu64 ",\"control\":%" PRIu64 ",\"trials\":%" PRIu64 ",\"send_fail\":%" PRIu64
        ",\"delivered\":%" PRIu64 ",\"lost\":%" PRIu64 ",\"retried\":%" PRIu64 ",\"rate_changes\":%" PRIu64
        ",\"troubles\":%" PRIu64 ",\"write_offs\":%" PRIu64 "},"
        "\"rx\":{\"video\":%" PRIu64 ",\"control\":%" PRIu64 ",\"dup\":%" PRIu64 ",\"heard\":%" PRIu64
        ",\"rssi\":%.1f},"
        "\"rcpt\":{\"send_fail\":%" PRIu64 ",\"heard\":%" PRIu64 ",\"lost\":%" PRIu64 ",\"late\":%" PRIu64
        ",\"gap_max_ms\":%.1f,\"tx_gap_max_ms\":%.1f,\"bound_stalls\":%" PRIu64 "},"
        "\"out\":{\"video\":%" PRIu64 ",\"control\":%" PRIu64 ",\"absent\":%" PRIu64 ",\"full\":%" PRIu64
        ",\"errors\":%" PRIu64 ",\"statements\":%" PRIu64 ",\"statements_missed\":%" PRIu64 "}}\n",
        sec_n, s.link_up ? "true" : "false", l.video_mcs(), l.sender().in_flight(), st.sec_in_flight_max, s.queue_ms,
        s.capacity_kbps,
        qs.queued[1], qs.queued[0],
        st.in_bad, qs.expired[1], qs.expired[0], st.in_held[1], st.in_held[0], st.sent[1], st.sent[0], st.trials,
        st.send_fail, st.judged_delivered, st.judged_lost, st.judged_retried, l.rate_changes(), l.loop().troubles(),
        l.sender().write_offs(), st.rx_delivered[1], st.rx_delivered[0], st.rx_dup, st.heard,
        st.rssi_n ? double(st.rssi_sum) / double(st.rssi_n) : 0.0, st.rcpt_send_fail, st.rcpt_heard, st.rcpt_lost,
        st.rcpt_late, double(st.sec_rcpt_gap_max_us) / 1000.0, double(st.sec_rcpt_tx_gap_max_us) / 1000.0,
        st.bound_stalls, out[1].sent, out[0].sent,
        out[0].absent + out[1].absent, out[0].full + out[1].full, out[0].errors + out[1].errors, stmt_sent,
        stmt_missed);
    st.sec_in_flight_max = 0;
    st.sec_rcpt_gap_max_us = st.sec_rcpt_tx_gap_max_us = 0;
    }
    std::fputs(line, stdout);
    std::fflush(stdout);
  }

  {
    ShutdownWatchdog wd(logger, 3000);
    st.cv.notify_all();
    sender.join();
    if (reader.joinable()) reader.join();
    ad->stop();
  }
  return exit_code;
}
