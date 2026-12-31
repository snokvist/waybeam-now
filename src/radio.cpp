// SPDX-License-Identifier: GPL-2.0-only
// Forked from waybeam-p2p src/radio.cpp (main, 2026-11-19). Differences are
// the fixed parameters in include/now/radio.h; the open / claim / teardown
// order and the RX-thread stop dance are unchanged.
#include "now/radio.h"
#ifdef NOW_PCIE
#include "PcieTransport.h"
#endif

#include <libusb.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <mutex>
#include <random>
#include <thread>

#include "AdapterCaps.h"
#include "DeviceConfig.h"
#include "DeviceSession.h"  // examples/common: the teardown-order holder
#include "IRadio.h"
#include "mt7612u/Mt7612uUsbIds.h"
#include "rtl8733b/Rtl8733bUsbIds.h"
#include "RadiotapBuilder.h"
#include "RxPacket.h"
#include "SelectedChannel.h"
#include "UsbDeviceLock.h"
#include "UsbOpen.h"
#include "WiFiDriver.h"

namespace now {

devourer::TxMode ht(uint8_t mcs) {
  devourer::TxMode m;
  m.mode = devourer::TxMode::Mode::HT;
  m.ht_mcs = mcs;
  m.bw_mhz = 20;
  return m;  // BCC, long GI, no STBC: the defaults
}

// Bulk-OUT endpoints on the Wi-Fi interface, counted as devourer's
// UsbTransport does (altsetting 0). -1 if the descriptor cannot be read.
int bulk_out_count(libusb_device_handle* h, int iface) {
  libusb_config_descriptor* c = nullptr;
  if (libusb_get_active_config_descriptor(libusb_get_device(h), &c) != 0 || !c) return -1;
  int n = 0;
  for (uint8_t i = 0; i < c->bNumInterfaces; i++) {
    if (c->interface[i].num_altsetting < 1) continue;
    const libusb_interface_descriptor& d = c->interface[i].altsetting[0];
    if (d.bInterfaceNumber != iface) continue;
    for (uint8_t j = 0; j < d.bNumEndpoints; j++) {
      const auto& e = d.endpoint[j];
      n += (e.bmAttributes & 0x3) == LIBUSB_ENDPOINT_TRANSFER_TYPE_BULK && !(e.bEndpointAddress & LIBUSB_ENDPOINT_IN);
    }
  }
  libusb_free_config_descriptor(c);
  return n;
}

uint32_t draw_epoch() {
  std::random_device rd;
  uint32_t r = 0;
  while (r == 0) r = uint32_t(rd());
  return r;
}

uint64_t now_us() {
  return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}

struct ShutdownWatchdog::State {
  std::mutex mu;
  std::condition_variable cv;
  bool done = false;
  std::thread th;
};

ShutdownWatchdog::ShutdownWatchdog(Logger_t lg, uint32_t ms, int code) : st_(std::make_unique<State>()) {
  State* st = st_.get();
  st->th = std::thread([st, lg, ms, code] {
    std::unique_lock<std::mutex> lk(st->mu);
    if (st->cv.wait_for(lk, std::chrono::milliseconds(ms), [st] { return st->done; })) return;
    lg->error("shutdown did not finish within {} ms (a send or stop is blocked in the radio); exiting {}", ms, code);
    std::fflush(nullptr);
    _exit(code);
  });
}

ShutdownWatchdog::~ShutdownWatchdog() {
  {
    std::lock_guard<std::mutex> lk(st_->mu);
    st_->done = true;
  }
  st_->cv.notify_all();
  st_->th.join();
}

namespace {

// ARCHITECTURE §9: receive-side queue 128. A consumer further behind than
// that drops the newest and counts it.
constexpr size_t kRxQueueCap = 128;

// devourer carries RSSI as an unsigned byte biased by +110 on every backend.
constexpr int kRssiBiasDb = 110;
int8_t rssi_dbm(const rx_pkt_attrib& at) { return int8_t(std::max(-127, std::min(127, int(at.rssi[0]) - kRssiBiasDb))); }

bool parse_hex16(const std::string& s, uint16_t* out) {
  if (s.empty() || s.size() > 4) return false;
  unsigned v = 0;
  for (char c : s) {
    int d;
    if (c >= '0' && c <= '9') d = c - '0';
    else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
    else return false;
    v = (v << 4) | unsigned(d);
  }
  *out = uint16_t(v);
  return true;
}

std::string port_path(libusb_device* dev) {
  uint8_t ports[8];
  int n = libusb_get_port_numbers(dev, ports, sizeof ports);
  std::string s;
  for (int i = 0; i < n; i++) {
    if (i) s += '.';
    s += std::to_string(unsigned(ports[i]));
  }
  return s;
}

SelectedChannel make_channel(uint8_t channel, bool narrow) {
  SelectedChannel c{};
  c.Channel = channel;
  c.ChannelWidth = narrow ? CHANNEL_WIDTH_10 : CHANNEL_WIDTH_20;
  c.ChannelOffset = 0;
  return c;
}

}  // namespace

bool parse_adapter_spec(const std::string& s, AdapterSpec* out) {
  if (!out) return false;
  AdapterSpec a;
  if (s.rfind("fd:", 0) == 0) {  // D38: digits only, no topology
    const std::string n = s.substr(3);
    if (n.empty() || n.size() > 9 || n.find_first_not_of("0123456789") != std::string::npos) return false;
    a.fd = std::stoi(n);
    *out = a;
    return true;
  }
  for (const char* kind : {"pci:", "pci-direct:"}) {
    if (s.rfind(kind, 0) != 0) continue;
    a.pci = s.substr(std::strlen(kind));  // DDDD:BB:DD.F, as sysfs names it
    if (a.pci.size() != 12) return false;
    for (size_t i = 0; i < a.pci.size(); i++) {
      const char c = a.pci[i];
      const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
      if (i == 4 || i == 7 ? c != ':' : i == 10 ? c != '.' : !hex) return false;
    }
    a.pci_direct = kind[3] == '-';
    *out = a;
    return true;
  }
  std::string ids = s, topo;
  auto at = s.find('@');
  if (at != std::string::npos) {
    ids = s.substr(0, at);
    topo = s.substr(at + 1);
  }
  auto colon = ids.find(':');
  if (colon == std::string::npos) return false;
  if (!parse_hex16(ids.substr(0, colon), &a.vid) || !parse_hex16(ids.substr(colon + 1), &a.pid)) return false;
  if (!topo.empty()) {
    auto dash = topo.find('-');
    std::string bus = dash == std::string::npos ? topo : topo.substr(0, dash);
    if (bus.empty() || bus.size() > 3) return false;
    for (char c : bus)
      if (c < '0' || c > '9') return false;
    a.bus = std::stoi(bus);
    if (dash != std::string::npos) {
      a.port = topo.substr(dash + 1);
      for (char c : a.port)
        if (!((c >= '0' && c <= '9') || c == '.')) return false;
    }
  }
  *out = a;
  return true;
}

std::string format_adapter_spec(const AdapterSpec& s) {
  if (s.fd >= 0) return "fd:" + std::to_string(s.fd);
  if (!s.pci.empty()) return (s.pci_direct ? "pci-direct:" : "pci:") + s.pci;
  char buf[64];
  std::snprintf(buf, sizeof buf, "%04x:%04x", s.vid, s.pid);
  std::string r = buf;
  if (s.bus >= 0) {
    r += "@" + std::to_string(s.bus);
    if (!s.port.empty()) r += "-" + s.port;
  }
  return r;
}

struct Adapter::Impl {
  explicit Impl(Logger_t lg) : logger(std::move(lg)), session(logger) {}

