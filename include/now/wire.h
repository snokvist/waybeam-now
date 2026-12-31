// SPDX-License-Identifier: GPL-2.0-only
// waybeam-now wire format v3: docs/WIRE.md is the contract, this header is its
// codec. Pure: no devourer, no I/O. All multi-byte fields little-endian.
//
// An MPDU here is the 802.11 frame WITHOUT the FCS (the chip appends it on
// TX; the radio layer strips the validated one on RX).
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

#include "now/siphash.h"
#include "now/statement.h"

namespace now {

using Mac = std::array<uint8_t, 6>;

constexpr size_t kDot11Len = 24;     // WIRE §2
constexpr size_t kLinkHdrLen = 12;   // WIRE §3
constexpr size_t kHdrsLen = kDot11Len + kLinkHdrLen;
constexpr size_t kMaxPayload = 3800; // WIRE §4 (D27: the MT7612U RX MAC ceiling)
constexpr size_t kTagLen = 8;        // WIRE §4: the control tag (D29)
constexpr size_t kMaxControl = kMaxPayload - kTagLen;  // a control datagram, so the MPDU stays within 3836
constexpr size_t kReceiptLen = 24;   // WIRE §5
constexpr size_t kStatementLen = NOW_STATEMENT_LEN;  // WIRE §9
constexpr size_t kFcsLen = 4;

constexpr uint8_t kMagic = 0x4E;
constexpr uint8_t kVersion = 3;
enum : uint8_t { kTypeData = 0, kTypeReceipt = 1 };
// DATA flags byte (WIRE §3). Trial: reserved, sent as 0. Command: a control
// frame carrying a link command, JUMP (D32) or MODE (D39); never delivered to
// the control output. Rc: a control frame from the RC stream, on its own
// counter (D32). Rung and probe: on a camera's DATA in auto, its rung plus one
// and whether it probes the next rung's MCS (D46), so a ground can show them;
// 0 otherwise.
enum : uint8_t { kFlagVideo = 0x01, kFlagTrial = 0x02, kFlagCommand = 0x04, kFlagRc = 0x08, kFlagProbe = 0x80 };
constexpr uint8_t kFlagRungShift = 4, kFlagRungMask = 0x70;
constexpr uint8_t kFcRetry = 0x08;  // frame control byte 1, bit 3

// ---- WIRE §1: addresses, all derived from link_id + role --------------------

inline Mac node_addr(uint16_t link_id, uint8_t role) {
  return {0x02, 0x57, 0x4E, uint8_t(link_id >> 8), uint8_t(link_id), role};
}
inline Mac group_addr(uint16_t link_id) {
  return {0x03, 0x57, 0x4E, uint8_t(link_id >> 8), uint8_t(link_id), 0xFF};
}
inline Mac link_addr(uint16_t link_id) {
  return {0x02, 0x57, 0x4E, uint8_t(link_id >> 8), uint8_t(link_id), 0xFF};
}
inline bool is_group(const Mac& m) { return (m[0] & 0x01) != 0; }
// Any link's address, `02 57 4E ?? ?? FF`, as addr3 (the scan's RX filter, D31).
inline bool is_link_addr(const uint8_t* a) {
  return a[0] == 0x02 && a[1] == 0x57 && a[2] == 0x4E && a[5] == 0xFF;
}

// ---- little-endian helpers ---------------------------------------------------

inline void put_le16(uint8_t* p, uint16_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); }
inline void put_le24(uint8_t* p, uint32_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); p[2] = uint8_t(v >> 16); }
inline void put_le32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; i++) p[i] = uint8_t(v >> (8 * i));
}
// The 802.11 FCS: CRC-32, IEEE 802.3 polynomial, reflected (WIRE §7.1).
inline uint32_t fcs32(const uint8_t* p, size_t n) {
  static const std::array<uint32_t, 256> table = [] {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
      t[i] = c;
    }
    return t;
  }();
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < n; i++) c = table[(c ^ p[i]) & 0xFFu] ^ (c >> 8);
  return ~c;
}
inline uint16_t get_le16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
inline uint32_t get_le24(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16; }
inline uint16_t get_be16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }  // network order (IP, RTP)
inline uint32_t get_le32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

// ---- WIRE §2–3: 802.11 + link header -----------------------------------------

