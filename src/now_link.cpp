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
// Not here yet: the capacity statement (§6, WIRE §9).
#include <poll.h>
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cinttypes>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "now/pacer.h"
#include "now/queue.h"
#include "now/radio.h"
#include "now/rate.h"
#include "now/receiver.h"
#include "now/sender.h"
#include "now/sockets.h"
#include "now/wire.h"

using namespace now;

namespace {

constexpr uint64_t kReceiptIntervalUs = 25000;  // WIRE §7
constexpr uint64_t kSendStuckUs = 2000000;       // ARCHITECTURE §5.5
constexpr int kQlenWant = 256;                   // §7: waybeam_venc's own figure

struct Opts {
  std::string adapter;
  uint8_t role = 0;
  uint16_t link_id = 0x5742;
  uint8_t channel = 36;
  uint8_t home = 4;
  std::optional<int> txpwr_qdb;
  std::string video_in, control_in, video_out, control_out;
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
  std::condition_variable cv;  // the reader wakes the sender
  Receiver rx;
  Sender tx;
  RateLoop loop;
  TxQueues q;
  // Cumulative counters, printed as they stand once a second.
  uint64_t sent[2] = {}, trials = 0, send_fail = 0, rate_changes = 0;
  uint64_t judged_delivered = 0, judged_lost = 0, judged_retried = 0;
  uint64_t rx_delivered[2] = {}, rx_dup = 0, heard = 0;
  uint64_t in_bad = 0;         // empty or oversize datagrams (WIRE §4), not sent
  uint64_t in_held[2] = {};    // times a stream's queue filled and its socket was held
  int64_t rssi_sum = 0;
  uint64_t rssi_n = 0;
  State(uint16_t id, uint8_t role, uint32_t epoch, uint8_t home) : rx(id, role), tx(epoch), loop(home) {}
  void rate_changed() {  // caller holds mu
    tx.on_rate_change();
    rate_changes++;
  }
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

