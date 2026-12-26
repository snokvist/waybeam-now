// SPDX-License-Identifier: GPL-2.0-only
// H265Depay: the RFC 7798 packet kinds and the hub's damage rules
// (include/now/h265_depay.h). now-studio's test, moved with the code.
#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

#include "check.h"
#include "now/fec.h"
#include "now/h265_depay.h"

using namespace now;

namespace {

using Bytes = std::vector<uint8_t>;
using Nal = Bytes;  // without its start code

// RTP H.265 packets: a single NAL, or FUs above the MTU (RFC 7798).
struct Packetizer {
  uint16_t seq = 1000;
  uint32_t ts = 90000;
  uint8_t pt = 97;
  size_t mtu = 200;  // small, so the test clips fragment
  uint8_t ssrc = 1;
  Bytes header(bool marker) {
    Bytes h = {0x80, uint8_t((marker ? 0x80 : 0) | pt), uint8_t(seq >> 8), uint8_t(seq),
               uint8_t(ts >> 24), uint8_t(ts >> 16), uint8_t(ts >> 8), uint8_t(ts), 0, 0, 0, ssrc};
    seq++;
    return h;
  }
  std::vector<Bytes> au(const std::vector<Nal>& nals) {
    std::vector<Bytes> out;
    for (size_t k = 0; k < nals.size(); k++) {
      const Nal& n = nals[k];
      const bool last = k + 1 == nals.size();
      if (n.size() <= mtu) {
        Bytes p = header(last);
        p.insert(p.end(), n.begin(), n.end());
        out.push_back(p);
        continue;
      }
      const uint8_t type = now::nal_type(n.data());
      for (size_t off = 2; off < n.size();) {
        const size_t len = std::min(mtu - 3, n.size() - off);
        const bool s = off == 2, e = off + len == n.size();
        Bytes p = header(last && e);
        p.push_back(uint8_t((n[0] & 0x81) | (49 << 1)));
        p.push_back(n[1]);
        p.push_back(uint8_t((s ? 0x80 : 0) | (e ? 0x40 : 0) | type));
        p.insert(p.end(), n.begin() + off, n.begin() + off + len);
        out.push_back(p);
        off += len;
      }
    }
    ts += 3000;
    return out;
  }
};

Bytes annexb(const std::vector<Nal>& nals) {
  Bytes b;
  for (const Nal& n : nals) {
    b.insert(b.end(), {0, 0, 0, 1});
    b.insert(b.end(), n.begin(), n.end());
  }
  return b;
}

Nal nal(int type, size_t size, uint8_t fill) {
  Nal n(size, fill);
  n[0] = uint8_t(type << 1);
  n[1] = 1;
  return n;
}

struct Rig {
  std::vector<AccessUnit> out;
  H265Depay d{[this](AccessUnit&& a) { out.push_back(std::move(a)); }};
  void feed(const std::vector<Bytes>& ps) {
    for (const Bytes& p : ps) d.push(p.data(), p.size());
  }
};

}  // namespace