struct LinkHeader {
  uint8_t magic = kMagic;
  uint8_t version = kVersion;
  uint8_t type = kTypeData;
  uint8_t flags = 0;       // DATA: kFlagVideo | kFlagTrial; RECEIPT: heard_dbm, negated
  uint8_t mode = 0;        // D39: the sender's throughput mode (link.h kModes); a ground sends 0
  uint32_t epoch = 0;
  uint32_t counter = 0;    // DATA: frame counter; RECEIPT: receipt sequence
};

// Writes the 24-byte non-QoS Data header + the 12-byte link header to `out`
// (kHdrsLen bytes). Sequence control and duration are 0 (WIRE §2).
inline void encode_headers(const Mac& addr1, const Mac& addr2, const Mac& addr3, const LinkHeader& h,
                           uint8_t* out) {
  out[0] = 0x08;  // Data, subtype 0
  out[1] = 0x00;  // ToDS/FromDS clear, Retry clear (the chip sets it on a retry)
  out[2] = out[3] = 0;
  std::memcpy(out + 4, addr1.data(), 6);
  std::memcpy(out + 10, addr2.data(), 6);
  std::memcpy(out + 16, addr3.data(), 6);
  out[22] = out[23] = 0;
  uint8_t* l = out + kDot11Len;
  l[0] = h.magic;
  l[1] = uint8_t((h.version << 4) | (h.type & 0x0F));
  l[2] = h.flags;
  l[3] = h.mode;
  put_le32(l + 4, h.epoch);
  put_le32(l + 8, h.counter);
}

// One whole MPDU (no FCS): headers + payload, into `f` (its capacity is
// reused, so a sender building one frame after another does not allocate).
inline void build_mpdu(const Mac& addr1, const Mac& addr2, const Mac& addr3, const LinkHeader& h,
                       const uint8_t* payload, size_t len, std::vector<uint8_t>* f) {
  f->resize(kHdrsLen + len);
  encode_headers(addr1, addr2, addr3, h, f->data());
  if (len) std::memcpy(f->data() + kHdrsLen, payload, len);
}
inline std::vector<uint8_t> build_mpdu(const Mac& addr1, const Mac& addr2, const Mac& addr3, const LinkHeader& h,
                                       const uint8_t* payload, size_t len) {
  std::vector<uint8_t> f;
  build_mpdu(addr1, addr2, addr3, h, payload, len, &f);
  return f;
}

// A read-only view of a received MPDU, header fields decoded but NOT judged:
// the drop rules are WIRE §7 and live in receiver.h.
struct FrameView {
  uint8_t fc0 = 0, fc1 = 0;
  Mac addr1{}, addr2{}, addr3{};
  LinkHeader hdr;
  const uint8_t* payload = nullptr;
  size_t payload_len = 0;
  bool retry() const { return (fc1 & kFcRetry) != 0; }
};

// nullopt only when the MPDU is shorter than the two headers.
inline std::optional<FrameView> view_mpdu(const uint8_t* d, size_t len) {
  if (!d || len < kHdrsLen) return std::nullopt;
  FrameView v;
  v.fc0 = d[0];
  v.fc1 = d[1];
  std::memcpy(v.addr1.data(), d + 4, 6);
  std::memcpy(v.addr2.data(), d + 10, 6);
  std::memcpy(v.addr3.data(), d + 16, 6);
  const uint8_t* l = d + kDot11Len;
  v.hdr.magic = l[0];
  v.hdr.version = uint8_t(l[1] >> 4);
  v.hdr.type = uint8_t(l[1] & 0x0F);
  v.hdr.flags = l[2];
  v.hdr.mode = l[3];
  v.hdr.epoch = get_le32(l + 4);
  v.hdr.counter = get_le32(l + 8);
  v.payload = d + kHdrsLen;
  v.payload_len = len - kHdrsLen;
  return v;
}

// ---- WIRE §4: the control tag (D29) ------------------------------------------

// The 8-byte tag a control DATA frame ends in: SipHash-2-4 under the PSK over
// the receiver's control nonce (LE), addr1..addr3 and the link header plus
// payload, i.e. the MPDU without frame control, duration, sequence control
// (the chip may set Retry and the sequence) and the tag itself. `len` is the
// MPDU length WITHOUT the tag.
inline uint64_t control_tag(const Psk& k, uint32_t nonce, const uint8_t* mpdu, size_t len) {
  uint8_t n[4];
  put_le32(n, nonce);
  SipHash24 s(k);
  s.update(n, 4);
  s.update(mpdu + 4, 18);
  s.update(mpdu + kDot11Len, len - kDot11Len);
  return s.final();
}