  const Mac own = node_addr(o.link_id, o.role), peer = node_addr(o.link_id, o.role ? 0 : 1);
  const Mac group = group_addr(o.link_id), link = link_addr(o.link_id);
  RadioCfg cfg;
  cfg.channel = o.channel;
  cfg.link_id = o.link_id;
  cfg.ack_addr = own;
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
  State st(o.link_id, o.role, epoch, o.home);
  std::atomic<uint64_t> send_started_us{0};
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
          const bool h = st.q.full(Stream(i), ms);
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
          st.q.push(s, std::vector<uint8_t>(buf.begin(), buf.begin() + len), ms);  // not full: checked
          st.cv.notify_one();
          if (st.q.full(s, ms)) break;  // hold: leave the rest in the socket
        }
      }
    }
  });

  // Sender: receipts on their timer, then control, then video.
  std::thread sender([&] {
    Pacer pacer;
    uint32_t rcpt_seq = 0;
    uint64_t next_rcpt = now_us();
    auto send = [&](uint8_t mcs, const std::vector<uint8_t>& f) {
      send_started_us = now_us();
      const bool ok = ad->send(ht(mcs), f.data(), f.size());
      send_started_us = 0;
      pacer.sent(now_us(), airtime_us(f.size() + kFcsLen, mcs));
      return ok;
    };
    while (!g_stop) {
      const uint64_t now = now_us();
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
        send(RateLoop::kFloor, build_mpdu(group, own, link, h, b, sizeof b));  // D16
        next_rcpt += kReceiptIntervalUs;
        if (next_rcpt < now) next_rcpt = now + kReceiptIntervalUs;
        continue;
      }
      std::optional<Datagram> d;
      uint32_t c = 0;
      uint8_t mcs = RateLoop::kFloor;
      bool trial = false;
      {
        std::unique_lock<std::mutex> lk(st.mu);
        const uint64_t ms = now / 1000;
        const bool up = st.tx.link_up(ms);
        if (!up) st.q.flush_video();  // §5.5: back up with fresh video
        if (st.loop.tick(up, ms)) st.rate_changed();
        if (pacer.ready(now) && st.tx.data_allowed(ms)) d = st.q.pop(ms);
        if (d) {
          c = st.tx.take_counter();
          if (d->stream == Stream::Video && c) {
            mcs = st.loop.rate();
            trial = st.loop.on_video(c, ms);
          }
        } else {
          // Sleep to the next receipt, the pacer, or a push; at most 1 ms
          // so the gates and timers are re-checked.
          uint64_t until = std::min(next_rcpt, now + 1000);
          if (!st.q.empty() && !pacer.ready(now)) until = std::min(until, std::max(pacer.next_us(), now + 50));
          st.cv.wait_for(lk, std::chrono::microseconds(until > now ? until - now : 50));
          continue;
        }
      }
      if (!c) {
        logger->error("frame counter would wrap; exiting for a restart (WIRE §3)");
        exit_code = 5;
        g_stop = true;
        break;
      }
      LinkHeader h;
      h.type = kTypeData;
      h.flags = d->stream == Stream::Video ? kFlagVideo : 0;
      h.epoch = epoch;
      h.counter = c;
      const bool ok = send(mcs, build_mpdu(peer, own, link, h, d->data.data(), d->data.size()));
      bool trial_ok = true;
      if (trial) {  // WIRE §4: right after the frame it copies, group-addressed, aired once
        h.flags |= kFlagTrial;
        trial_ok = send(uint8_t(mcs + 1), build_mpdu(group, own, link, h, d->data.data(), d->data.size()));
      }
      std::lock_guard<std::mutex> lk(st.mu);
      st.sent[size_t(d->stream)]++;
      if (trial) st.trials++;
      st.send_fail += !ok + !trial_ok;
    }
  });

  // Main: receive, deliver, print.
  uint64_t next_sec = now_us() + 1000000;
  uint32_t sec_n = 0;
  RxFrame fr;
  while (!g_stop) {
    if (ad->pop_rx(&fr, 20)) {
      Verdict v;
      {
        std::lock_guard<std::mutex> lk(st.mu);
        v = st.rx.on_frame(fr.mpdu.data(), fr.mpdu.size());
        if (v.drop != Drop::Foreign && v.drop != Drop::BadMagic && v.drop != Drop::Malformed) {
          st.heard++;
          st.rssi_sum += fr.rssi_dbm;
          st.rssi_n++;
        }
        if (v.peer_restarted) {
          st.tx.on_peer_restart();
          st.loop.on_peer_restart();
        }
        if (v.kind == Verdict::Kind::Receipt) {
          const uint64_t ms = fr.t_us / 1000;
          const Judgement j = st.tx.on_receipt(v.receipt, ms);
          if (st.loop.on_receipt(v.receipt, v.receipt_seq, j, epoch, ms)) st.rate_changed();
          st.cv.notify_one();  // it may have cleared the in-flight gate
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
    const uint64_t ss = send_started_us.load();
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
    if (now < next_sec) continue;
    next_sec += 1000000;
    sec_n++;
    // Formatted under the lock, written after it: a stalled stdout must not
    // stall the reader and sender with it.
    char line[2048];
    {
    std::lock_guard<std::mutex> lk(st.mu);
    const QueueStats& qs = st.q.stats();
    const uint32_t queue_ms = st.q.video_age_ms(now / 1000);
    const bool up = st.tx.link_up(now / 1000);
    std::snprintf(line, sizeof line,
        "{\"ev\":\"sec\",\"t\":%u,\"link_up\":%s,\"mcs\":%u,\"in_flight\":%u,\"queue_ms\":%u,"
        "\"in\":{\"video\":%" PRIu64 ",\"control\":%" PRIu64 ",\"bad\":%" PRIu64 ",\"expired_video\":%" PRIu64
        ",\"expired_control\":%" PRIu64 ",\"held_video\":%" PRIu64 ",\"held_control\":%" PRIu64 "},"
        "\"tx\":{\"video\":%" PRIu64 ",\"control\":%" PRIu64 ",\"trials\":%" PRIu64 ",\"send_fail\":%" PRIu64
        ",\"delivered\":%" PRIu64 ",\"lost\":%" PRIu64 ",\"retried\":%" PRIu64 ",\"rate_changes\":%" PRIu64
        ",\"troubles\":%" PRIu64 ",\"write_offs\":%" PRIu64 "},"
        "\"rx\":{\"video\":%" PRIu64 ",\"control\":%" PRIu64 ",\"dup\":%" PRIu64 ",\"heard\":%" PRIu64
        ",\"rssi\":%.1f},"
        "\"out\":{\"video\":%" PRIu64 ",\"control\":%" PRIu64 ",\"absent\":%" PRIu64 ",\"full\":%" PRIu64
        ",\"errors\":%" PRIu64 "}}\n",
        sec_n, up ? "true" : "false", st.loop.rate(), st.tx.in_flight(), queue_ms, qs.queued[1], qs.queued[0],
        st.in_bad, qs.expired[1], qs.expired[0], st.in_held[1], st.in_held[0], st.sent[1], st.sent[0], st.trials,
        st.send_fail, st.judged_delivered, st.judged_lost, st.judged_retried, st.rate_changes, st.loop.troubles(),
        st.tx.write_offs(), st.rx_delivered[1], st.rx_delivered[0], st.rx_dup, st.heard,
        st.rssi_n ? double(st.rssi_sum) / double(st.rssi_n) : 0.0, out[1].sent, out[0].sent,
        out[0].absent + out[1].absent, out[0].full + out[1].full, out[0].errors + out[1].errors);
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