int main() {
  const std::vector<Nal> idr = {nal(32, 20, 1), nal(33, 40, 2), nal(34, 10, 3), nal(19, 900, 4)};
  const std::vector<Nal> p1 = {nal(1, 450, 5)};

  {  // single NALs and FUs round-trip; the IRAP is seen
    Rig r;
    Packetizer pk;
    r.feed(pk.au(idr));
    r.feed(pk.au(p1));
    CHECK(r.out.size() == 2);
    CHECK(r.out[0].data == annexb(idr));
    CHECK(r.out[0].irap && r.out[0].sps == idr[1] && !r.out[0].damaged);  // the SPS NAL itself
    CHECK(r.out[1].sps.empty() && r.d.stats().sps_aus == 1);
    CHECK(r.out[1].data == annexb(p1));
    CHECK(!r.out[1].irap && !r.out[1].damaged);
    CHECK(r.d.stats().gaps == 0 && r.d.stats().bad == 0);
  }
  {  // aggregation packet
    Rig r;
    Packetizer pk;
    Bytes p = pk.header(true);
    p.insert(p.end(), {uint8_t(48 << 1), 1});
    for (int i = 0; i < 3; i++) {
      p.insert(p.end(), {0, uint8_t(idr[i].size())});
      p.insert(p.end(), idr[i].begin(), idr[i].end());
    }
    r.feed({p});
    CHECK(r.out.size() == 1);
    CHECK(r.out[0].data == annexb({idr[0], idr[1], idr[2]}) && !r.out[0].damaged);
    p.push_back(0);  // cut inside the next unit's size: what followed is lost
    p[3]++;          // the next sequence number
    r.feed({p});
    CHECK(r.out.size() == 2 && r.out[1].damaged && r.d.stats().bad == 1);
  }
  {  // a loss at an AU boundary (the next AU's head) damages the next AU
    Rig r;
    Packetizer pk;
    auto a = pk.au(p1), b = pk.au(idr);
    b.erase(b.begin());  // its VPS
    r.feed(a);
    r.feed(b);
    CHECK(r.out.size() == 2 && !r.out[0].damaged && r.out[1].damaged);
  }
  {  // a lost middle fragment: the AU is emitted, damaged, without the broken NAL
    Rig r;
    Packetizer pk;
    auto ps = pk.au(idr);
    ps.erase(ps.begin() + 5);
    r.feed(ps);
    CHECK(r.out.size() == 1);
    CHECK(r.out[0].damaged);
    CHECK(r.out[0].data == annexb({idr[0], idr[1], idr[2]}));
    CHECK(r.d.stats().gaps == 1 && r.d.stats().damaged_aus == 1);
  }
  {  // a NAL in fragments cut off by a single NAL, no sequence gap: the AU is damaged, without the broken NAL
    Rig r;
    Packetizer pk;
    const Nal small = nal(1, 20, 6);
    auto ps = pk.au({nal(1, 450, 5), small});  // FU start, middle, end; then the single NAL
    CHECK(ps.size() == 4);
    ps[2].resize(12);  // the FU's end becomes a single NAL, its RTP header (and seq) kept
    ps[2].insert(ps[2].end(), small.begin(), small.end());
    r.feed(ps);
    CHECK(r.out.size() == 1);
    CHECK(r.out[0].damaged);
    CHECK(r.out[0].data == annexb({small, small}));
    CHECK(r.d.stats().gaps == 0);
  }
  {  // an FU start while another FU is unfinished, no sequence gap: damaged, only the new NAL kept
    Rig r;
    Packetizer pk;
    const Nal b = nal(1, 450, 7);
    auto ps = pk.au({nal(1, 450, 5), b});  // A: start, middle, end; B: start, middle, end
    CHECK(ps.size() == 6);
    ps[2].resize(12);  // A's end becomes B's start, its RTP header (and seq) kept
    ps[2].insert(ps[2].end(), ps[3].begin() + 12, ps[3].end());
    r.feed(ps);
    CHECK(r.out.size() == 1);
    CHECK(r.out[0].damaged);
    CHECK(r.out[0].data == annexb({b}));
    CHECK(r.d.stats().gaps == 0);
  }
  {  // a lost marker packet: the next timestamp closes the AU, damaged
    Rig r;
    Packetizer pk;
    auto a = pk.au({idr[0], p1[0]}), b = pk.au(p1);
    a.pop_back();
    r.feed(a);
    r.feed(b);
    CHECK(r.out.size() == 2);
    CHECK(r.out[0].damaged);
    // The lost packets may have been this AU's head as well: flagged too (conservative)
    CHECK(r.out[1].damaged);
    CHECK(r.out[1].data == annexb(p1));
    r.feed(pk.au(p1));
    CHECK(r.out.size() == 3 && !r.out[2].damaged);
  }
  {  // duplicates ignored; parity (PT 100) ignored and not a gap... it takes a seq
    Rig r;
    Packetizer pk;
    auto ps = pk.au(p1);
    std::vector<Bytes> twice;
    for (auto& p : ps) {
      twice.push_back(p);
      twice.push_back(p);
    }
    r.feed(twice);
    CHECK(r.out.size() == 1 && !r.out[0].damaged);
    CHECK(r.d.stats().dup == ps.size());
    Packetizer par;
    par.pt = 100;
    r.feed(par.au(p1));
    CHECK(r.out.size() == 1 && r.d.stats().parity > 0);
  }
  {  // a second stream on the socket (another payload type) is dropped, not mixed in as gaps
    Rig r;
    Packetizer pk, other;
    other.pt = 96;
    r.feed(pk.au(p1));
    r.feed(other.au(p1));
    r.feed(pk.au(p1));
    CHECK(r.out.size() == 2 && !r.out[1].damaged && r.d.stats().gaps == 0);
    CHECK(r.d.stats().foreign > 0);
  }
  {  // audio (PT 98, waybeam-now D3): to the audio sink, payload and seq intact; never
     // the video's lock, even first and even 64+ in a row; no video gap from it
    std::vector<std::pair<uint16_t, Bytes>> heard;
    std::vector<AccessUnit> out;
    H265Depay d([&](AccessUnit&& a) { out.push_back(std::move(a)); },
                [&](const uint8_t* pl, size_t n, uint16_t seq, uint32_t) { heard.push_back({seq, Bytes(pl, pl + n)}); });
    Packetizer pk, au;
    au.pt = 98;
    const Nal opus(130, 7);
    auto feed = [&](const std::vector<Bytes>& ps) {
      for (const Bytes& p : ps) d.push(p.data(), p.size());
    };
    feed(au.au({opus}));  // first on the socket
    feed(pk.au(p1));
    for (int i = 0; i < 100; i++) feed(au.au({opus}));  // a long run: video stalled, audio goes on
    feed(pk.au(p1));
    CHECK(out.size() == 2 && !out[1].damaged && d.stats().gaps == 0 && d.stats().foreign == 0);
    CHECK(heard.size() == 101 && d.stats().audio == 101 && heard[0].second == opus && heard[1].first == heard[0].first + 1);
    // a duplicate is dropped; two lost packets are counted; neither touches the video
    const auto again = au.au({opus});
    feed(again);
    feed(again);
    au.seq += 2;
    feed(au.au({opus}));
    CHECK(d.stats().audio == 103 && d.stats().audio_dup == 1 && d.stats().audio_lost == 2 && heard.size() == 103);
    au.seq -= 2;  // one of the two arrives late: not lost after all, and the sequence stays
    feed(au.au({opus}));
    au.seq += 1;
    feed(au.au({opus}));
    CHECK(d.stats().audio == 105 && d.stats().audio_lost == 1);
    CHECK(d.stats().gaps == 0 && d.stats().dup == 0);
  }
  {  // a wrong lock (a stray packet first) moves to the type that is all that arrives
    Rig r;
    Packetizer pk, stray;
    stray.pt = 96;
    r.feed(stray.au(p1));  // locks on 96
    for (int i = 0; i < 60; i++) r.feed(pk.au(p1));  // 97 only: 3 packets each, 180 in all; 64 move the lock
    CHECK(r.out.size() > 30);
    CHECK(!r.out.back().damaged);
    CHECK(r.d.stats().foreign >= H265Depay::kRelatchPackets);
  }
  {  // CSRCs, an extension and padding are skipped
    Rig r;
    Bytes p = {0x80 | 0x20 | 0x10 | 1, 0x80 | 97, 0, 1, 0, 0, 0, 9, 0, 0, 0, 1};
    p.insert(p.end(), {1, 2, 3, 4});              // one CSRC
    p.insert(p.end(), {0xbe, 0xde, 0, 1, 9, 9, 9, 9});  // extension, one word
    p.insert(p.end(), p1[0].begin(), p1[0].end());
    p.insert(p.end(), {0, 0, 3});  // padding, 3 bytes
    r.feed({p});
    CHECK(r.out.size() == 1 && r.out[0].data == annexb(p1));
  }
  {  // malformed packets: no crash, counted, nothing emitted
    Rig r;
    const Bytes junk[] = {{}, {0x80}, Bytes(12, 0x80), {0x40, 97, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 2, 1},
                          {0x8f, 97, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 2, 1},
                          {0x80, 0x80 | 97, 0, 2, 0, 0, 0, 1, 0, 0, 0, 1, 49 << 1, 1}};
    for (const Bytes& j : junk) r.d.push(j.data(), j.size());
    CHECK(r.out.empty());
    CHECK(r.d.stats().bad == 6);
  }
  {  // a FU whose start was lost is damage, never a NAL; an AU left empty is not emitted,
     // and the next one says so; the one after is clean
    Rig r;
    Packetizer pk;
    auto ps = pk.au(idr);
    r.feed(std::vector<Bytes>(ps.begin() + 4, ps.end()));
    CHECK(r.out.empty());
    CHECK(r.d.stats().bad == ps.size() - 4);
    r.feed(pk.au(p1));
    r.feed(pk.au(p1));
    CHECK(r.out.size() == 2 && r.out[0].damaged && !r.out[1].damaged);
  }
  {  // the same in mid-stream: a one-slice frame loses its first fragment
    Rig r;
    Packetizer pk;
    r.feed(pk.au(p1));
    auto ps = pk.au(p1);
    ps.erase(ps.begin());
    r.feed(ps);
    r.feed(pk.au(p1));
    r.feed(pk.au(p1));
    CHECK(r.out.size() == 3 && !r.out[0].damaged && r.out[1].damaged && !r.out[2].damaged);
    CHECK(r.d.stats().damaged_aus == 1);
  }
  {  // a packet a little behind the last one: left out, no more harm than one that never came
    auto run = [&](size_t gone, int later) {  // the packet `gone` comes `later` places late; 0 = never
      Rig r;
      Packetizer pk;
      std::vector<Bytes> v;
      for (int i = 0; i < 20; i++)
        for (const Bytes& p : pk.au(idr)) v.push_back(p);
      const Bytes p = v[gone];
      v.erase(v.begin() + long(gone));
      if (later) v.insert(v.begin() + long(gone) + later, p);
      r.feed(v);
      CHECK(r.d.stats().gaps == 1 && r.d.stats().late == (later ? 1 : 0));
      return std::move(r.out);
    };
    Packetizer pk;
    const size_t n = pk.au(idr).size();
    for (size_t gone : {n + 5, 2 * n - 1})  // a fragment in the middle; a frame's last packet
      for (int later : {1, 2, 5, 15, 17, 40}) {
        const std::vector<AccessUnit> a = run(gone, 0), b = run(gone, later);
        CHECK(a.size() == 20 && b.size() == a.size());
        for (size_t i = 0; i < std::min(a.size(), b.size()); i++)
          CHECK(a[i].data == b[i].data && a[i].damaged == b[i].damaged && a[i].rtp_ts == b[i].rtp_ts);
      }
  }
  {  // a sender that restarts with its old SSRC gets going: far off at once, just behind after those few packets
    for (int back : {1, 5, 16, 63, 64, 65, 5000, -5000}) {
      Rig r;
      Packetizer pk;
      pk.seq = 3;  // across the wrap
      for (int i = 0; i < 20; i++) r.feed(pk.au(p1));
      pk.seq = uint16_t(pk.seq - back);
      pk.ts = 5;
      const size_t before = r.out.size();
      for (int i = 0; i < 80; i++) r.feed(pk.au(p1));
      CHECK(r.out.size() >= before + (back > 0 && back <= 64 ? 80 - size_t(back) : 80) && !r.out.back().damaged);
      CHECK(r.d.stats().late < H265Depay::kReorderPackets);
    }
  }
  {  // ... with another SSRC, as venc does: nothing is left out, whatever its numbers, and the first is flagged
    for (int back : {-1, 0, 1, 2, 5, 17, 63, 64, 5000}) {
      Rig r;
      Packetizer pk;
      pk.seq = 3;
      r.feed(pk.au(idr));
      for (int i = 0; i < 20; i++) r.feed(pk.au(p1));
      pk.seq = uint16_t(pk.seq - back);
      pk.ts = 5;
      pk.ssrc = 2;
      const size_t before = r.out.size();
      r.feed(pk.au(idr));
      for (int i = 0; i < 10; i++) r.feed(pk.au(p1));
      CHECK(r.out.size() == before + 11 && r.out[before].damaged && r.out[before].irap && !r.out[before].sps.empty());
      CHECK(r.d.stats().late == 0 && r.d.stats().dup == 0 && r.d.stats().damaged_aus == 1);
    }
  }
  {  // now_link's filter with an ear in front, no parity: what the second
     // adapter brings late damages no frame.
    std::vector<AccessUnit> whole, got;
    H265Depay ref([&](AccessUnit&& a) { whole.push_back(std::move(a)); });
    H265Depay d([&](AccessUnit&& a) { got.push_back(std::move(a)); });
    FecFilter f([&](const uint8_t* p, size_t n) { d.push(p, n); });
    f.hold_l = true;
    Packetizer pk;
    pk.seq = 60000;
    std::vector<std::pair<uint64_t, Bytes>> air;  // by arrival, 700 us apart; every 50th 1 to 4 ms late
    uint64_t t = 1000000;
    size_t k = 0;
    for (int i = 0; i < 1000; i++)
      for (const Bytes& p : pk.au(i % 10 ? p1 : idr)) {
        ref.push(p.data(), p.size());
        air.push_back({t += 700, p});
        if (k++ % 50 == 20) air.back().first += 1000 + k % 4 * 1000;
      }
    std::stable_sort(air.begin(), air.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [at, p] : air) f.push(p.data(), p.size(), at, 0), f.tick(at);
    CHECK(whole.size() == 1000 && got.size() == whole.size() && d.stats().damaged_aus == 0 && d.stats().gaps == 0);
    for (size_t i = 0; i < std::min(whole.size(), got.size()); i++) CHECK(got[i].data == whole[i].data);
  }
  return check_done("h265_depay");
}
