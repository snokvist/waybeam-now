// SPDX-License-Identifier: GPL-2.0-only
// waybeam-now devourer glue, forked from waybeam-p2p src/radio.{h,cpp} (D9:
// own repo, so not shared). One USB adapter = one libusb context + one claimed
// handle + one IRadio, brought up by InitWrite, then received on by
// StartRxLoop on an internal thread. The two devourer thread rules are kept
// in this one file:
//
//   1. The RX callback runs on the backend's event thread. It never makes a
//      device call and never blocks on a lock a device call holds: it filters
//      on addr3, copies, and pushes to a bounded queue.
//   2. The control plane (SetAckResponder, ...) and send_packet are
//      serialised under one TX mutex.
//
// Fixed radio parameters (docs/ARCHITECTURE.md §3, §5.2): HT 20 MHz on a 5 GHz
// channel, retries pinned at the frame's own rate (RetryFallback::Off),
// no_cancel_multipkt, no USB TX aggregation. Stale frames are the chip's to
// expire (D20): data on the BE queue, BE fast retry, and the AC lifetime.
// The retry limit and lifetime are flags on now_bench only, for the
// attenuator sweep (D21); now_link uses the defaults. The ACK responder is armed on the
// derived node address (docs/WIRE.md §1), never the factory MAC.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "TxMode.h"    // devourer::TxMode
#include "TxReport.h"  // devourer::TxReport
#include "TxStats.h"   // devourer::TxStats
#include "logger.h"    // Logger_t
#include "now/wire.h"

