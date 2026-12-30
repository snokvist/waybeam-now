// SPDX-License-Identifier: GPL-2.0-only
// The venc FEC filter (include/now/fec.h) against protocols/venc-fec.md: the
// spec's byte vectors, then streams built to the spec with losses placed.
#include <algorithm>
#include <string>
#include <vector>

#include "check.h"
#include "now/fec.h"
#include "now/rlc.h"

using namespace now;
using Bytes = std::vector<uint8_t>;

namespace {

// protocols/venc-fec-vectors.txt (normative): source i byte j = (i*37 + j*11 + 5) & 0xFF.
uint8_t pay(unsigned i, unsigned j) { return uint8_t((i * 37 + j * 11 + 5) & 0xFF); }
struct Vec {
  unsigned k;
  std::vector<unsigned> len;
  std::vector<std::string> parity;
};
const Vec kVecs[] = {
    {1, {7}, {"000705101b26313c47"}},
    {12, {20, 25, 30, 35, 23, 28, 33, 21, 26, 31, 36, 24},
     {"00622b8b053ef7e545031c2dc9fe3f53b7253d9516064379df8f36d55a95d4c21597ce09d3df",
      "00c282a3a77afea301c067a0ad3e525988151e47820eea70697a453d8236b92a894e43d389f6",
      "00fd67396674d52dc0e483e8a5b6101cf5790ef0bc31b01fd43d4d98ba50a738c9c59cee8a3e"}},
    {26, {1, 14, 27, 40, 13, 26, 39, 12, 25, 38, 11, 24, 37, 10, 23, 36, 9, 22, 35, 8, 21, 34, 7, 20, 33, 6},
     {"0011c87579a17cd56ecd0a1fcd82a5536e69df6de591bb1eea3a145ff083ba9061234a8e050f6f045b1c",
      "0053c5b7d5831e74b363893736bbbfaabe3a06a8408e97acbb77a6c72c4885c6d05f703f0f19d2698967",
      "00e64d7b18274847408a8d1a8518a3ab4053595078f0f8c6a44a4ca7099ee52ea0dc07d2d91c44a9af03",
      "0010e1db689e02caa691b52173d27903672ddbe327c285b2a30e0d00b1850b99b62cb5b5b7ba2c6dcade",
      "0021bb48ca0d689783ba0551739e14494b39fb474ddfb3d5cdabf5e0059dd6adfea19a2c26a96134e42e",
      "005cdbcf32a754ac509169fb723f2d13de60c34f52bfccc2a5d78b7ac4ceb0a6be8c64bcc467e1f19b19",
      "003ee2ad8a2f1e2aa1e6455e86d2b094ba0c0f3715a8cf2af39c60c530635f4ad1031d92510caefb9da3"}},
};

std::string hex(const Bytes& b) {
  std::string s;
  for (uint8_t c : b) s += "0123456789abcdef"[c >> 4], s += "0123456789abcdef"[c & 15];
  return s;
}

// Symbols of one block: 2 B length, payload, zero-padded to 2 + maxlen.
std::vector<Bytes> symbols(const std::vector<Bytes>& payloads) {
  size_t m = 0;
  for (const auto& p : payloads) m = std::max(m, p.size());
  std::vector<Bytes> s;
  for (const auto& p : payloads) {
    Bytes b(2 + m, 0);
    b[0] = uint8_t(p.size() >> 8), b[1] = uint8_t(p.size());
    std::copy(p.begin(), p.end(), b.begin() + 2);
    s.push_back(b);
  }
  return s;
}

Bytes parity_symbol(const std::vector<Bytes>& sym, unsigned idx) {
  std::vector<const uint8_t*> src;
  for (const auto& s : sym) src.push_back(s.data());
  Bytes out(sym[0].size());
  rlc_encode_repair(unsigned(sym.size()), idx, src.data(), out.size(), out.data());
  return out;
}

Bytes rtp(uint8_t pt, bool m, uint16_t seq, uint32_t ts, uint32_t ssrc, const Bytes& payload) {
  Bytes b = {0x80, uint8_t(pt | (m ? 0x80 : 0)), uint8_t(seq >> 8), uint8_t(seq), uint8_t(ts >> 24), uint8_t(ts >> 16),
             uint8_t(ts >> 8), uint8_t(ts), uint8_t(ssrc >> 24), uint8_t(ssrc >> 16), uint8_t(ssrc >> 8), uint8_t(ssrc)};
  b.insert(b.end(), payload.begin(), payload.end());
  return b;
}

// A venc stream to the spec: each frame's sources, then each block's parity.
struct Stream {
  uint32_t ssrc = 0x11223344, ts = 90000;
  uint16_t seq = 65530, pseq = 7;  // the media seq wraps inside the run
  bool last = false;  // L on the frame's last parity datagram (venc 0.90.2)
  struct Frame {
    std::vector<Bytes> src, par;
  };
  // blocks: {k, r} each; payload sizes vary with i.
  Frame frame(std::vector<std::pair<unsigned, unsigned>> blocks) {
    Frame f;
    unsigned total = 0;
    for (auto [k, r] : blocks) total += k;
    unsigned n = 0;
    for (size_t b = 0; b < blocks.size(); b++) {
      const auto [k, r] = blocks[b];
      const uint16_t base = seq;
      std::vector<Bytes> pl;
      for (unsigned i = 0; i < k; i++, n++) {
        Bytes p(100 + (n * 37) % 1300);
        for (unsigned j = 0; j < p.size(); j++) p[j] = pay(n + ts, j);
        pl.push_back(p);
        f.src.push_back(rtp(96, n + 1 == total, seq++, ts, ssrc, p));
      }
      const std::vector<Bytes> sym = symbols(pl);
      for (unsigned idx = 0; idx < r; idx++) {
        Bytes h = {0x7E, uint8_t((b + 1 == blocks.size() ? 0x20 : 0) | 0x01), uint8_t(k), uint8_t(idx),
                   uint8_t(base >> 8), uint8_t(base)};
        const Bytes s = parity_symbol(sym, idx);
        h.insert(h.end(), s.begin(), s.end());
        f.par.push_back(rtp(kFecPt, false, pseq++, ts, ssrc ^ kFecSsrcXor, h));
      }
    }
    if (!f.par.empty()) f.par.back()[1] |= 0x80;
    if (last && !f.par.empty()) f.par.back()[13] |= kFecLast;
    ts += 1500;
    return f;
  }
};

struct Rig {
  std::vector<Bytes> out;
  FecFilter f{[this](const uint8_t* p, size_t n) { out.emplace_back(p, p + n); }};
  uint64_t t = 1000000;
  uint32_t counter = 0;  // the link frame's, one per datagram
  void push(const Bytes& b) { f.push(b.data(), b.size(), t, ++counter); }
  // Push a frame, skipping the source indices in `lose`.
  void push(const Stream::Frame& fr, std::vector<unsigned> lose = {}, bool parity = true) {
    for (unsigned i = 0; i < fr.src.size(); i++)
      if (std::find(lose.begin(), lose.end(), i) == lose.end()) push(fr.src[i]);
    if (parity)
      for (const auto& p : fr.par) push(p);
  }
};

bool sources_out(const Rig& r, size_t from, const Stream::Frame& fr) {
  if (r.out.size() < from + fr.src.size()) return false;
  for (size_t i = 0; i < fr.src.size(); i++)
    if (r.out[from + i] != fr.src[i]) return false;
  return true;
}

}  // namespace