// Appends the tag to a built control MPDU (WIRE §4), little-endian.
inline void append_control_tag(const Psk& k, uint32_t nonce, std::vector<uint8_t>* f) {
  const uint64_t t = control_tag(k, nonce, f->data(), f->size());
  for (size_t i = 0; i < kTagLen; i++) f->push_back(uint8_t(t >> (8 * i)));
}

// Whether a received control MPDU's last kTagLen bytes are its tag under this
// key and nonce. `len` includes the tag; the caller has checked the length.
inline bool verify_control_tag(const Psk& k, uint32_t nonce, const uint8_t* mpdu, size_t len) {
  const size_t body = len - kTagLen;
  uint64_t t = 0;
  for (size_t i = kTagLen; i-- > 0;) t = (t << 8) | mpdu[body + i];
  return t == control_tag(k, nonce, mpdu, body);
}

// WIRE §7, step 6: the control nonce after a move, derived under the PSK from
// the current nonce and the new sender epoch (both LE), never 0.
inline uint32_t next_nonce(const Psk& k, uint32_t nonce, uint32_t epoch) {
  uint8_t m[8];
  put_le32(m, nonce);
  put_le32(m + 4, epoch);
  const uint32_t n = uint32_t(siphash24(k, m, sizeof m));
  return n ? n : 1;
}

// D34, WIRE §5: the receipt's key check, SipHash-2-4 under the PSK over the
// sender's control nonce alone (4 bytes, LE; no tag's message is that
// short), its low 24 bits, never 0. Anyone holding the same key can tell
// from a receipt that it matches, before transmitting anything.
inline uint32_t key_check(const Psk& k, uint32_t nonce) {
  uint8_t m[4];
  put_le32(m, nonce);
  const uint32_t c = uint32_t(siphash24(k, m, sizeof m)) & 0xFFFFFF;
  return c ? c : 1;
}

// Whose key a peer holds, from its receipt and our own key (D34).
enum class KeyMatch : uint8_t { None, Ours, Other, Unknown };
inline const char* key_match_name(KeyMatch m) {
  static const char* const kName[] = {"none", "ours", "other", "unknown"};
  return kName[int(m)];
}
// None: the peer holds no key. Unknown: we hold none, or its build sends no check.
inline KeyMatch key_match(const std::optional<Psk>& k, uint32_t nonce, uint32_t check) {
  if (!nonce) return KeyMatch::None;
  if (!k || !check) return KeyMatch::Unknown;
  return check == key_check(*k, nonce) ? KeyMatch::Ours : KeyMatch::Other;
}

// ---- WIRE §5: RECEIPT payload ------------------------------------------------

struct Receipt {
  uint32_t peer_epoch = 0;
  uint32_t highest = 0;
  uint32_t unique = 0;
  uint32_t retried = 0;
  uint32_t ctl_nonce = 0;  // D29: this end's control nonce; 0 = it holds no PSK
  uint8_t heard_ago = 255;
  uint32_t key_check = 0;  // D34: 24 bits, key_check(psk, ctl_nonce); 0 = not sent
  int8_t heard_dbm = 0;    // D52, in the link header's flags: the peer's frames as heard, -127..-1; 0 = not said
};

inline void encode_receipt(const Receipt& r, uint8_t* out) {
  put_le32(out + 0, r.peer_epoch);
  put_le32(out + 4, r.highest);
  put_le32(out + 8, r.unique);
  put_le32(out + 12, r.retried);
  put_le32(out + 16, r.ctl_nonce);
  out[20] = r.heard_ago;
  put_le24(out + 21, r.key_check);
}

inline std::optional<Receipt> decode_receipt(const uint8_t* p, size_t len) {
  if (len != kReceiptLen) return std::nullopt;
  Receipt r;
  r.peer_epoch = get_le32(p + 0);
  r.highest = get_le32(p + 4);
  r.unique = get_le32(p + 8);
  r.retried = get_le32(p + 12);
  r.ctl_nonce = get_le32(p + 16);
  r.heard_ago = p[20];
  r.key_check = get_le24(p + 21);
  return r;
}

// ---- WIRE §9: capacity statement (local socket, not on the air) -------------

struct Statement {
  bool link_up = false;
  uint32_t capacity_kbps = 0;
  uint32_t queue_ms = 0;
  uint32_t expired = 0;
  uint8_t mode = 0;  // the sender's mode (link.h kModes); NOW_MODE_UNKNOWN from a version 1 statement
};