namespace now {

// "VID:PID" or "VID:PID@BUS-PORT" (hex ids, decimal bus, dotted port path as
// `lsusb -t` spells it). Bus/port pick between two adapters with one VID:PID.
// "pci:0000:03:00.0": a PCIe card (NOW_PCIE builds), bound to vfio-pci;
// "pci-direct:0000:03:00.0": the same without an IOMMU, only under devourer's
// tests/pcie_direct_run.py: nothing then confines the card's memory accesses.
struct AdapterSpec {
  uint16_t vid = 0, pid = 0;
  int bus = -1;      // -1 = any
  std::string port;  // empty = any
  std::string pci;   // a PCIe address; no VID:PID
  bool pci_direct = false;
  int fd = -1;       // D38: an open usbfs fd ("fd:N"), e.g. from Android's UsbManager; no VID:PID
};
bool parse_adapter_spec(const std::string& s, AdapterSpec* out);
std::string format_adapter_spec(const AdapterSpec& s);

// D41: frames per USB bulk transfer, HalMAC's BLK_DESC_NUM.
inline constexpr size_t kUsbAggMax = 3;

// The AIFS an MT7921 / MT7922 ground is given for the one asked for (-1: none), D47.
// It acknowledges at 12 or 24 Mbit/s, and a camera waits as long as for an ACK at 6
// (D48), so counted from the end of a video frame this ground is 12 to 16 us early: at 43
// it met every frame of a camera at 25, and half of its receipts were lost. Two slots
// more. The chip takes 151 at most.
constexpr int kMt7921AifsMaxUs = 151 - 18;
constexpr int mt7921_aifs_us(int asked) {
  return (asked < 0 ? 43 : asked > kMt7921AifsMaxUs ? kMt7921AifsMaxUs : asked) + 18;
}

// LDPC frames from an RTL8733B do not arrive at certain short lengths: three to six payload lengths at each
// of MCS0 to MCS5, all under 190 bytes, 0 to 2 arrived of 36 to 75 tries each (to an RTL8812CU and, mostly the
// same ones, an RTL8812AU: BENCH 2026-12-31).
// Over that, up to each rate's largest video datagram, the RTL8812CU lost none so at MCS1 to MCS5. So a
// shorter frame goes BCC. This is the MPDU without its FCS, 36 bytes more than the payload.
constexpr size_t kLdpcMinMpdu = 300;

struct RadioCfg {
  uint8_t channel = 36;
  bool narrow = false;             // a 10 MHz channel at start; a chip without it starts at 20 (Adapter::narrow)
  bool track_crystal = false;      // devourer's tuning.cfo_track: this end's crystal follows the sender it hears. One end only; needed at 10 MHz
  std::optional<uint8_t> crystal;  // bench: the crystal code to start from, the chip's own otherwise
  uint16_t link_id = 0;            // addr3 filter in the RX callback (WIRE §1)
  // SetAckResponder(this) after bring-up; nullopt = do not answer. Set, it also
  // makes the chip drop other stations' unicast (rx.own_addr_only, D24), so a
  // bench run without it hears and counts foreign frames too.
  std::optional<Mac> ack_addr;
  std::optional<int> txpwr_offset_qdb;  // SetTxPowerOffsetQdb after InitWrite (D19)
  bool stbc = true;                // STBC on every frame when the chip has two TX chains (D26)
  unsigned tx_report = 0;          // DeviceConfig tx.report: 0 off, N = a CCX report on every Nth frame
  uint8_t retry_limit = 7;         // D33 (D21 was 16)
  // D47: how soon the data queue takes the air again after a frame; each
  // -1 = the chip's own. AIFS in µs, the contention window in slots (CWmin
  // = CWmax), and the chip's Fast EDCA packet threshold (0: no wait for more
  // frames before it contends). devourer's tx.be_aifs_us, be_cw, be_fast_edca_th.
  int aifs_us = -1, cw = -1, fast_edca = -1;
  // They were asked for: open() fails on a chip that does not apply them. False: a camera's
  // defaults, which such a chip skips with a log line (Adapter::be_access says which).
  bool access_asked = false;
  // D48: ACKs of frames at MCS3 and up go at 24 Mbit/s, not 6; both ends need it.
  bool fast_ack = false;
  // D22: how long the MAC waits for an ACK before it retries (64..255 µs).
  // Every failed attempt waits all of it; below 64 the chip saves nothing.
  unsigned ack_timeout_us = 64;
  // D20/D21: the chip drops a frame queued longer than this. 0: stock queue
  // and EDCA (data on MGMT where devourer puts it), for bench comparison only.
  unsigned lifetime_us = 68000;  // D21: covers an IDR-sized frame's airtime
  // This end sends video (the camera). An adapter without a chip lifetime
  // (MT7612U: D20 cannot hold) is refused here and runs as the ground only.
  bool sends_video = true;
  // D41, a camera's (ignored with !sends_video): up to kUsbAggMax frames per USB
  // bulk transfer (send_batch). 1: on, refused on a chip where packing was not
  // shown on air; 0: off; -1: on when the adapter is an RTL8733B by its USB ID
  // (the chip B4 measured; any other's family is known only once devourer has
  // made the device, when the setting is already fixed).
  int8_t usb_agg = 0;
  // An MT7921 / MT7922: the directory with linux-firmware's files for it, decompressed.
  // Empty: /lib/firmware/mediatek, where most distributions keep them compressed.
  std::string fw_dir;
  Logger::Level log_level = Logger::Level::Warn;
};

// One FCS-clean received MPDU (FCS stripped) whose addr3 is this link's
// (during a scan: any link's).
struct RxFrame {
  uint64_t t_us = 0;       // host monotonic µs at the callback
  int8_t rssi_dbm = -127;  // RxAtrib.rssi[0] - 110
  uint16_t rate = 0;       // RxAtrib.data_rate: the chip's rate code for this airing
  bool ldpc = false;       // the chip says this airing was LDPC-coded (false where it cannot say)
  std::vector<uint8_t> mpdu;
};

class Adapter {
 public:
  ~Adapter();
  Adapter(const Adapter&) = delete;
  Adapter& operator=(const Adapter&) = delete;

  // libusb_init (own context) -> find -> open -> claim + reset -> CreateRadio.
  // Not brought up yet. nullptr + err on failure.
  static std::unique_ptr<Adapter> open(const AdapterSpec& spec, const RadioCfg& cfg, Logger_t logger,
                                       std::string* err);

  // InitWrite on a 20 MHz tune (10 with RadioCfg::narrow), the power offset, StartRxLoop on the internal
  // thread, then the ACK responder. false + err on a refused step.
  bool bring_up(std::string* err);

  bool pop_rx(RxFrame* out, int timeout_ms);
  int rx_fd() const;  // eventfd written on every push

  // Radiotap (no_ack for a group addr1) + `mpdu` -> send_packet under the TX
  // mutex. Returns when the chip's FIFO admits the frame, not when it airs.
  bool send(const devourer::TxMode& mode, const uint8_t* mpdu, size_t len);
  // D41: `n` frames in one send_packets (one: send_packet), under one hold of
  // the TX mutex; with RadioCfg::usb_agg devourer packs them into shared USB
  // transfers. Returns how many were submitted, not which.
  struct Tx {
    devourer::TxMode mode;
    const uint8_t* mpdu;
    size_t len;
  };
  size_t send_batch(const Tx* f, size_t n);