  Logger_t logger;
  devourer::DeviceSession session;  // device, lock, handle, context — dies in that order
  IRadio* dev = nullptr;
  bool stbc = false;  // D26: set on every frame sent
  bool ldpc_tx = false, ldpc_rx = false;
  bool be_access = false;  // D47: the chip applies RadioCfg's access values
  bool usb_agg = false;  // D41: devourer packs send_batch's frames
  RadioCfg cfg;
  AdapterSpec spec;
  Mac link{};
  std::string chip;
  bool has_narrow = false;             // 10 MHz channels
  std::atomic<bool> narrow{false};     // tuned to one
  bool rx_all = true;  // false: the chip drops other stations' unicast (D24)
  const char* busy_src = nullptr;  // "clm", "chtime", or none
  bool busy_armed = false;         // a window armed and not yet read (main thread only)
  uint64_t busy_due_us = 0;
  bool busy_warned = false;  // an arm failure is logged once until an arm succeeds

  // Occupancy, while the scan is on (occ_reset / occ).
  std::atomic<uint64_t> occ_from_us{UINT64_MAX};
  std::atomic<uint32_t> occ_n{0};
  std::atomic<int> occ_rssi_max{-128};
  void note_occ(const rx_pkt_attrib& at, const uint8_t* d, size_t len);

  std::mutex q_mu;
  std::condition_variable q_cv;
  std::deque<RxFrame> q;
  int evfd = -1;
  std::atomic<uint64_t> c_frames{0}, c_crc{0}, c_foreign{0}, c_dropped{0}, c_fcs_host{0}, c_unverified{0}, c_stbc{0}, c_ldpc{0};
  std::atomic<uint64_t> c_txr_n{0}, c_txr_airings{0}, c_txr_acked{0}, c_txr_retry_drops{0}, c_txr_expired{0};
  std::function<void(const devourer::TxReport&)> txr_sink;  // set before bring_up

  std::thread rx_thread;
  mutable std::mutex rx_mu;
  std::condition_variable rx_cv;
  bool rx_exited = false;
  std::string rx_error;

  std::mutex tx_mu;  // send_packet + control plane
  // D19/D43: the TX power offset, under tx_mu; the applied qdB.
  // devourer answers 0 to a refusal too. For another power than 0 that is
  // plain; for 0 itself the chip's own state says it (nullopt: refused).
  std::optional<int> apply_txpwr(int qdb) {
    const int applied = dev->SetTxPowerOffsetQdb(qdb);
    if (!applied && !qdb) {
      const devourer::TxPowerState s = dev->GetTxPowerState();
      if (s.valid && s.offset_qdb) {
        logger->error("now: TX power offset 0 refused, still {} qdB", s.offset_qdb);
        return std::nullopt;
      }
    }
    if (applied || !qdb) txpwr_qdb = applied;  // else refused: the chip keeps what it has
    logger->info("now: TX power offset {} qdB requested, {} qdB applied", qdb, applied);
    return applied;
  }
  // send_batch's frames, under tx_mu, kept across calls: no frame-sized
  // allocation and zero fill per frame (the radiotap header is still built).
  std::vector<uint8_t> tx_buf[kUsbAggMax];
  std::atomic<int> txpwr_qdb{0};
  bool up = false;
  bool ack_armed = false;
  std::atomic<bool> stopped{false};
  std::atomic<bool> scan{false};  // D31: pass up every link's frames, not only this one's
  std::atomic<uint64_t> send_started_us{0};  // 0: no send in progress
  SendFails send_fails;
  std::atomic<uint64_t> usb_frames{0};       // frames send_packets took