inline void encode_statement(const Statement& s, uint8_t* out) {
  out[0] = 0x57;
  out[1] = 0x4E;
  out[2] = 2;
  out[3] = s.link_up ? 1 : 0;
  put_le32(out + 4, s.capacity_kbps);
  put_le32(out + 8, s.queue_ms);
  put_le32(out + 12, s.expired);
  out[16] = s.mode;
}

inline std::optional<Statement> decode_statement(const uint8_t* p, size_t len) {
  now_statement c;  // the one reader, shared with wbn_venc (now/statement.h)
  if (!now_statement_decode(p, len, &c)) return std::nullopt;
  return Statement{c.link_up == 1, c.capacity_kbps, c.queue_ms, c.expired, c.mode};
}

// ---- D32, D39: the link commands (WIRE §4) -----------------------------------

// JUMP, the payload of a command frame: "channel `ch` in `ms_left` ms".
// ms_left is stamped when the frame is handed to the radio.
constexpr uint8_t kCmdJump = 0x01;
constexpr size_t kJumpLen = 4;
struct JumpCmd {
  uint8_t ch = 0;
  uint16_t ms_left = 0;
};
inline void encode_jump(const JumpCmd& j, uint8_t* out) {
  out[0] = kCmdJump;
  out[1] = j.ch;
  put_le16(out + 2, j.ms_left);
}
inline std::optional<JumpCmd> decode_jump(const uint8_t* p, size_t len) {
  if (len != kJumpLen || p[0] != kCmdJump) return std::nullopt;
  return JumpCmd{p[1], get_le16(p + 2)};
}

// MODE, the payload of a command frame: "use throughput mode `mode`" (D39).
// The ground asks; the camera applies it to its next frame, or, to a mode of
// the other channel width, `ms_left` from now, as both ends do in a jump.
constexpr uint8_t kCmdMode = 0x02;
constexpr size_t kModeCmdLen = 4;
struct ModeCmd {
  uint8_t mode = 0;
  uint16_t ms_left = 0;
};
inline void encode_mode_cmd(const ModeCmd& m, uint8_t* out) {
  out[0] = kCmdMode;
  out[1] = m.mode;
  put_le16(out + 2, m.ms_left);
}
inline std::optional<ModeCmd> decode_mode_cmd(const uint8_t* p, size_t len) {
  if (len != kModeCmdLen || p[0] != kCmdMode) return std::nullopt;
  return ModeCmd{p[1], get_le16(p + 2)};
}

// SET, ground to camera: a request number, then a text; SETTINGS, camera to
// ground: a text (D51). Opaque here: their form is src/settings_text.h's.
constexpr uint8_t kCmdSet = 0x03, kCmdSettings = 0x04;
constexpr size_t kSetTextMax = 62, kSettingsTextMax = 240;
constexpr size_t kCmdMaxLen = 1 + kSettingsTextMax;  // the longest command payload

// ---- D31: a camera heard by the scan ---------------------------------------

struct ScanHit {
  uint16_t link_id = 0;
  uint8_t heard_ago = 255;  // the camera's receipt: 255 = no ground (§5)
  uint32_t nonce = 0;       // its control nonce: 0 = it holds no key (D29)
  uint32_t key_check = 0;   // D34: whose key, with key_match()
  uint32_t peer_epoch = 0;  // the ground it holds, by that ground's epoch (§5)
};

// A camera's (role 0) RECEIPT on any link: this version, group-addressed
// from the camera's node address to that link's address. Anything else,
// a ground's receipts included, is nullopt.
inline std::optional<ScanHit> scan_hit(const uint8_t* d, size_t len) {
  const auto f = view_mpdu(d, len);
  if (!f || (f->fc0 & 0x0C) != 0x08 || f->hdr.magic != kMagic || f->hdr.version != kVersion || f->hdr.type != kTypeReceipt) return std::nullopt;
  if (!is_link_addr(f->addr3.data())) return std::nullopt;
  const uint16_t id = get_be16(f->addr3.data() + 3);
  if (f->addr1 != group_addr(id) || f->addr2 != node_addr(id, 0)) return std::nullopt;
  const auto r = decode_receipt(f->payload, f->payload_len);
  if (!r) return std::nullopt;
  return ScanHit{id, r->heard_ago, r->ctl_nonce, r->key_check, r->peer_epoch};
}

}  // namespace now