  // With RadioCfg::tx_report, every report is passed to this sink, on the
  // backend's C2H thread, and the valid unicast ones are counted
  // (Counters::txr_*). Set it before bring_up().
  void set_tx_report_sink(std::function<void(const devourer::TxReport&)> sink);

  // D31, the scan: with `on`, frames of every link (addr3 `02 57 4E ?? ?? FF`)
  // are passed up too (the caller tells them apart), and send() refuses: TX
  // is muted, also for a send that was already waiting for the TX mutex.
  void set_scan(bool on);
  // To another channel, RX and TX, under the TX mutex: `full` is the whole
  // SetMonitorChannel (TX power per rate included: the way home), else
  // FastRetune (an RX dwell), which keeps the width: to another one (`narrow`:
  // 10 MHz, not 20) it is always the whole. false + err when the chip refuses.
  bool retune(uint8_t channel, bool narrow, bool full, std::string* err);
  bool narrow() const;      // tuned to a 10 MHz channel now
  bool has_narrow() const;  // the chip has them

  // Occupancy, the scan's: while the scan is on, frames that are from no link
  // (not control frames, FCS good where the chip passes it) are counted from
  // `from_us` on, the settle's end. occ() reads the count and the strongest
  // RSSI since the reset.
  struct Occ {
    uint32_t frames = 0;
    int rssi_max = -128;
  };
  void occ_reset(uint64_t from_us);
  Occ occ() const;
  // false on a Realtek end with own_addr_only (D24): its chip drops other
  // stations' unicast, so occupancy counts only their beacons and group frames.
  bool rx_sees_all() const;

  // Busy airtime (devourer ArmChannelBusy / GetChannelBusy), under the TX
  // mutex, from one thread. Neither call waits for that mutex: the caller is
  // the main loop, whose watchdog must see a send that never returns.
  // arm_busy returns the window armed in µs (the hardware clamps it); 0: none
  // armed (this chip cannot, the arm failed, or a send was under way).
  // busy_elapsed: an armed window is due for reading. read_busy consumes the
  // armed window: nullopt when none is armed, or no reading (not elapsed,
  // spoiled by a retune), never a quiet 0. Nullopt too while a send is under
  // way; the window then stays armed, for the next call.
  struct Busy {
    uint8_t pct = 0;
    uint32_t window_us = 0;
    bool own_tx = false;  // this radio sent in the window: CLM reads low, the MT7612U's timers high
  };
  uint32_t arm_busy(uint32_t window_us);
  bool busy_armed() const;
  bool usb_agg() const;  // D41: send_batch packs
  bool busy_elapsed(uint64_t now) const;
  std::optional<Busy> read_busy();
  // "clm" (Realtek, receive-side deferral), "chtime" (the MT7612U's channel
  // timers, own TX counted), nullptr: the chip has no busy engine.
  const char* busy_src() const;

  const char* chip_name() const;
  bool stbc() const;  // RadioCfg::stbc and the chip can (TxCaps::stbc_ok)
  // LDPC, per chip and per direction: the RTL8733B sends it and cannot receive it. A frame is
  // sent LDPC-coded when its TxMode says so; nothing here checks that the peer can decode it.
  bool ldpc_tx() const;
  bool ldpc_rx() const;
  bool be_access() const;  // RadioCfg's aifs_us, cw and fast_edca are in effect (D47)
  // D43: the TX power offset (D19) now, in qdB vs the chip default: the
  // applied qdB (devourer quantizes and clamps; 0 where unsupported or
  // refused), or nullopt when the radio is not up, the call failed or a 0 was
  // refused.
  std::optional<int> set_txpwr_qdb(int qdb);
  // The offset the chip last took (0: its own power). Never waits.
  int txpwr_qdb() const;
  // How long the send in progress has been running; 0 when none is. One
  // sending thread is assumed (both binaries have one).
  uint64_t send_stuck_us() const;
  static constexpr uint64_t kSendStuckUs = 2000000;  // ARCHITECTURE §5.5
  // The main loop's watchdogs: a send stuck past kSendStuckUs is logged and
  // ends the process at once (_exit(4), a wedged send cannot be joined), as
  // do sends that all fail (SendFails); a failed RX worker (rx_failed) is
  // logged and returns true, for exit code 2.
  bool watchdog() const;
  devourer::TxStats tx_stats();
  // Frames devourer took, all streams. D41: Δusb_frames / Δtx_stats().submitted
  // is frames per USB transfer in steady state (submitted also counts firmware
  // and H2C transfers and failed attempts, so totals are not a ratio).
  uint64_t usb_frames() const;