  void on_packet(const Packet& p);
  void push(RxFrame&& f);
  void rx_entry();
  void note_rx_exit(const char* what);
};

Adapter::Adapter() = default;
Adapter::~Adapter() { stop(); }

std::unique_ptr<Adapter> Adapter::open(const AdapterSpec& spec, const RadioCfg& cfg, Logger_t logger,
                                       std::string* err) {
  auto fail = [&](const std::string& m) {
    if (err) *err = format_adapter_spec(spec) + ": " + m;
    return std::unique_ptr<Adapter>();
  };
  if (!logger) logger = std::make_shared<Logger>();
  logger->set_level(cfg.log_level);

  std::unique_ptr<Adapter> a(new Adapter());
  a->impl_ = std::make_unique<Impl>(logger);
  Impl& im = *a->impl_;
  im.cfg = cfg;
  im.spec = spec;
  im.link = link_addr(cfg.link_id);

  im.evfd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  if (im.evfd < 0) return fail(std::string("eventfd: ") + std::strerror(errno));

  // D38: an fd (Android's UsbManager) is wrapped, not found. No discovery,
  // which libusb sets process-wide (so now_link refuses mixing fd and VID:PID),
  // and no reset: it re-enumerates the device and orphans the fd.
  const bool by_fd = spec.fd >= 0;
  const bool pci = !spec.pci.empty();
#ifndef NOW_PCIE
  if (pci) return fail("this build has no PCIe support (NOW_PCIE)");
#endif
  // Without an IOMMU the card must have the runner's page, and be handed back by
  // it: a start by hand could take the page of a run, or of a failed hand-back.
  if (spec.pci_direct) {
    const char* on = std::getenv("DEVOURER_PCIE_DIRECT");
    const char* bdf = std::getenv("DEVOURER_PCIE_BDF");
    if (!on || !*on || !bdf || spec.pci != bdf)
      return fail("pci-direct: only under devourer's tests/pcie_direct_run.py, for the card it was given");
  }
  if (by_fd && libusb_set_option(nullptr, LIBUSB_OPTION_NO_DEVICE_DISCOVERY) != LIBUSB_SUCCESS)
    return fail("libusb cannot turn device discovery off (needs libusb 1.0.24)");
  libusb_context* ctx = nullptr;
  if (libusb_init(&ctx) < 0) return fail("libusb_init failed");
  im.session.adopt_context(ctx);

  libusb_device_handle* handle = nullptr;
  int rc = 0;
  if (pci) {  // no USB device: opened below
  } else if (by_fd) {
    rc = libusb_wrap_sys_device(ctx, intptr_t(spec.fd), &handle);
    if (rc != 0 || !handle) return fail(std::string("libusb_wrap_sys_device: ") + libusb_error_name(rc));
  } else {
    libusb_device** list = nullptr;
    ssize_t n = libusb_get_device_list(ctx, &list);
    if (n < 0) return fail("libusb_get_device_list failed");
    libusb_device* match = nullptr;
    int candidates = 0;
    for (ssize_t i = 0; i < n; i++) {
      libusb_device_descriptor d{};
      if (libusb_get_device_descriptor(list[i], &d) != 0) continue;
      if (d.idVendor != spec.vid || d.idProduct != spec.pid) continue;
      candidates++;
      if (spec.bus >= 0 && libusb_get_bus_number(list[i]) != spec.bus) continue;
      if (!spec.port.empty() && port_path(list[i]) != spec.port) continue;
      if (!match) match = list[i];
    }
    rc = match ? libusb_open(match, &handle) : LIBUSB_ERROR_NOT_FOUND;
    libusb_free_device_list(list, 1);
    if (!match) {
      return fail(candidates ? "no device at that bus/port (" + std::to_string(candidates) +
                                   " with this VID:PID elsewhere)"
                             : "no such device — plugged in? (lsusb)");
    }
    if (rc != 0 || !handle)
      return fail(std::string("libusb_open: ") + libusb_error_name(rc) + " (permissions? run as root)");
  }

  std::shared_ptr<devourer::UsbDeviceLock> lock;
  if (!pci) {
    rc = devourer::claim_interface_reset_reopen(ctx, handle, logger, /*do_reset=*/!by_fd, lock);
    im.session.adopt_handle(handle, devourer::find_wifi_interface(handle));
  }
  if (rc != 0) {
    return fail(rc == LIBUSB_ERROR_BUSY ? "adapter in use by another process"
                                        : std::string("claim/reset failed: ") + libusb_error_name(rc));
  }
  if (!pci) im.session.adopt_lock(lock);

  // D20 rests on the AC lifetime, which reaches DATA only on the BE queue's
  // own endpoint. With fewer than three bulk-OUT endpoints devourer keeps
  // DATA on the first one without a word (Jaguar3 on MGMT; Jaguar2/8733B on
  // a queue/endpoint mismatch), and nothing would bound stale video. A PCIe
  // card has no endpoints: whether the lifetime reaches DATA is asked of the
  // opened device below.
  if (cfg.lifetime_us != 0 && !pci) {
    const int eps = bulk_out_count(handle, devourer::find_wifi_interface(handle));
    if (eps < 3)
      return fail("adapter has " + std::to_string(eps) +
                  " bulk-OUT endpoints; the chip lifetime (D20) needs 3, so stale video would not expire");
  }

  devourer::DeviceConfig dc;
  dc.tx.retry_limit = cfg.retry_limit;                        // D21
  // D20, §5.2: stale frames expire in the chip. Off together (bench only).
  dc.tx.data_on_be = cfg.lifetime_us != 0;
  dc.tx.be_fast_retry = cfg.lifetime_us != 0;
  dc.tx.ac_lifetime_us = cfg.lifetime_us;
  dc.tx.retry_fallback = devourer::RetryFallback::Off;        // §5.2 retries at the frame's rate
  dc.tx.be_aifs_us = cfg.aifs_us;                             // D47
  dc.tx.be_cw = cfg.cw;
  dc.tx.be_fast_edca_th = cfg.fast_edca;
  dc.tx.ack_timeout_us = int(cfg.ack_timeout_us);
  dc.tx.report = int(cfg.tx_report);
  dc.tx.no_cancel_multipkt = true;                            // §5.6
  libusb_device_descriptor ud{};
  if (!pci) libusb_get_device_descriptor(libusb_get_device(handle), &ud);
  // A ground never batches (only video does): the setting is a camera's.
  im.usb_agg = cfg.sends_video && (cfg.usb_agg > 0 || (cfg.usb_agg < 0 && rtl8733b::is_usb_id(ud.idVendor, ud.idProduct)));
  dc.tx.usb_agg_max = im.usb_agg ? unsigned(kUsbAggMax) : 0;  // D41
  // D48: the rates an ACK may go at, 1 and 6 Mbit/s, with --fast-ack 24 as
  // well. The Realtek parts come up with 1 and 6; the MT7612U with 12 and 24
  // too, and is set to this link's, so both ends expect the same ACK.
  if (cfg.fast_ack) dc.tx.response_rates = 0x111;
  else if (mt7612u::is_usb_id(ud.idVendor, ud.idProduct)) dc.tx.response_rates = 0x011;
  dc.tuning.cfo_track = cfg.track_crystal;
  dc.tuning.xtal_cap = cfg.crystal;
  dc.rx.enable_with_tx = true;
  // devourer's zero-copy RX (usbfs DMA memory) handed up stale 64-byte lines
  // behind a clean CRC bit on the SSC338Q: 275 of 160 000 frames failed a
  // software FCS with it on, 0 of 140 000 with it off (bench 2026-11-20).
  dc.usb.rx_zerocopy = false;
  dc.rx.keep_corrupted = false;
  // D24: the chip drops what this end never reads. Control frames always (the
  // MAC still acts on its own ACKs); unicast to anyone else only when our
  // ACK responder sets the address the filter matches (Jaguar2/3 program none).
  dc.rx.drop_ctrl = true;
  dc.rx.own_addr_only = cfg.ack_addr.has_value();
  dc.rx.pool_exhaust = devourer::PoolExhaust::Backpressure;

  WiFiDriver driver(logger);
  std::unique_ptr<IRadio> dev;
#ifdef NOW_PCIE
#ifdef DEVOURER_HAVE_MT7921
  // By address, and first: it opens vfio itself, and refuses any other card.
  if (pci && !spec.pci_direct) {
    devourer::DeviceConfig mc = dc;
    if (!cfg.fw_dir.empty()) mc.mt7921.firmware_dir = cfg.fw_dir;
    if (dc.tx.data_on_be) mc.tx.be_aifs_us = mt7921_aifs_us(cfg.aifs_us);
    dev = driver.CreateRadioMt7921(spec.pci, mc);
    if (dev && dc.tx.data_on_be && cfg.aifs_us > kMt7921AifsMaxUs)
      logger->warn("now: an AIFS of {} us is more than an MT7921 / MT7922 takes; {} it is (D47)", cfg.aifs_us, kMt7921AifsMaxUs);
  }
#endif
  if (dev) {  // the MediaTek card
  } else if (pci) {
    devourer::PcieTransport::Config pc;
    pc.direct = spec.pci_direct;
    auto t = devourer::PcieTransport::Open(spec.pci, logger, pc);
    if (!t) return fail(spec.pci_direct ? "not opened (run it under devourer's tests/pcie_direct_run.py)"
                                        : "not opened (bound to vfio-pci?)");
    dev = driver.CreateRadioPcie(std::move(t), dc);
  } else
#endif
    dev = driver.CreateRadio(handle, ctx, lock, dc);
  if (!dev) return fail("CreateRadio refused the device: chip not built into this binary, unsupported, or in use");
  im.dev = dev.get();
  im.session.adopt_device(std::move(dev));
  const devourer::AdapterCaps caps = im.dev->GetAdapterCaps();
  im.chip = (caps.chip_name && caps.chip_name[0]) ? caps.chip_name : "unknown";
  im.has_narrow = caps.bw_mask & devourer::kBw10;
  im.narrow = cfg.narrow && im.has_narrow;
  if (cfg.narrow && !im.has_narrow) logger->warn("now: {} has no 10 MHz channel; 20 MHz it is", im.chip);
  im.stbc = cfg.stbc && caps.tx.stbc_ok;
  im.ldpc_tx = caps.tx.ldpc_ok;
  im.ldpc_rx = caps.ldpc_rx_ht;
  logger->info("now: {} ({}) opened, STBC {}", im.chip, format_adapter_spec(spec), im.stbc ? "on" : "off");
  // D10/D20: the chip lifetime bounds stale video; devourer reports whether
  // this adapter programs it (an 8812A or 8822B needs its 3 bulk-OUT
  // endpoints). Any other adapter is ground only.
  const bool lifetime = caps.tx_ac_lifetime_ok;
#ifdef DEVOURER_HAVE_MT7921
  const bool mediatek = caps.generation == devourer::ChipGeneration::Mt7921;
#else
  const bool mediatek = false;
#endif
  if (!cfg.fw_dir.empty() && !mediatek) logger->warn("now: --fw-dir is for an MT7921 / MT7922 in a NOW_PCIE build; {} does not use it", im.chip);
  // (The MediaTek card has none and is a ground only, like the MT7612U: below.)
  if (pci && cfg.lifetime_us != 0 && !lifetime && !mediatek)
    return fail(im.chip + " does not apply the chip lifetime (D20) here, so stale frames would not expire");
  // own_addr_only is honoured where devourer has the RX filters, inert elsewhere.
  im.rx_all = !(caps.rx_mac_filters_ok && dc.rx.own_addr_only);
  using Gen = devourer::ChipGeneration;
  const Gen g = caps.generation;
  im.busy_src = !caps.busy_airtime_ok ? nullptr : g == Gen::Mt7612u ? "chtime" : "clm";
  // D47: on a Realtek part devourer applies them where it applies fast
  // retry, and they reach video only where DATA rides the BE queue
  // (lifetime); elsewhere they would be dropped without a word. The MT7612U
  // (a ground) applies the AIFS and the window to the one queue it sends on.
  const bool on_be = caps.tx_be_fast_retry_ok && lifetime && cfg.lifetime_us != 0;
  im.be_access = !((cfg.fast_edca >= 0 && !on_be) ||
                   ((cfg.aifs_us >= 0 || cfg.cw >= 0) && !(on_be || ((g == Gen::Mt7612u || mediatek) && caps.tx_be_aifs_ok))));
  if (!im.be_access) {
    if (cfg.access_asked) return fail("--aifs/--cw/--fast-edca: " + im.chip + " does not apply them (D47)");
    if (lifetime) logger->warn("now: {} keeps its own channel access: it does not apply the camera's defaults (D47)", im.chip);
  }
  if (cfg.fast_ack && !caps.tx_response_rates_ok) return fail("--fast-ack: " + im.chip + " does not apply it (D48)");
  // D41: only where packed frames were shown to air once each (distinct
  // frames counted at a witness): RTL8733B and RTL8822E (devourer#400),
  // RTL8822B (devourer's Jaguar2 bench). Jaguar1 re-airs or drops them; the
  // RTL8822C and RTL8821C were never tried, hence by name, not generation.
  if (im.usb_agg && im.chip != "RTL8733B" && im.chip != "RTL8822B" && im.chip != "RTL8822E")
    return fail("--usb-agg: " + im.chip + " has not been shown to pack USB transfers on air (D41)");
  if (!lifetime) {
    if (cfg.sends_video)
      return fail(im.chip + " has no chip lifetime, so stale video would not expire (D20): ground only (--role 1)");
    logger->warn("now: {} is ground only (D10){}", im.chip, caps.rx_mac_filters_ok ? "" : "; its chip RX filters are inert (D24)");
  }
  return a;
}

void Adapter::Impl::push(RxFrame&& f) {
  {
    std::lock_guard<std::mutex> lk(q_mu);
    if (q.size() >= kRxQueueCap) {
      c_dropped.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    q.push_back(std::move(f));
  }
  c_frames.fetch_add(1, std::memory_order_relaxed);
  q_cv.notify_one();
  uint64_t one = 1;
  if (::write(evfd, &one, sizeof one) < 0) { /* counter saturated: the reader is already awake */ }
}

// Backend event thread: filter, copy, push. No device call.
void Adapter::Impl::on_packet(const Packet& p) {
  const rx_pkt_attrib& at = p.RxAtrib;
  if (at.pkt_rpt_type != RX_PACKET_TYPE::NORMAL_RX) return;
  if (at.crc_err || at.icv_err) {
    c_crc.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  size_t len = p.Data.size();
  if (at.fcs_present) {
    if (len < kFcsLen) return;
    len -= kFcsLen;
  }
  const uint8_t* d = p.Data.data();
  const bool scanning = scan.load(std::memory_order_relaxed);
  if (len < kHdrsLen || (std::memcmp(d + 16, link.data(), 6) != 0 && !(scanning && is_link_addr(d + 16)))) {
    c_foreign.fetch_add(1, std::memory_order_relaxed);
    if (scanning && len >= kDot11Len && !is_link_addr(d + 16)) note_occ(at, d, len);
    return;
  }
  RxFrame f;
  f.t_us = now_us();
  f.rssi_dbm = rssi_dbm(at);
  f.rate = at.data_rate;
  f.ldpc = at.ldpc != 0;
  if (at.stbc) c_stbc.fetch_add(1, std::memory_order_relaxed);
  if (at.ldpc) c_ldpc.fetch_add(1, std::memory_order_relaxed);
  // §7.1: the chip's CRC bit covers the air, not the USB path after it, so
  // where the chip passes the FCS up it is checked again, on the copy kept:
  // the source buffer can read differently twice (bench 2026-11-20).
  if (!at.fcs_present) {
    c_unverified.fetch_add(1, std::memory_order_relaxed);
    f.mpdu.assign(d, d + len);
  } else {
    f.mpdu.assign(d, d + len + kFcsLen);
    if (fcs32(f.mpdu.data(), len) != get_le32(f.mpdu.data() + len)) {
      c_fcs_host.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    f.mpdu.resize(len);
  }
  push(std::move(f));
}

// A frame from no link, while the scan listens: counted once the settle is
// over. Control frames (type 1) are not: their addresses cannot tell ours
// from anyone's, and the Realtek chips drop them anyway (D24).
void Adapter::Impl::note_occ(const rx_pkt_attrib& at, const uint8_t* d, size_t len) {
  if (((d[0] >> 2) & 3) == 1 || now_us() < occ_from_us.load(std::memory_order_relaxed)) return;
  if (at.fcs_present && fcs32(d, len) != get_le32(d + len)) return;
  const int rssi = rssi_dbm(at);
  occ_n.fetch_add(1, std::memory_order_relaxed);
  int m = occ_rssi_max.load(std::memory_order_relaxed);
  while (rssi > m && !occ_rssi_max.compare_exchange_weak(m, rssi, std::memory_order_relaxed)) {
  }
}

void Adapter::Impl::note_rx_exit(const char* what) {
  std::lock_guard<std::mutex> lk(rx_mu);
  rx_exited = true;
  if (what) rx_error = what;
  rx_cv.notify_all();
}

void Adapter::Impl::rx_entry() {
  auto cb = [this](const Packet& p) { on_packet(p); };
  try {
    dev->StartRxLoop(cb);
    note_rx_exit(nullptr);
  } catch (const std::exception& e) {
    logger->error("now: RX worker exited: {}", e.what());
    note_rx_exit(e.what());
  } catch (...) {
    note_rx_exit("unknown exception");
  }
}

bool Adapter::bring_up(std::string* err) {
  Impl& im = *impl_;
  if (im.up) return true;
  if (im.cfg.tx_report) {
    im.dev->SetTxReportSink([&im](const devourer::TxReport& r) {
      if (im.txr_sink) im.txr_sink(r);
      if (!r.valid || r.bmc) return;  // a blind (group) frame expects no ACK
      im.c_txr_n.fetch_add(1, std::memory_order_relaxed);
      im.c_txr_airings.fetch_add(uint64_t(r.data_retries) + 1, std::memory_order_relaxed);
      if (r.state == 0) im.c_txr_acked.fetch_add(1, std::memory_order_relaxed);
      if (r.state == 1) im.c_txr_retry_drops.fetch_add(1, std::memory_order_relaxed);
      if (r.state >= 2) im.c_txr_expired.fetch_add(1, std::memory_order_relaxed);
    });
  }
  try {
    std::lock_guard<std::mutex> lk(im.tx_mu);
    im.dev->InitWrite(make_channel(im.cfg.channel, im.narrow));
    if (im.cfg.txpwr_offset_qdb) im.apply_txpwr(*im.cfg.txpwr_offset_qdb);
  } catch (const std::exception& e) {
    if (err) *err = std::string("InitWrite: ") + e.what();
    return false;
  }
  im.rx_thread = std::thread([&im] { im.rx_entry(); });
  im.up = true;

  if (im.cfg.ack_addr) {
    devourer::MacAddr ma;
    ma.bytes = *im.cfg.ack_addr;
    bool ok;
    {
      std::lock_guard<std::mutex> lk(im.tx_mu);
      ok = im.dev->SetAckResponder(ma);
    }
    if (!ok) {
      if (err) *err = "SetAckResponder(derived node address) refused";
      return false;
    }
    im.ack_armed = true;
  }
  return true;
}

bool Adapter::pop_rx(RxFrame* out, int timeout_ms) {
  Impl& im = *impl_;
  std::unique_lock<std::mutex> lk(im.q_mu);
  if (im.q.empty()) {
    if (timeout_ms <= 0) return false;
    im.q_cv.wait_for(lk, std::chrono::milliseconds(timeout_ms), [&im] { return !im.q.empty(); });
    if (im.q.empty()) return false;
  }
  *out = std::move(im.q.front());
  im.q.pop_front();
  return true;
}

int Adapter::rx_fd() const { return impl_->evfd; }

void Adapter::set_scan(bool on) { impl_->scan = on; }

bool Adapter::narrow() const { return impl_->narrow; }
bool Adapter::has_narrow() const { return impl_->has_narrow; }

bool Adapter::retune(uint8_t channel, bool narrow, bool full, std::string* err) {
  Impl& im = *impl_;
  if (narrow && !im.has_narrow) {
    if (err) *err = im.chip + " has no 10 MHz channel";
    return false;
  }
  try {
    std::unique_lock<std::mutex> lk(im.tx_mu, std::defer_lock);
    while (!lk.try_lock()) {  // the main loop's: behind a send that never returns, it is the watchdog's turn here
      watchdog();
      std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    if (full || narrow != im.narrow) im.dev->SetMonitorChannel(make_channel(channel, narrow));
    else im.dev->FastRetune(channel);
    im.narrow = narrow;
    return true;
  } catch (const std::exception& e) {
    if (err) *err = e.what();
    return false;
  }
}

void Adapter::occ_reset(uint64_t from_us) {
  Impl& im = *impl_;
  im.occ_from_us = UINT64_MAX;  // nothing counts while the figures are cleared
  im.occ_n = 0;
  im.occ_rssi_max = -128;
  im.occ_from_us = from_us;
}

Adapter::Occ Adapter::occ() const { return {impl_->occ_n.load(), impl_->occ_rssi_max.load()}; }

bool Adapter::rx_sees_all() const { return impl_->rx_all; }

uint32_t Adapter::arm_busy(uint32_t window_us) {
  Impl& im = *impl_;
  try {
    uint32_t w;
    {
      std::unique_lock<std::mutex> lk(im.tx_mu, std::try_to_lock);
      if (!lk) return im.busy_armed = false, 0;
      w = im.dev->ArmChannelBusy(window_us);
    }
    im.busy_armed = w != 0;
    if (w) im.busy_warned = false;
    im.busy_due_us = now_us() + w + 1000;  // from the arm's end, a little past: an early read is no reading
    return w;
  } catch (const std::exception& e) {
    im.busy_armed = false;
    if (!im.busy_warned) im.logger->warn("now: busy window not armed: {}", e.what());
    im.busy_warned = true;
    return 0;
  }
}

bool Adapter::busy_armed() const { return impl_->busy_armed; }
bool Adapter::busy_elapsed(uint64_t now) const { return impl_->busy_armed && now >= impl_->busy_due_us; }
const char* Adapter::busy_src() const { return impl_->busy_src; }

std::optional<Adapter::Busy> Adapter::read_busy() {
  Impl& im = *impl_;
  if (!im.busy_armed) return std::nullopt;  // unarmed, devourer reads a ~2 ms sample, not the window
  devourer::ChannelBusy b;
  try {
    std::unique_lock<std::mutex> lk(im.tx_mu, std::try_to_lock);
    if (!lk) return std::nullopt;
    im.busy_armed = false;
    b = im.dev->GetChannelBusy();
  } catch (const std::exception& e) {
    im.logger->warn("now: busy window not read: {}", e.what());
    return std::nullopt;
  }
  if (!b.valid || !b.valid_busy) return std::nullopt;
  return Busy{b.busy_pct, b.window_us, b.own_tx_in_window};
}

bool Adapter::send(const devourer::TxMode& mode, const uint8_t* mpdu, size_t len) {
  const Tx f{mode, mpdu, len};
  return send_batch(&f, 1) == 1;
}

size_t Adapter::send_batch(const Tx* f, size_t n) {
  Impl& im = *impl_;
  // Stamped before the lock, so the time includes waiting for it (one sender).
  struct Stamp {
    std::atomic<uint64_t>& s;
    explicit Stamp(std::atomic<uint64_t>& a) : s(a) { s = now_us(); }
    ~Stamp() { s = 0; }
  } stamp(im.send_started_us);
  std::lock_guard<std::mutex> lk(im.tx_mu);
  if (!im.up || im.stopped || im.scan) return 0;  // D31: TX is muted while the scan listens
  TxPacketView v[kUsbAggMax];
  n = std::min(n, kUsbAggMax);
  for (size_t i = 0; i < n; i++) {
    if (f[i].len < kDot11Len) {
      n = i;  // in order: what follows a refused frame is not sent either
      break;
    }
    Mac a1;
    std::memcpy(a1.data(), f[i].mpdu + 4, 6);
    // Realtek derives "no ACK" from a group addr1 (RadiotapBuilder.h); the flag
    // keeps the radiotap honest for a backend that reads it.
    devourer::TxMode m = f[i].mode;
    m.stbc = m.stbc || im.stbc;
    const std::vector<uint8_t> rt = devourer::build_stream_radiotap(m, /*no_ack=*/is_group(a1));
    std::vector<uint8_t>& b = im.tx_buf[i];
    b.assign(rt.begin(), rt.end());
    b.insert(b.end(), f[i].mpdu, f[i].mpdu + f[i].len);
    v[i] = {b.data(), b.size()};
  }
  if (!n) return 0;
  // One frame takes send_packet, the path every chip had before D41.
  const size_t ok = n == 1 ? size_t(im.dev->send_packet(v[0].data, v[0].len)) : im.dev->send_packets(v, n);
  im.usb_frames.fetch_add(ok, std::memory_order_relaxed);
  im.send_fails.on_send(ok > 0, now_us());
  return ok;
}

bool Adapter::usb_agg() const { return impl_->usb_agg; }
uint64_t Adapter::usb_frames() const { return impl_->usb_frames.load(std::memory_order_relaxed); }

void Adapter::set_tx_report_sink(std::function<void(const devourer::TxReport&)> sink) {
  impl_->txr_sink = std::move(sink);
}

const char* Adapter::chip_name() const { return impl_->chip.c_str(); }
bool Adapter::stbc() const { return impl_->stbc; }
bool Adapter::ldpc_tx() const { return impl_->ldpc_tx; }
bool Adapter::ldpc_rx() const { return impl_->ldpc_rx; }
bool Adapter::be_access() const { return impl_->be_access; }

std::optional<int> Adapter::set_txpwr_qdb(int qdb) {
  Impl& im = *impl_;
  try {
    // stop() sets stopped, then takes tx_mu before it lets go of dev.
    std::lock_guard<std::mutex> lk(im.tx_mu);
    if (!im.up || im.stopped) return std::nullopt;
    return im.apply_txpwr(qdb);
  } catch (const std::exception& e) {
    im.logger->error("now: TX power offset {} qdB: {}", qdb, e.what());
    return std::nullopt;
  }
}

int Adapter::txpwr_qdb() const { return impl_->txpwr_qdb; }

uint64_t Adapter::send_stuck_us() const {
  const uint64_t s = impl_->send_started_us.load();  // before `now`: s <= now
  const uint64_t now = now_us();
  return s && now > s ? now - s : 0;
}

devourer::TxStats Adapter::tx_stats() { return impl_->dev ? impl_->dev->GetTxStats() : devourer::TxStats{}; }

Adapter::Counters Adapter::counters() const {
  const Impl& im = *impl_;
  Counters c;
  c.rx_frames = im.c_frames.load(std::memory_order_relaxed);
  c.rx_crc = im.c_crc.load(std::memory_order_relaxed);
  c.rx_fcs_host = im.c_fcs_host.load(std::memory_order_relaxed);
  c.rx_unverified = im.c_unverified.load(std::memory_order_relaxed);
  c.rx_stbc = im.c_stbc.load(std::memory_order_relaxed);
  c.rx_ldpc = im.c_ldpc.load(std::memory_order_relaxed);
  c.rx_foreign = im.c_foreign.load(std::memory_order_relaxed);
  c.rx_dropped_q = im.c_dropped.load(std::memory_order_relaxed);
  c.txr_n = im.c_txr_n.load(std::memory_order_relaxed);
  c.txr_airings = im.c_txr_airings.load(std::memory_order_relaxed);
  c.txr_acked = im.c_txr_acked.load(std::memory_order_relaxed);
  c.txr_retry_drops = im.c_txr_retry_drops.load(std::memory_order_relaxed);
  c.txr_expired = im.c_txr_expired.load(std::memory_order_relaxed);
  return c;
}

bool Adapter::watchdog() const {
  if (const uint64_t stuck = send_stuck_us(); stuck > kSendStuckUs) {
    impl_->logger->error("send stuck for {} ms; exiting (ARCHITECTURE §5.5)", stuck / 1000);
    std::fflush(nullptr);
    _exit(4);
  }
  if (impl_->send_fails.dead(now_us())) {
    impl_->logger->error("no frame went out for {} s, every send failed; exiting (ARCHITECTURE §5.5)", SendFails::kForUs / 1000000);
    std::fflush(nullptr);
    _exit(4);
  }
  std::string why;
  if (!rx_failed(&why)) return false;
  impl_->logger->error("RX worker failed: {}", why);
  return true;
}

bool Adapter::rx_failed(std::string* why) const {
  const Impl& im = *impl_;
  // A worker that returns without an exception before stop() is a failure
  // too (a device that vanished quietly): the link has no receiver any more.
  if (im.stopped) return false;
  std::lock_guard<std::mutex> lk(im.rx_mu);
  if (!im.rx_exited) return false;
  if (why) *why = im.rx_error.empty() ? "RX loop returned" : im.rx_error;
  return true;
}

void Adapter::stop() {
  if (!impl_) return;
  Impl& im = *impl_;
  if (im.stopped.exchange(true)) return;
  if (im.dev) im.dev->SetTxReportSink({});
  if (im.rx_thread.joinable()) {
    // StopRxLoop only sets a flag and StartRxLoop clears it on entry: re-assert
    // until the worker is seen to exit (the p2p fork's reasoning, unchanged).
    std::unique_lock<std::mutex> lk(im.rx_mu);
    while (!im.rx_exited) {
      lk.unlock();
      im.dev->StopRxLoop();
      lk.lock();
      im.rx_cv.wait_for(lk, std::chrono::milliseconds(50), [&im] { return im.rx_exited; });
    }
    lk.unlock();
    im.rx_thread.join();
  }
  if (im.dev && im.up) {
    try {
      std::lock_guard<std::mutex> lk(im.tx_mu);
      if (im.ack_armed) im.dev->ClearAckResponder();
      im.dev->Stop();
    } catch (const std::exception& e) {
      im.logger->warn("now: Stop(): {}", e.what());
    }
  }
  im.dev = nullptr;
  im.session.close();
  if (im.evfd >= 0) {
    ::close(im.evfd);
    im.evfd = -1;
  }
}

}  // namespace now