int main() {
  // The spec's vectors, byte-exact from the copied code.
  for (const Vec& v : kVecs) {
    std::vector<Bytes> pl;
    for (unsigned i = 0; i < v.k; i++) {
      Bytes p(v.len[i]);
      for (unsigned j = 0; j < p.size(); j++) p[j] = pay(i, j);
      pl.push_back(p);
    }
    const std::vector<Bytes> sym = symbols(pl);
    for (unsigned idx = 0; idx < v.parity.size(); idx++) CHECK(hex(parity_symbol(sym, idx)) == v.parity[idx]);
  }

  {  // Control: a stream without parity passes byte-identically, gaps and all.
    Stream s;
    Rig r;
    std::vector<Bytes> sent;
    for (int f = 0; f < 4; f++) {
      Stream::Frame fr = s.frame({{12, 3}});
      for (unsigned i = 0; i < fr.src.size(); i++)
        if (i != 5) sent.push_back(fr.src[i]), r.push(fr.src[i]);
    }
    CHECK(r.out == sent);
    CHECK(r.f.due_us(r.t) == UINT64_MAX);
  }

  {  // Armed, nothing lost: every source passes on arrival, parity never.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));  // arms the next frame
    const Stream::Frame fr = s.frame({{12, 3}});
    const size_t from = r.out.size();
    for (unsigned i = 0; i < fr.src.size(); i++) {
      r.push(fr.src[i]);
      CHECK(r.out.size() == from + i + 1);
    }
    for (const auto& p : fr.par) r.push(p);
    CHECK(r.out.size() == from + fr.src.size() && sources_out(r, from, fr));
    CHECK(r.f.recovered == 0 && r.f.failed_blocks == 0);
    CHECK(r.f.parity_pkts == 2 + 3);  // every parity datagram counted, none forwarded
  }

  // 1..r losses at the head, middle and tail: rebuilt byte-exact, in order.
  for (std::vector<unsigned> lose : std::vector<std::vector<unsigned>>{
           {0}, {5}, {25}, {24, 25}, {3, 9, 17}, {0, 1, 2, 3, 4, 5, 6}, {19, 20, 21, 22, 23, 24, 25}}) {
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    const size_t from = r.out.size();
    const Stream::Frame fr = s.frame({{26, 7}});
    r.push(fr, lose);
    CHECK(r.out.size() == from + 26 && sources_out(r, from, fr));
    CHECK(r.f.recovered == lose.size() && r.f.failed_blocks == 0);
    CHECK(r.f.due_us(r.t) == UINT64_MAX);
  }

  {  // r + 1 lost: held until the next frame's first datagram, then released in order with the gap.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    const size_t from = r.out.size();
    const Stream::Frame fr = s.frame({{12, 3}});
    r.push(fr, {2, 4, 6, 8});
    CHECK(r.out.size() == from + 2);  // sources 0 and 1; the rest waits
    const Stream::Frame nx = s.frame({{8, 2}});
    r.push(nx.src[0]);
    std::vector<Bytes> want = {fr.src[0], fr.src[1], fr.src[3], fr.src[5], fr.src[7]};
    for (unsigned i = 9; i < 12; i++) want.push_back(fr.src[i]);
    want.push_back(nx.src[0]);
    CHECK(std::vector<Bytes>(r.out.begin() + long(from), r.out.end()) == want);
    CHECK(r.f.recovered == 0 && r.f.failed_blocks == 1);
  }

  {  // Two blocks: block 1's loss is rebuilt when its parity comes; an
     // unrecoverable block 1 is given up when block 2's parity comes.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    size_t from = r.out.size();
    const Stream::Frame a = s.frame({{20, 2}, {20, 2}});
    r.push(a, {3, 25});
    CHECK(r.out.size() == from + 40 && sources_out(r, from, a) && r.f.recovered == 2);
    from = r.out.size();
    const Stream::Frame b = s.frame({{20, 2}, {20, 2}});
    r.push(b, {1, 2, 3}, false);
    for (unsigned i = 0; i < 2; i++) r.push(b.par[i]);
    CHECK(r.out.size() == from + 1);  // block 1's parity is not enough
    r.push(b.par[2]);                 // block 2's: block 1 is final
    CHECK(r.out.size() == from + 37 && r.f.failed_blocks == 1);
  }

  {  // A frame after one without parity (r = 0) stays armed: its loss is rebuilt.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    r.push(s.frame({{12, 0}}));
    const size_t from = r.out.size();
    const Stream::Frame fr = s.frame({{12, 3}});
    r.push(fr, {4});
    CHECK(r.out.size() == from + 12 && sources_out(r, from, fr));
    CHECK(r.f.recovered == 1 && r.f.failed_blocks == 0);
  }

  {  // An r = 0 frame's lost last packet: the next frame waits for its own
     // parity, which shows where it starts, then passes whole.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    r.push(s.frame({{12, 0}}), {11});
    const size_t from = r.out.size();
    const Stream::Frame fr = s.frame({{12, 1}});
    r.push(fr, {}, false);
    CHECK(r.out.size() == from);
    r.push(fr.par[0]);
    CHECK(r.out.size() == from + 12 && sources_out(r, from, fr) && r.f.failed_blocks == 1);
  }

  {  // A duplicate of a held packet is neither counted twice nor forwarded twice.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    const size_t from = r.out.size();
    const Stream::Frame fr = s.frame({{12, 3}});
    for (unsigned i = 0; i < 12; i++)
      if (i != 4) {
        r.push(fr.src[i]);
        if (i == 6) r.push(fr.src[i]);
      }
    for (const auto& p : fr.par) r.push(p);
    CHECK(r.out.size() == from + 12 && sources_out(r, from, fr) && r.f.recovered == 1);
    CHECK(r.f.due_us(r.t) == UINT64_MAX);
  }

  {  // After a long silence the seq has moved by more than half its range:
     // the filter starts over and still recovers.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    s.seq = uint16_t(s.seq + 40000);
    s.pseq = uint16_t(s.pseq + 9000);
    r.t += kFecResyncUs + 1;
    r.push(s.frame({{8, 2}}));
    const size_t from = r.out.size();
    const Stream::Frame fr = s.frame({{12, 3}});
    r.push(fr, {4});
    CHECK(r.out.size() == from + 12 && sources_out(r, from, fr) && r.f.recovered == 1);
  }

  {  // Two adapters stamp on their own threads: a datagram stamped 1 us before
     // the last one taken is no silence, and the loss is still rebuilt.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    const size_t from = r.out.size();
    const Stream::Frame fr = s.frame({{12, 3}});
    for (unsigned i = 0; i < 12; i++) {
      if (i == 4) continue;
      r.t = i == 6 ? r.t - 1 : r.t + 100;  // source 6 stamped just before source 5
      r.push(fr.src[i]);
    }
    r.t += 100;
    for (const auto& p : fr.par) r.push(p);
    CHECK(r.out.size() == from + 12 && sources_out(r, from, fr) && r.f.recovered == 1 && r.f.failed_blocks == 0);
  }

  {  // A late parity of an earlier block of the same frame (an ear's copy)
     // leaves the current block's parity in place.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    const size_t from = r.out.size();
    const Stream::Frame fr = s.frame({{8, 2}, {8, 2}});
    for (unsigned i = 0; i < 16; i++)
      if (i != 13 && i != 14) r.push(fr.src[i]);  // block 2 loses two
    r.push(fr.par[0]);
    r.push(fr.par[1]);
    r.push(fr.par[2]);  // block 2's first parity
    r.push(fr.par[0]);  // block 1's, late
    r.push(fr.par[3]);  // block 2's second: 13 and 14 rebuilt
    CHECK(r.out.size() == from + 16 && sources_out(r, from, fr) && r.f.recovered == 2 && r.f.failed_blocks == 0);
  }

  {  // Parity on every other frame (r alternating 1/0): every parity frame's loss is rebuilt.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    for (int i = 0; i < 6; i++) {
      const size_t from = r.out.size();
      const Stream::Frame fr = s.frame({{12, i % 2 ? 0u : 1u}});
      r.push(fr, i % 2 ? std::vector<unsigned>{} : std::vector<unsigned>{7});
      CHECK(r.out.size() == from + 12 && sources_out(r, from, fr));
    }
    CHECK(r.f.recovered == 3 && r.f.failed_blocks == 0);
  }

  {  // FEC off: armed through kFecArmFrames frames without parity, then
     // unarmed, and the stream passes byte-identically, gaps and all.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    for (unsigned i = 1; i < kFecArmFrames; i++) r.push(s.frame({{12, 0}}));
    size_t from = r.out.size();
    const Stream::Frame last = s.frame({{12, 0}});  // the last armed frame: a gap waits
    r.push(last, {4});
    CHECK(r.out.size() == from + 4 && r.f.due_us(r.t) == kFecStallUs);
    std::vector<Bytes> want(last.src.begin(), last.src.end());
    want.erase(want.begin() + 4);
    for (int i = 0; i < 3; i++) {  // unarmed: each frame passes at once, as sent
      const Stream::Frame fr = s.frame({{12, 0}});
      r.push(fr, {4});
      for (unsigned j = 0; j < 12; j++)
        if (j != 4) want.push_back(fr.src[j]);
      CHECK(r.f.due_us(r.t) == UINT64_MAX);
    }
    CHECK(std::vector<Bytes>(r.out.begin() + long(from), r.out.end()) == want);
    CHECK(r.f.failed_blocks == 1 && r.f.recovered == 0);
  }

  {  // The stall backstop releases a hold that nothing else ends.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    const size_t from = r.out.size();
    const Stream::Frame fr = s.frame({{12, 3}});
    r.push(fr, {4}, false);
    CHECK(r.out.size() == from + 4);
    CHECK(r.f.due_us(r.t) == kFecStallUs);
    r.f.tick(r.t + kFecStallUs - 1);
    CHECK(r.out.size() == from + 4);
    r.f.tick(r.t + kFecStallUs);
    CHECK(r.out.size() == from + 11 && r.f.failed_blocks == 1 && r.f.due_us(r.t) == UINT64_MAX);
  }

  {  // A frame longer on the air than the backstop: all its parity comes after
     // its last source, so an early gap waits for longer than kFecStallUs. The
     // stream is still coming, so that is no stall, and the gap is rebuilt.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    const size_t from = r.out.size();
    const Stream::Frame fr = s.frame({{40, 4}, {40, 4}, {40, 4}});
    auto on_air = [&](const Bytes& b) {
      r.push(b);
      r.t += 600;
      r.f.tick(r.t);
    };
    for (unsigned i = 0; i < fr.src.size(); i++)
      if (i != 3) on_air(fr.src[i]);
    CHECK(119 * 600 > kFecStallUs && r.out.size() == from + 3 && r.f.failed_blocks == 0);
    for (const auto& p : fr.par) on_air(p);
    CHECK(sources_out(r, from, fr) && r.out.size() == from + 120);
    CHECK(r.f.recovered == 1 && r.f.failed_blocks == 0 && r.f.due_us(r.t) == UINT64_MAX);
  }

  {  // The same gap in the second block, behind the first block's parity: that
     // block is complete, so the parity is skipped, but it is still no stall.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    const size_t from = r.out.size();
    const Stream::Frame fr = s.frame({{40, 60}, {40, 4}});
    for (unsigned i = 0; i < fr.src.size(); i++)
      if (i != 43) r.push(fr.src[i]);
    for (const auto& p : fr.par) {
      r.t += 1000;
      r.f.tick(r.t);
      r.push(p);
    }
    CHECK(sources_out(r, from, fr) && r.f.recovered == 1 && r.f.failed_blocks == 0);
  }

  {  // It stalls mid-hold: released kFecStallUs after the last datagram.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    const size_t from = r.out.size();
    const Stream::Frame fr = s.frame({{12, 3}});
    for (unsigned i : {0u, 1u, 2u, 3u, 5u, 6u}) {
      r.push(fr.src[i]);
      r.t += 30000;
      r.f.tick(r.t);
    }
    CHECK(r.out.size() == from + 4 && r.f.due_us(r.t) == kFecStallUs - 30000);
    r.f.tick(r.t + kFecStallUs - 30000 - 1);
    CHECK(r.out.size() == from + 4);
    r.f.tick(r.t + kFecStallUs - 30000);
    CHECK(r.out.size() == from + 6 && r.f.failed_blocks == 1 && r.f.due_us(r.t) == UINT64_MAX);
  }

  {  // Other traffic passes at once while video waits.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    const Stream::Frame fr = s.frame({{12, 3}});
    r.push(fr, {4}, false);
    const size_t n = r.out.size();
    const Bytes audio = rtp(97, false, 1, 0, 0xAABBCCDD, Bytes(40, 1));
    const Bytes junk = {1, 2, 3};
    r.push(audio);
    r.push(junk);
    CHECK(r.out.size() == n + 2 && r.out[n] == audio && r.out[n + 1] == junk);
  }

  {  // A new parity SSRC (venc restarted) flushes the hold and starts unarmed.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    const size_t from = r.out.size();
    const Stream::Frame fr = s.frame({{12, 3}});
    r.push(fr, {4}, false);
    Stream s2;  // the same timestamp: only the SSRC says it is new
    s2.ssrc = 0x55667788;
    s2.ts = 91500;
    s2.seq = 40000;  // above 2^15: the extended seq must start from the stream's own
    const Stream::Frame g = s2.frame({{12, 3}});
    r.push(g.par[0]);
    CHECK(r.out.size() == from + 11 && r.f.failed_blocks == 1);
    const size_t n = r.out.size();
    r.push(g, {4});  // its own frame is unarmed: no hold
    CHECK(r.out.size() == n + 11);
    const Stream::Frame h = s2.frame({{12, 3}});  // armed again: recovered
    r.push(h, {4});
    CHECK(r.out.size() == n + 23 && sources_out(r, n + 11, h));
  }

  {  // L: a failed last block is released at the frame's last parity, at
     // once; without L (the case above) it waits for the next frame.
    Stream s;
    s.last = true;
    Rig r;
    r.push(s.frame({{8, 2}}));
    const size_t from = r.out.size();
    const Stream::Frame fr = s.frame({{12, 3}});
    r.push(fr, {2, 4, 6, 8});
    std::vector<Bytes> want = {fr.src[0], fr.src[1], fr.src[3], fr.src[5], fr.src[7]};
    for (unsigned i = 9; i < 12; i++) want.push_back(fr.src[i]);
    CHECK(std::vector<Bytes>(r.out.begin() + long(from), r.out.end()) == want);
    CHECK(r.f.failed_blocks == 1 && r.f.due_us(r.t) == UINT64_MAX);  // nothing left held
    const Stream::Frame nx = s.frame({{8, 2}});  // the next frame passes as usual
    r.push(nx, {3});
    CHECK(r.out.size() == from + 8 + 8 && sources_out(r, from + 8, nx) && r.f.recovered == 1);
  }

  {  // L on a block already decoded still closes the frame: here the last
     // block got no parity (r = 0), so its loss is final at L.
    Stream s;
    s.last = true;
    Rig r;
    r.push(s.frame({{8, 2}}));
    const size_t from = r.out.size();
    const Stream::Frame fr = s.frame({{20, 2}, {20, 0}});
    r.push(fr, {25});
    CHECK(r.out.size() == from + 39 && r.f.failed_blocks == 1 && r.f.due_us(r.t) == UINT64_MAX);
  }

  {  // L on a recoverable block changes nothing: rebuilt, in order.
    Stream s;
    s.last = true;
    Rig r;
    r.push(s.frame({{8, 2}}));
    const size_t from = r.out.size();
    const Stream::Frame fr = s.frame({{20, 2}, {20, 2}});
    r.push(fr, {3, 25});
    CHECK(r.out.size() == from + 40 && sources_out(r, from, fr) && r.f.recovered == 2 && r.f.failed_blocks == 0);
  }

  {  // An ear's late copy of a source the parity already rebuilt: not forwarded twice.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    const size_t from = r.out.size();
    const Stream::Frame fr = s.frame({{12, 3}});
    r.push(fr, {11});  // the last source lost; the parity rebuilds it
    CHECK(r.out.size() == from + 12 && sources_out(r, from, fr) && r.f.recovered == 1);
    r.push(fr.src[11]);  // the other adapter's copy, after
    CHECK(r.out.size() == from + 12 && r.f.late_dropped == 1);
  }

  {  // A late source or parity of the previous frame neither ends the current
     // frame (its own parity still rebuilds its loss) nor goes out of order.
    Stream s;
    Rig r;
    r.push(s.frame({{8, 2}}));
    const Stream::Frame a = s.frame({{8, 2}});
    const Stream::Frame b = s.frame({{8, 2}});
    r.push(a, {7});                         // a's last source lost...
    const size_t from = r.out.size();       // (a's parity rebuilt it)
    for (unsigned i = 0; i < 8; i++)
      if (i != 3) r.push(b.src[i]);         // b loses source 3
    r.push(a.src[7]);                       // a's own copy, late
    r.push(a.par[0]);                       // and a's parity again, late
    for (const auto& p : b.par) r.push(p);  // b's parity rebuilds 3
    CHECK(r.out.size() == from + 8 && sources_out(r, from, b) && r.f.failed_blocks == 0);
  }
  {  // With an ear, L closes only once the ACKing adapter has reached it: a
     // late source (its retry) can still make the block whole meanwhile.
    Stream s;
    s.last = true;
    Rig r;
    r.f.hold_l = true;
    r.push(s.frame({{8, 2}}));
    const size_t from = r.out.size();
    const Stream::Frame fr = s.frame({{12, 3}});
    r.push(fr, {2, 4, 6, 8});  // one too many lost: L waits
    const uint32_t l = r.counter;
    r.f.reach(l - 1);  // the ACKing adapter is behind: still waiting
    CHECK(r.out.size() == from + 2 && r.f.failed_blocks == 0);
    r.push(fr.src[4]);  // late: now the parity rebuilds 2, 6 and 8
    CHECK(r.out.size() == from + 12 && sources_out(r, from, fr) && r.f.recovered == 3);
    r.f.reach(l);
    CHECK(r.f.failed_blocks == 0 && r.out.size() == from + 12);
  }
  {  // ...and without that copy, reaching L gives the gaps up.
    Stream s;
    s.last = true;
    Rig r;
    r.f.hold_l = true;
    r.push(s.frame({{8, 2}}));
    const size_t from = r.out.size();
    r.push(s.frame({{12, 3}}), {2, 4, 6, 8});
    r.f.reach(r.counter);
    CHECK(r.out.size() == from + 8 && r.f.failed_blocks == 1 && r.f.due_us(r.t) == UINT64_MAX);
  }
  // Unarmed with an ear (kEarHoldUs): what one adapter missed comes from the
  // other a little later and is put back in its place.
  auto sources = [](Stream& s, unsigned frames) {
    std::vector<Bytes> v;
    for (unsigned i = 0; i < frames; i++)
      for (const Bytes& b : s.frame({{12, 0}}).src) v.push_back(b);
    return v;
  };
  {  // In order: each passes on arrival, across the seq wrap. Two late ones, one
     // a frame's last: in order again, and nothing waits once the gap is filled.
    Stream s;
    Rig r;
    r.f.hold_l = true;
    const std::vector<Bytes> v = sources(s, 3);
    for (unsigned i = 0; i < 4; i++) {
      r.push(v[i]);
      CHECK(r.out.size() == i + 1 && r.f.due_us(r.t) == UINT64_MAX);
    }
    r.push(v[5]);
    r.push(v[6]);
    CHECK(r.out.size() == 4 && r.f.due_us(r.t) == kEarHoldUs);
    r.push(v[4]);
    CHECK(r.out.size() == 7 && r.f.due_us(r.t) == UINT64_MAX);
    for (unsigned i = 7; i < 11; i++) r.push(v[i]);
    for (unsigned i = 12; i < 14; i++) r.push(v[i]);  // the next frame's, before source 11, the marker
    CHECK(r.out.size() == 11);
    r.push(v[11]);
    for (unsigned i = 14; i < v.size(); i++) r.push(v[i]);
    CHECK(r.out == v && r.f.reordered == 2 && r.f.late_passed == 0 && r.f.failed_blocks == 0);
  }
  {  // Lost at both: given up kEarHoldUs after the first behind it came,
     // whatever comes meanwhile. Later than that, the copy passes as it comes.
    Stream s;
    Rig r;
    r.f.hold_l = true;
    const std::vector<Bytes> v = sources(s, 1);
    r.push(v[0]);
    r.push(v[2]);
    r.t += 3000;
    r.push(v[3]);
    r.f.tick(r.t);
    CHECK(r.out.size() == 1 && r.f.due_us(r.t) == kEarHoldUs - 3000);
    r.t += kEarHoldUs - 3000 - 1;
    r.f.tick(r.t);
    CHECK(r.out.size() == 1);
    r.f.tick(r.t + 1);
    CHECK(r.out == std::vector<Bytes>({v[0], v[2], v[3]}) && r.f.due_us(r.t) == UINT64_MAX);
    r.push(v[1]);
    r.push(v[4]);
    CHECK(r.out == std::vector<Bytes>({v[0], v[2], v[3], v[1], v[4]}));
    CHECK(r.f.late_passed == 1 && r.f.reordered == 0 && r.f.failed_blocks == 0);
  }
  {  // Two gaps, each with its own time: the first one's end leaves the second open.
    Stream s;
    Rig r;
    r.f.hold_l = true;
    const std::vector<Bytes> v = sources(s, 1);
    r.push(v[0]);
    r.push(v[2]);
    r.t += 2000;
    r.push(v[4]);
    r.t += 3000;
    r.f.tick(r.t);
    CHECK(r.out == std::vector<Bytes>({v[0], v[2]}) && r.f.due_us(r.t) == 2000);
    r.push(v[3]);
    CHECK(r.out == std::vector<Bytes>({v[0], v[2], v[3], v[4]}) && r.f.due_us(r.t) == UINT64_MAX);
  }
  {  // A caller running late: the clock is past the time, but not everything
     // heard has been pushed. Nothing is given up yet, and nothing is slept over.
    Stream s;
    Rig r;
    r.f.hold_l = true;
    const std::vector<Bytes> v = sources(s, 1);
    r.push(v[0]);
    r.push(v[2]);
    r.f.tick(r.t + 40000, r.t);
    CHECK(r.out.size() == 1 && r.f.due_us(r.t + 40000) == 0);
    r.push(v[1]);
    CHECK(r.out == std::vector<Bytes>({v[0], v[1], v[2]}));
  }
  {  // The bound: with more than kEarHoldPackets waiting, the first gap is final.
    Stream s;
    Rig r;
    r.f.hold_l = true;
    const std::vector<Bytes> v = sources(s, 3);
    r.push(v[0]);
    for (unsigned i = 2; i < 2 + kEarHoldPackets; i++) r.push(v[i]);
    CHECK(r.out.size() == 1);
    r.push(v[2 + kEarHoldPackets]);
    CHECK(r.out.size() == 2 + kEarHoldPackets && r.f.due_us(r.t) == UINT64_MAX);
  }
  {  // Never waiting: audio, what is not RTP, and a gap nothing can fill. A
     // restart (another SSRC, or the seq far off) goes on at once, after what waited.
    Stream s, s2;
    Rig r;
    r.f.hold_l = true;
    const std::vector<Bytes> v = sources(s, 1);
    r.push(v[0]);
    r.push(v[2]);
    const Bytes audio = rtp(kAudioPt, false, 1, 0, 0xAABBCCDD, Bytes(40, 1)), junk = {1, 2, 3};
    const Bytes audio2 = rtp(kAudioPt, false, 9, 0, 0xAABBCCDD, Bytes(40, 1));
    r.push(audio);
    r.push(junk);
    r.push(audio2);
    CHECK(r.out == std::vector<Bytes>({v[0], audio, junk, audio2}));
    s2.ssrc = 0x55667788;
    std::vector<Bytes> want = {v[0], audio, junk, audio2, v[2]};
    auto go_on = [&](Stream& x) {
      const std::vector<Bytes> w = sources(x, 1);
      for (const Bytes& b : w) r.push(b), want.push_back(b);
      CHECK(r.out == want && r.f.due_us(r.t) == UINT64_MAX);
    };
    go_on(s2);
    s2.seq = uint16_t(s2.seq + kEarWindow);  // a long outage
    go_on(s2);
    s2.seq = uint16_t(s2.seq + 40000);
    go_on(s2);
    s2.seq = uint16_t(s2.seq - 5000);
    go_on(s2);
    s2.seq = uint16_t(s2.seq - 30);  // restarted close behind: late by its seq, and passed all the same
    go_on(s2);
    go_on(s2);
    go_on(s2);
    CHECK(r.f.reordered == 0 && r.f.late_passed == 30);
  }
  {  // Parity starts and stops in the middle, with a late datagram in every
     // frame: one stream, all of it, in order. (A frame's first datagram ends
     // the frame before for the parity's rules: never the late one here.)
    Stream s;
    Rig r;
    r.f.hold_l = true;
    std::vector<Bytes> want;
    for (unsigned f = 0; f < 60; f++) {
      const Stream::Frame fr = s.frame({{12, f / 15 % 2 ? 3u : 0u}});
      const unsigned late = 1 + f % 10;
      for (unsigned i = 0; i < 12; i++) {
        if (i != late) r.push(fr.src[i]);
        if (i == late + 1) r.push(fr.src[late]);
        want.push_back(fr.src[i]);
      }
      for (const Bytes& p : fr.par) r.push(p);
    }
    CHECK(r.out == want && r.f.late_passed == 0 && r.f.failed_blocks == 0 && r.f.recovered == 0);
    // Unarmed: frames 0 to 15 (the first with parity arms the next), and, after
    // kFecArmFrames without it, 38 to 45. The others are the parity's to order.
    CHECK(r.f.reordered == 16 + 8);
  }
  {  // The latest the Receiver delivers, 63 behind the newest: late, not a restart.
    Stream s;
    Rig r;
    r.f.hold_l = true;
    const std::vector<Bytes> v = sources(s, 6);
    for (unsigned i = 0; i < 66; i++) {
      if (i == 2) r.t += kEarHoldUs, r.f.tick(r.t);
      if (i != 1) r.push(v[i]);
      if (i == 2) r.t += kEarHoldUs, r.f.tick(r.t);
    }
    r.push(v[2]);  // (again, as far behind as it can be)
    r.push(v[66]);
    CHECK(r.out.back() == v[66] && r.f.late_passed == 1 && r.f.due_us(r.t) == UINT64_MAX);
  }
  {  // The ear goes and another comes, a little further on: where the first one was waiting is forgotten.
    Stream s;
    Rig r;
    r.f.hold_l = true;
    const std::vector<Bytes> v = sources(s, 4);
    for (unsigned i = 0; i < 4; i++) r.push(v[i]);
    r.f.hold_l = false;
    for (unsigned i = 4; i < 20; i++) r.push(v[i]);
    r.f.hold_l = true;
    for (unsigned i = 20; i < 30; i++) r.push(v[i]);
    CHECK(r.out == std::vector<Bytes>(v.begin(), v.begin() + 30) && r.f.due_us(r.t) == UINT64_MAX && r.f.late_passed == 0);
  }
  {  // Parity begins while a gap waits: what waits goes out first, in order.
    Stream s;
    Rig r;
    r.f.hold_l = true;
    const Stream::Frame a = s.frame({{12, 3}}), b = s.frame({{12, 3}});
    r.push(a, {10});
    CHECK(r.out.size() == 10);
    r.push(b, {4});  // armed: rebuilt
    std::vector<Bytes> want(a.src.begin(), a.src.end());
    want.erase(want.begin() + 10);
    want.insert(want.end(), b.src.begin(), b.src.end());
    CHECK(r.out == want && r.f.recovered == 1 && r.f.failed_blocks == 0 && r.f.due_us(r.t) == UINT64_MAX);
  }
  {  // The ear goes while a gap waits: everything goes on, in order, and no gap waits again.
    Stream s;
    Rig r;
    r.f.hold_l = true;
    const std::vector<Bytes> v = sources(s, 1);
    r.push(v[0]);
    r.push(v[2]);
    r.f.hold_l = false;
    r.push(v[3]);
    r.push(v[5]);
    CHECK(r.out == std::vector<Bytes>({v[0], v[2], v[3], v[5]}) && r.f.due_us(r.t) == UINT64_MAX);
  }
  // One forged datagram of the stream, a timestamp or a seq far ahead, or a
  // forged parity: real video is late for kFecLateRun datagrams, then goes on
  // and is rebuilt as before. Armed (with parity) and not.
  for (const bool armed : {true, false})
    for (const int forged : {0, 1, 2}) {
      Rig r;
      Stream s;
      for (int i = 0; i < 3; i++) r.push(s.frame({{10, 2}}), {}, armed);
      const uint32_t ts = s.ts + (forged == 1 ? 0 : 1u << 30);
      const uint16_t seq = uint16_t(s.seq + (forged == 0 ? 0 : 30000));
      if (forged == 2) {
        Bytes h = {0x7E, 0x21, 10, 0, uint8_t(seq >> 8), uint8_t(seq)};
        h.resize(200, 1);
        r.push(rtp(kFecPt, true, 1, ts, s.ssrc ^ kFecSsrcXor, h));
      } else {
        r.push(rtp(96, false, seq, ts, s.ssrc, Bytes(100, 1)));
      }
      for (int i = 0; i < 20; i++) r.t += 16000, r.push(s.frame({{10, 2}}), {}, armed);
      const uint64_t rebuilt = r.f.recovered;
      for (int i = 0; i < 5; i++) {
        const auto fr = s.frame({{10, 2}});
        const size_t from = r.out.size();
        r.t += 16000;
        r.push(fr, armed ? std::vector<unsigned>{4} : std::vector<unsigned>{}, armed);
        CHECK(sources_out(r, from, fr));
      }
      CHECK(r.f.recovered == rebuilt + (armed ? 5 : 0));
    }
  return check_done("fec");
}