  struct Counters {
    uint64_t rx_frames = 0;     // pushed to the queue
    uint64_t rx_crc = 0;        // crc/icv errors dropped
    uint64_t rx_fcs_host = 0;   // chip said clean, FCS wrong: corrupted on the host side, dropped
    uint64_t rx_unverified = 0; // this link's frames passed up without an FCS to check
    uint64_t rx_stbc = 0;       // this link's frames the chip received STBC-coded (D26)
    uint64_t rx_ldpc = 0;       // this link's frames the chip received LDPC-coded
    uint64_t rx_foreign = 0;    // not this link's addr3, or too short
    uint64_t rx_dropped_q = 0;  // queue full
    // TX reports (RadioCfg::tx_report), valid and unicast only (a blind
    // frame expects no ACK):
    uint64_t txr_n = 0;            // reports
    uint64_t txr_airings = 0;      // sum of attempts (retries + 1)
    uint64_t txr_acked = 0;        // done (state 0); each report counts in exactly one of this and the two below
    uint64_t txr_retry_drops = 0;  // retry limit reached without an ACK (state 1)
    uint64_t txr_expired = 0;      // dropped in the chip, mostly the AC lifetime (state 2/3)
  };
  Counters counters() const;

  // True once the RX thread has exited before stop(), by an exception or a
  // plain return (device gone, ...).
  bool rx_failed(std::string* why) const;

  // StopRxLoop, join, ClearAckResponder, Stop, teardown. Idempotent.
  void stop();

 private:
  Adapter();
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Sends that return, and fail, every one of them: a chip that takes no more
// frames refuses a small one (a receipt, RC) after devourer's timeout, so it is
// never a stuck send, and a ground sends nothing else. One that goes through
// starts the count again, as does a pause (a scan sends nothing): time without
// a send is no failure. Written by the sending thread, read by the main loop.
class SendFails {
 public:
  static constexpr uint64_t kForUs = 5000000;  // ARCHITECTURE §9
  static constexpr uint32_t kMin = 50;         // a ground's receipts alone are 200 in that time
  static constexpr uint64_t kPauseUs = 1000000;
  void on_send(bool ok, uint64_t now) {
    if (ok) {
      n_ = 0;
      return;
    }
    if (!n_ || now - last_ > kPauseUs) since_ = now, n_ = 0;
    last_ = now;
    n_++;
  }
  bool dead(uint64_t now) const {
    // Against on_send's order: a run that starts in between reads as none, never as one since the old start.
    const uint64_t last = last_, first = since_;
    const uint32_t n = n_;
    return n >= kMin && last > first && last - first >= kForUs && now < last + kPauseUs;
  }

 private:
  std::atomic<uint32_t> n_{0};
  std::atomic<uint64_t> since_{0}, last_{0};
};

uint64_t now_us();  // CLOCK_MONOTONIC, shared by every timestamp here

// HT, one stream, 20 MHz, BCC, long GI at `mcs` (ARCHITECTURE §3, WIRE §6).
devourer::TxMode ht(uint8_t mcs);

// A random epoch, never 0, drawn once at process start (WIRE §3).
uint32_t draw_epoch();

// Shutdown backstop: a send into a wedged chip can block without bound
// (no_cancel_multipkt). If the shutdown sequence is not done within `ms`,
// log and _exit(code); the kernel releases the USB claim.
class ShutdownWatchdog {
 public:
  ShutdownWatchdog(Logger_t lg, uint32_t ms, int code = 3);
  ~ShutdownWatchdog();
  ShutdownWatchdog(const ShutdownWatchdog&) = delete;
  ShutdownWatchdog& operator=(const ShutdownWatchdog&) = delete;

 private:
  struct State;
  std::unique_ptr<State> st_;
};

}  // namespace now
